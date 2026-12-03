// Minimal Vulkan ICD swapchain → AHardwareBuffer → MediaCodec
#include <vulkan/vulkan.h>
#include <android/hardware_buffer.h>
#include <media/NdkMediaCodec.h>
#include <media/NdkMediaFormat.h>

struct IcdSwapchain {
    VkDevice device;
    VkFormat format;
    VkExtent2D extent;
    uint32_t image_count;
    AHardwareBuffer* buffers[4];
    VkImage images[4];
    VkImageView views[4];
    VkSemaphore acquire_sem[4], present_sem[4];
    uint32_t current_frame;
    AMediaCodec* codec;
    AMediaFormat* format;
    int64_t presentation_time_us;
};

extern "C" VkResult VKAPI_CALL vkCreateSwapchainKHR(
    VkDevice device, const VkSwapchainCreateInfoKHR* pCreateInfo,
    const VkAllocationCallbacks* pAllocator, VkSwapchainKHR* pSwapchain) {
    
    if (pCreateInfo->imageFormat != VK_FORMAT_R8G8B8A8_UNORM) return VK_ERROR_FORMAT_NOT_SUPPORTED;
    if (!(pCreateInfo->imageUsage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT)) return VK_ERROR_INVALID_USAGE_KHR;
    if (!(pCreateInfo->imageUsage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT)) return VK_ERROR_INVALID_USAGE_KHR;
    
    IcdSwapchain* sc = (IcdSwapchain*)calloc(1, sizeof(IcdSwapchain));
    sc->device = device;
    sc->format = pCreateInfo->imageFormat;
    sc->extent = pCreateInfo->imageExtent;
    sc->image_count = pCreateInfo->minImageCount;
    
    AHardwareBuffer_Desc desc = {
        .width = pCreateInfo->imageExtent.width,
        .height = pCreateInfo->imageExtent.height,
        .layers = 1,
        .format = AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM,
        .usage = AHARDWAREBUFFER_USAGE_GPU_FRAMEBUFFER | AHARDWAREBUFFER_USAGE_GPU_SAMPLED_IMAGE,
        .stride = 0,
    };
    
    for (uint32_t i = 0; i < sc->image_count; i++) {
        AHardwareBuffer_allocate(&desc, &sc->buffers[i]);
        
        VkExternalMemoryBufferCreateInfo ext_buf = { VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_BUFFER_CREATE_INFO };
        ext_buf.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_ANDROID_HARDWARE_BUFFER_BIT_ANDROID;
        
        VkImageCreateInfo img_info = { VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO };
        img_info.imageType = VK_IMAGE_TYPE_2D;
        img_info.format = VK_FORMAT_R8G8B8A8_UNORM;
        img_info.extent = { pCreateInfo->imageExtent.width, pCreateInfo->imageExtent.height, 1 };
        img_info.mipLevels = 1;
        img_info.arrayLayers = 1;
        img_info.samples = VK_SAMPLE_COUNT_1_BIT;
        img_info.tiling = VK_IMAGE_TILING_OPTIMAL;
        img_info.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        img_info.pNext = &ext_buf;
        vkCreateImage(device, &img_info, pAllocator, &sc->images[i]);
        
        // Bind AHardwareBuffer memory
        VkMemoryDedicatedAllocateInfoKHR ded = { VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO_KHR };
        ded.image = sc->images[i];
        VkImportAndroidHardwareBufferInfoANDROID imp = { VK_STRUCTURE_TYPE_IMPORT_ANDROID_HARDWARE_BUFFER_INFO_ANDROID };
        imp.buffer = sc->buffers[i];
        ded.pNext = &imp;
        
        VkMemoryRequirements2 req2 = { VK_STRUCTURE_TYPE_MEMORY_REQUIREMENTS_2 };
        VkImageMemoryRequirementsInfo2 img_req = { VK_STRUCTURE_TYPE_IMAGE_MEMORY_REQUIREMENTS_INFO_2 };
        img_req.image = sc->images[i];
        vkGetImageMemoryRequirements2(device, &img_req, &req2);
        
        VkMemoryAllocateInfoKHR alloc = { VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO_KHR };
        alloc.allocationSize = req2.memoryRequirements.size;
        alloc.memoryTypeIndex = 0; // Find DEVICE_LOCAL
        alloc.pNext = &ded;
        
        VkDeviceMemory mem; vkAllocateMemory(device, &alloc, pAllocator, &mem);
        vkBindImageMemory2(device, 1, &(VkBindImageMemoryInfo){VK_STRUCTURE_TYPE_BIND_IMAGE_MEMORY_INFO, nullptr, sc->images[i], mem, 0});
        
        VkImageViewCreateInfo view = { VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO };
        view.image = sc->images[i]; view.viewType = VK_IMAGE_VIEW_TYPE_2D; view.format = VK_FORMAT_R8G8B8A8_UNORM;
        view.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
        vkCreateImageView(device, &view, pAllocator, &sc->views[i]);
        
        vkCreateSemaphore(device, &(VkSemaphoreCreateInfo){VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO}, nullptr, &sc->acquire_sem[i]);
        vkCreateSemaphore(device, &(VkSemaphoreCreateInfo){VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO}, nullptr, &sc->present_sem[i]);
    }
    
    // MediaCodec encoder
    sc->codec = AMediaCodec_createEncoderByType("video/avc");
    sc->format = AMediaFormat_new();
    AMediaFormat_setString(sc->format, AMEDIAFORMAT_KEY_MIME, "video/avc");
    AMediaFormat_setInt32(sc->format, AMEDIAFORMAT_KEY_WIDTH, pCreateInfo->imageExtent.width);
    AMediaFormat_setInt32(sc->format, AMEDIAFORMAT_KEY_HEIGHT, pCreateInfo->imageExtent.height);
    AMediaFormat_setInt32(sc->format, AMEDIAFORMAT_KEY_BIT_RATE, 50000000);
    AMediaFormat_setInt32(sc->format, AMEDIAFORMAT_KEY_FRAME_RATE, 72);
    AMediaFormat_setInt32(sc->format, AMEDIAFORMAT_KEY_I_FRAME_INTERVAL, 1);
    AMediaCodec_configure(sc->codec, sc->format, nullptr, nullptr, AMEDIACODEC_CONFIGURE_FLAG_ENCODE);
    AMediaCodec_start(sc->codec);
    
    *pSwapchain = (VkSwapchainKHR)sc;
    return VK_SUCCESS;
}

extern "C" VkResult VKAPI_CALL vkQueuePresentKHR(VkQueue queue, const VkPresentInfoKHR* pPresentInfo) {
    for (uint32_t i = 0; i < pPresentInfo->swapchainCount; i++) {
        IcdSwapchain* sc = (IcdSwapchain*)pPresentInfo->pSwapchains[i];
        uint32_t img_idx = pPresentInfo->pImageIndices[i];
        
        // Drain output → send to Quest transport
        AMediaCodecBufferInfo info;
        ssize_t out_idx = AMediaCodec_dequeueOutputBuffer(sc->codec, &info, 0);
        while (out_idx >= 0) {
            size_t sz; uint8_t* data = AMediaCodec_getOutputBuffer(sc->codec, out_idx, &sz);
            // quest_transport_send_video(data, sz, info.presentationTimeUs, info.flags);
            AMediaCodec_releaseOutputBuffer(sc->codec, out_idx, false);
            out_idx = AMediaCodec_dequeueOutputBuffer(sc->codec, &info, 0);
        }
        
        // Feed next frame
        ssize_t in_idx = AMediaCodec_dequeueInputBuffer(sc->codec, 10000);
        if (in_idx >= 0) {
            size_t sz; uint8_t* dst = AMediaCodec_getInputBuffer(sc->codec, in_idx, &sz);
            AHardwareBuffer_lock(sc->buffers[img_idx], AHARDWAREBUFFER_USAGE_CPU_READ_RARE, -1, nullptr, (void**)&dst);
            AHardwareBuffer_unlock(sc->buffers[img_idx], nullptr);
            sc->presentation_time_us = info.presentationTimeUs; // from VK_GOOGLE_display_timing
            AMediaCodec_queueInputBuffer(sc->codec, in_idx, 0, sz, sc->presentation_time_us, 0);
        }
        
        vkSignalSemaphore(sc->device, &(VkSemaphoreSignalInfo){VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO, nullptr, sc->acquire_sem[img_idx], 0});
    }
    return VK_SUCCESS;
}