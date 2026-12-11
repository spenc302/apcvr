
bool publish_projection_gpu(XrSession session,
                            const XrCompositionLayerProjection* projection)
{
    if (!session || !session->vkInterop || !session->vkDevice ||
        !session->vkQueue || !projection || projection->viewCount < 2 ||
        !projection->views || !load_gpu_bridge(session))
        return false;

    const auto& left = projection->views[0];
    const auto& right = projection->views[1];
    XrSwapchain leftChain = left.subImage.swapchain;
    XrSwapchain rightChain = right.subImage.swapchain;
    if (!leftChain || !rightChain || leftChain->session != session ||
        rightChain->session != session ||
        leftChain->lastReleasedImage >= leftChain->images.size() ||
        rightChain->lastReleasedImage >= rightChain->images.size())
        return false;

    const XrRect2Di& lr = left.subImage.imageRect;
    const XrRect2Di& rr = right.subImage.imageRect;
    if (lr.offset.x < 0 || lr.offset.y < 0 || rr.offset.x < 0 ||
        rr.offset.y < 0 || lr.extent.width <= 0 || lr.extent.height <= 0 ||
        lr.extent.width != rr.extent.width || lr.extent.height != rr.extent.height)
        return false;
    const uint32_t w = static_cast<uint32_t>(lr.extent.width);
    const uint32_t h = static_cast<uint32_t>(lr.extent.height);
    if (w > kMaxEyeDimension || h > kMaxEyeDimension ||
        static_cast<uint64_t>(w) * h * 8 > kMaxFrameBytes)
        return false;

    ID3D11Texture2D* lt = leftChain->images[leftChain->lastReleasedImage];
    ID3D11Texture2D* rt = rightChain->images[rightChain->lastReleasedImage];
    IDXGIVkInteropSurface *ls = nullptr, *rs = nullptr;
    if (FAILED(lt->QueryInterface(IID_IDXGIVkInteropSurface,
            reinterpret_cast<void**>(&ls))) ||
        FAILED(rt->QueryInterface(IID_IDXGIVkInteropSurface,
            reinterpret_cast<void**>(&rs)))) {
        if (ls) ls->Release();
        if (rs) rs->Release();
        return false;
    }

    session->vkInterop->FlushRenderingCommands();
    VkImage li = VK_NULL_HANDLE, ri = VK_NULL_HANDLE;
    VkImageLayout ll = VK_IMAGE_LAYOUT_UNDEFINED, rl = VK_IMAGE_LAYOUT_UNDEFINED;
    VkImageCreateInfo linfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    VkImageCreateInfo rinfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    HRESULT lhr = ls->GetVulkanImageInfo(&li, &ll, &linfo);
    HRESULT rhr = rs->GetVulkanImageInfo(&ri, &rl, &rinfo);

    IDXGIVkInteropDevice *ld = nullptr, *rd = nullptr;
    VkInstance linst = VK_NULL_HANDLE, rinst = VK_NULL_HANDLE;
    VkPhysicalDevice lp = VK_NULL_HANDLE, rp = VK_NULL_HANDLE;
    VkDevice ldev = VK_NULL_HANDLE, rdev = VK_NULL_HANDLE;
    if (SUCCEEDED(lhr)) ls->GetDevice(&ld);
    if (SUCCEEDED(rhr)) rs->GetDevice(&rd);
    if (ld) ld->GetVulkanHandles(&linst, &lp, &ldev);
    if (rd) rd->GetVulkanHandles(&rinst, &rp, &rdev);

    bool valid = lhr == S_OK && rhr == S_OK && li && ri &&
        linst == session->vkInstance && rinst == session->vkInstance &&
        lp == session->vkPhysicalDevice && rp == session->vkPhysicalDevice &&
        ldev == session->vkDevice && rdev == session->vkDevice &&
        ll != VK_IMAGE_LAYOUT_UNDEFINED && rl != VK_IMAGE_LAYOUT_UNDEFINED &&
        linfo.imageType == VK_IMAGE_TYPE_2D &&
        rinfo.imageType == VK_IMAGE_TYPE_2D &&
        linfo.mipLevels >= 1 && rinfo.mipLevels >= 1 &&
        linfo.format == VK_FORMAT_R8G8B8A8_UNORM &&
        rinfo.format == VK_FORMAT_R8G8B8A8_UNORM &&
        (linfo.usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) &&
        (rinfo.usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) &&
        linfo.samples == VK_SAMPLE_COUNT_1_BIT &&
        rinfo.samples == VK_SAMPLE_COUNT_1_BIT &&
        left.subImage.imageArrayIndex < linfo.arrayLayers &&
        right.subImage.imageArrayIndex < rinfo.arrayLayers &&
        static_cast<uint32_t>(lr.offset.x) + w <= linfo.extent.width &&
        static_cast<uint32_t>(lr.offset.y) + h <= linfo.extent.height &&
        static_cast<uint32_t>(rr.offset.x) + w <= rinfo.extent.width &&
        static_cast<uint32_t>(rr.offset.y) + h <= rinfo.extent.height;
    if (ld) ld->Release();
    if (rd) rd->Release();
    if (!valid) { ls->Release(); rs->Release(); return false; }

    VkQueue queue = VK_NULL_HANDLE;
    uint32_t family = UINT32_MAX;
    session->vkInterop->GetSubmissionQueue(&queue, &family);
    if (queue != session->vkQueue || family != session->vkQueueFamily) {
        ls->Release(); rs->Release(); return false;
    }

    /* Advance on every GPU attempt, not only successful publishes, so a
     * busy slot never pins the XR loop to the same ring entry. */
    const uint64_t frameId = ++session->gpuFrameId;
    GpuFrameSlot& slot =
        session->gpuSlots[(frameId - 1) % session->gpuSlots.size()];
    if (!slot.published && slot.completionFence &&
        !wait_and_destroy_slot_fence(session, slot, 0)) {
        ls->Release(); rs->Release(); return false;
    }
    if (slot.published) {
        ApcvrGpuBridgeRequest wait{};
        wait.operation = APCVR_GPU_BRIDGE_TRY_WAIT;
        wait.buffer_id = slot.bufferId;
        if (call_gpu_bridge(session, wait) != 0) {
            ls->Release(); rs->Release(); return false;
        }
        if (!wait_and_destroy_slot_fence(session, slot, 0)) {
            ls->Release(); rs->Release(); return false;
        }
        slot.published = false;
        auto destroySemaphore = get_device_proc<PFN_vkDestroySemaphore>(
            session, "vkDestroySemaphore");
        if (slot.producerSemaphore && destroySemaphore)
            destroySemaphore(session->vkDevice, slot.producerSemaphore, nullptr);
        slot.producerSemaphore = VK_NULL_HANDLE;
    }
    if (!ensure_gpu_slot(session, slot, w, h) ||
        !create_exportable_producer_semaphore(session, slot)) {
        ls->Release(); rs->Release(); return false;
    }

    auto reset = get_device_proc<PFN_vkResetCommandBuffer>(session, "vkResetCommandBuffer");
    auto begin = get_device_proc<PFN_vkBeginCommandBuffer>(session, "vkBeginCommandBuffer");
    auto end = get_device_proc<PFN_vkEndCommandBuffer>(session, "vkEndCommandBuffer");
    auto barrier = get_device_proc<PFN_vkCmdPipelineBarrier>(session, "vkCmdPipelineBarrier");
    auto copy = get_device_proc<PFN_vkCmdCopyImage>(session, "vkCmdCopyImage");
    auto submit = get_device_proc<PFN_vkQueueSubmit>(session, "vkQueueSubmit");
    auto waitIdle = get_device_proc<PFN_vkQueueWaitIdle>(session, "vkQueueWaitIdle");
    if (!reset || !begin || !end || !barrier || !copy || !submit) {
        ls->Release(); rs->Release(); return false;
    }

    VkImageSubresourceRange lrange{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1,
        left.subImage.imageArrayIndex, 1};
    VkImageSubresourceRange rrange{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1,
        right.subImage.imageArrayIndex, 1};
    const bool same = li == ri &&
        left.subImage.imageArrayIndex == right.subImage.imageArrayIndex;
    if (ll != VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)
        session->vkInterop->TransitionSurfaceLayout(
            ls, &lrange, ll, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    if (!same && rl != VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)
        session->vkInterop->TransitionSurfaceLayout(
            rs, &rrange, rl, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    /* DXVK records these transitions in its immediate context. Flush them
     * before submitting our command buffer on the shared graphics queue. */
    session->vkInterop->FlushRenderingCommands();

    bool submitted = false;
    if (reset(slot.commandBuffer, 0) == VK_SUCCESS) {
        VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (begin(slot.commandBuffer, &bi) == VK_SUCCESS) {
            VkImageMemoryBarrier acquire{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            acquire.srcAccessMask = 0;
            acquire.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            acquire.oldLayout = slot.initialized
                ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED;
            acquire.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            acquire.srcQueueFamilyIndex = VK_QUEUE_FAMILY_FOREIGN_EXT;
            acquire.dstQueueFamilyIndex = session->vkQueueFamily;
            acquire.image = slot.outputImage;
            acquire.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            barrier(slot.commandBuffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &acquire);

            VkImageCopy lc{};
            lc.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0,
                left.subImage.imageArrayIndex, 1};
            lc.srcOffset = {lr.offset.x, lr.offset.y, 0};
            lc.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            lc.dstOffset = {0, 0, 0};
            lc.extent = {w, h, 1};
            VkImageCopy rc{};
            rc.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0,
                right.subImage.imageArrayIndex, 1};
            rc.srcOffset = {rr.offset.x, rr.offset.y, 0};
            rc.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            rc.dstOffset = {static_cast<int32_t>(w), 0, 0};
            rc.extent = {w, h, 1};
            copy(slot.commandBuffer, li, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                slot.outputImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &lc);
            copy(slot.commandBuffer, ri, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                slot.outputImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &rc);

            VkImageMemoryBarrier release{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            release.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            release.dstAccessMask = 0;
            release.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            release.newLayout = VK_IMAGE_LAYOUT_GENERAL;
            release.srcQueueFamilyIndex = session->vkQueueFamily;
            release.dstQueueFamilyIndex = VK_QUEUE_FAMILY_FOREIGN_EXT;
            release.image = slot.outputImage;
            release.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            barrier(slot.commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &release);

            if (end(slot.commandBuffer) == VK_SUCCESS) {
                VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
                si.commandBufferCount = 1;
                si.pCommandBuffers = &slot.commandBuffer;
                si.signalSemaphoreCount = 1;
                si.pSignalSemaphores = &slot.producerSemaphore;
                session->vkInterop->LockSubmissionQueue();
                VkResult result = submit(session->vkQueue, 1, &si, VK_NULL_HANDLE);
                session->vkInterop->ReleaseSubmissionQueue();
                submitted = result == VK_SUCCESS;
            }
        }
    }

    if (ll != VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)
        session->vkInterop->TransitionSurfaceLayout(
            ls, &lrange, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, ll);
    if (!same && rl != VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL)
        session->vkInterop->TransitionSurfaceLayout(
            rs, &rrange, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, rl);
    /* Ensure DXVK's restored layouts are submitted before returning control
     * to the game and allowing its next D3D11 command batch to run. */
    session->vkInterop->FlushRenderingCommands();
    ls->Release();
    rs->Release();

    /* DXVK restores the source image layouts after our copy submission.
     * Queue an empty fence submission after those restore commands so
     * swapchain destruction cannot race the trailing DXVK work. */
    auto createFence = get_device_proc<PFN_vkCreateFence>(session, "vkCreateFence");
    auto destroyFence = get_device_proc<PFN_vkDestroyFence>(session, "vkDestroyFence");
    if (!createFence || !destroyFence) {
        if (waitIdle) {
            session->vkInterop->LockSubmissionQueue();
            const VkResult idleResult = waitIdle(session->vkQueue);
            session->vkInterop->ReleaseSubmissionQueue();
            if (idleResult == VK_SUCCESS) {
                slot.completionFence = VK_NULL_HANDLE;
            } else {
                session->unsafeSwapchainTeardown = true;
                return false;
            }
        } else {
            session->unsafeSwapchainTeardown = true;
            return false;
        }
    } else {
        VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        VkFence completionFence = VK_NULL_HANDLE;
        if (createFence(session->vkDevice, &fenceInfo, nullptr,
                        &completionFence) != VK_SUCCESS) {
            if (!waitIdle) {
                session->unsafeSwapchainTeardown = true;
                return false;
            }
            session->vkInterop->LockSubmissionQueue();
            const VkResult idleResult = waitIdle(session->vkQueue);
            session->vkInterop->ReleaseSubmissionQueue();
            if (idleResult != VK_SUCCESS) {
                session->unsafeSwapchainTeardown = true;
                return false;
            }
        } else {
            VkSubmitInfo fenceSubmit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
            session->vkInterop->LockSubmissionQueue();
            const VkResult fenceResult = submit(
                session->vkQueue, 1, &fenceSubmit, completionFence);
            session->vkInterop->ReleaseSubmissionQueue();
            if (fenceResult == VK_SUCCESS) {
                slot.completionFence = completionFence;
                slot.sourceLeft = left.subImage.swapchain;
                slot.sourceRight = right.subImage.swapchain;
            } else {
                destroyFence(session->vkDevice, completionFence, nullptr);
                if (!waitIdle) {
                    session->unsafeSwapchainTeardown = true;
                    return false;
                }
                session->vkInterop->LockSubmissionQueue();
                const VkResult idleResult = waitIdle(session->vkQueue);
                session->vkInterop->ReleaseSubmissionQueue();
                if (idleResult != VK_SUCCESS) {
                    session->unsafeSwapchainTeardown = true;
                    return false;
                }
            }
        }
    }

    if (!submitted) return false;
    slot.initialized = true;
    ApcvrGpuBridgeRequest publish{};
    publish.operation = APCVR_GPU_BRIDGE_PUBLISH;
    publish.buffer_id = slot.bufferId;
    publish.frame_id = frameId;
    publish.device = opaque_vulkan_handle(session->vkDevice);
    publish.producer_semaphore = opaque_vulkan_handle(slot.producerSemaphore);
    /* Treat a lost reply as an uncertain publish: the Unix server may
     * already have queued the frame. Keep the slot marked busy until WAIT
     * proves that it is reusable. */
    slot.published = true;
    if (call_gpu_bridge(session, publish) != 0) {
        bool queueIdle = false;
        if (waitIdle) {
            session->vkInterop->LockSubmissionQueue();
            queueIdle = waitIdle(session->vkQueue) == VK_SUCCESS;
            session->vkInterop->ReleaseSubmissionQueue();
        }
        if (queueIdle && !wait_and_destroy_slot_fence(session, slot, 0))
            session->unsafeSwapchainTeardown = true;
        ApcvrGpuBridgeRequest wait{};
        wait.operation = APCVR_GPU_BRIDGE_TRY_WAIT;
        wait.buffer_id = slot.bufferId;
        if (call_gpu_bridge(session, wait) == 0) {
            slot.published = false;
            auto destroySemaphore = get_device_proc<PFN_vkDestroySemaphore>(
                session, "vkDestroySemaphore");
            if (destroySemaphore)
                destroySemaphore(session->vkDevice, slot.producerSemaphore, nullptr);
            slot.producerSemaphore = VK_NULL_HANDLE;
        }
        return false;
    }
    return true;
}

bool publish_projection_gpu_vulkan(
    XrSession session, const XrCompositionLayerProjection* projection)
{
    if (!session || session->graphicsApi != GraphicsApi::Vulkan ||
        !session->vulkanGpuInteropAvailable || !session->vkDevice ||
        !session->vkQueue || !projection ||
        projection->viewCount < 2 || !projection->views ||
        !load_gpu_bridge(session))
        return false;

    const auto& left = projection->views[0];
    const auto& right = projection->views[1];
    XrSwapchain leftChain = left.subImage.swapchain;
    XrSwapchain rightChain = right.subImage.swapchain;
    if (!leftChain || !rightChain || leftChain->session != session ||
        rightChain->session != session ||
        leftChain->lastReleasedImage >= leftChain->vkImages.size() ||
        rightChain->lastReleasedImage >= rightChain->vkImages.size())
        return false;

    const XrRect2Di& lr = left.subImage.imageRect;
    const XrRect2Di& rr = right.subImage.imageRect;
    if (lr.offset.x < 0 || lr.offset.y < 0 || rr.offset.x < 0 ||
        rr.offset.y < 0 || lr.extent.width <= 0 || lr.extent.height <= 0 ||
        lr.extent.width != rr.extent.width || lr.extent.height != rr.extent.height)
        return false;
    const uint32_t width = static_cast<uint32_t>(lr.extent.width);
    const uint32_t height = static_cast<uint32_t>(lr.extent.height);
    if (!width || !height || width > kMaxEyeDimension ||
        height > kMaxEyeDimension ||
        static_cast<uint64_t>(width) * height * 8 > kMaxFrameBytes ||
        left.subImage.imageArrayIndex >= leftChain->arraySize ||
        right.subImage.imageArrayIndex >= rightChain->arraySize)
        return false;

    VkImage leftImage = leftChain->vkImages[leftChain->lastReleasedImage];
    VkImage rightImage = rightChain->vkImages[rightChain->lastReleasedImage];
    if (!leftImage || !rightImage ||
        !leftChain->vkImageInitialized[leftChain->lastReleasedImage] ||
        !rightChain->vkImageInitialized[rightChain->lastReleasedImage] ||
        static_cast<uint32_t>(lr.offset.x) + width > leftChain->width ||
        static_cast<uint32_t>(lr.offset.y) + height > leftChain->height ||
        static_cast<uint32_t>(rr.offset.x) + width > rightChain->width ||
        static_cast<uint32_t>(rr.offset.y) + height > rightChain->height)
        return false;

    const uint64_t frameId = ++session->gpuFrameId;
    GpuFrameSlot& slot =
        session->gpuSlots[(frameId - 1) % session->gpuSlots.size()];
    if (!slot.published && slot.completionFence &&
        !wait_and_destroy_slot_fence(session, slot, 0))
        return false;
    if (slot.published)
    {
        ApcvrGpuBridgeRequest wait{};
        wait.operation = APCVR_GPU_BRIDGE_TRY_WAIT;
        wait.buffer_id = slot.bufferId;
        if (call_gpu_bridge(session, wait) != 0) return false;
        if (!wait_and_destroy_slot_fence(session, slot, 0)) return false;
        slot.published = false;
        auto destroySemaphore = get_device_proc<PFN_vkDestroySemaphore>(
            session, "vkDestroySemaphore");
        if (slot.producerSemaphore && destroySemaphore)
            destroySemaphore(session->vkDevice, slot.producerSemaphore, nullptr);
        slot.producerSemaphore = VK_NULL_HANDLE;
    }
    if (!ensure_gpu_slot(session, slot, width, height) ||
        !create_exportable_producer_semaphore(session, slot))
        return false;

    auto reset = get_device_proc<PFN_vkResetCommandBuffer>(session, "vkResetCommandBuffer");
    auto begin = get_device_proc<PFN_vkBeginCommandBuffer>(session, "vkBeginCommandBuffer");
    auto end = get_device_proc<PFN_vkEndCommandBuffer>(session, "vkEndCommandBuffer");
    auto barrier = get_device_proc<PFN_vkCmdPipelineBarrier>(session, "vkCmdPipelineBarrier");
    auto copy = get_device_proc<PFN_vkCmdCopyImage>(session, "vkCmdCopyImage");
    auto submit = get_device_proc<PFN_vkQueueSubmit>(session, "vkQueueSubmit");
    auto waitIdle = get_device_proc<PFN_vkQueueWaitIdle>(session, "vkQueueWaitIdle");
    auto createFence = get_device_proc<PFN_vkCreateFence>(session, "vkCreateFence");
    auto destroyFence = get_device_proc<PFN_vkDestroyFence>(session, "vkDestroyFence");
    if (!reset || !begin || !end || !barrier || !copy || !submit ||
        !createFence || !destroyFence)
        return false;

    if (reset(slot.commandBuffer, 0) != VK_SUCCESS) return false;
    VkCommandBufferBeginInfo beginInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    if (begin(slot.commandBuffer, &beginInfo) != VK_SUCCESS) return false;

    VkImageMemoryBarrier barriers[3]{};
    uint32_t barrierCount = 0;
    VkImageMemoryBarrier& targetAcquire = barriers[barrierCount++];
    targetAcquire.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    targetAcquire.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    targetAcquire.oldLayout = slot.initialized
        ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED;
    targetAcquire.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    targetAcquire.srcQueueFamilyIndex = VK_QUEUE_FAMILY_FOREIGN_EXT;
    targetAcquire.dstQueueFamilyIndex = session->vkQueueFamily;
    targetAcquire.image = slot.outputImage;
    targetAcquire.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

    auto makeSourceBarrier = [](VkImage image, uint32_t layer) {
        VkImageMemoryBarrier value{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        value.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        value.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        value.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        value.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        value.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        value.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        value.image = image;
        value.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, layer, 1};
        return value;
    };
    const uint32_t leftLayer = left.subImage.imageArrayIndex;
    const uint32_t rightLayer = right.subImage.imageArrayIndex;
    barriers[barrierCount++] = makeSourceBarrier(leftImage, leftLayer);
    const bool sameSource = leftImage == rightImage && leftLayer == rightLayer;
    if (!sameSource)
        barriers[barrierCount++] = makeSourceBarrier(rightImage, rightLayer);

    barrier(slot.commandBuffer,
        VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT |
            VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
        VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
        0, nullptr, 0, nullptr, barrierCount, barriers);

    VkImageCopy leftCopy{};
    leftCopy.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, leftLayer, 1};
    leftCopy.srcOffset = {lr.offset.x, lr.offset.y, 0};
    leftCopy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    leftCopy.dstOffset = {0, 0, 0};
    leftCopy.extent = {width, height, 1};
    copy(slot.commandBuffer, leftImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
         slot.outputImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &leftCopy);

    VkImageCopy rightCopy{};
    rightCopy.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, rightLayer, 1};
    rightCopy.srcOffset = {rr.offset.x, rr.offset.y, 0};
    rightCopy.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    rightCopy.dstOffset = {static_cast<int32_t>(width), 0, 0};
    rightCopy.extent = {width, height, 1};
    copy(slot.commandBuffer, rightImage, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
         slot.outputImage, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &rightCopy);

    VkImageMemoryBarrier releases[3]{};
    uint32_t releaseCount = 0;
    auto makeSourceRelease = [](VkImage image, uint32_t layer) {
        VkImageMemoryBarrier value{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        value.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        value.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                              VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        value.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        value.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        value.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        value.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        value.image = image;
        value.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, layer, 1};
        return value;
    };
    releases[releaseCount++] = makeSourceRelease(leftImage, leftLayer);
    if (!sameSource)
        releases[releaseCount++] = makeSourceRelease(rightImage, rightLayer);
    VkImageMemoryBarrier& targetRelease = releases[releaseCount++];
    targetRelease.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
    targetRelease.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    targetRelease.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    targetRelease.newLayout = VK_IMAGE_LAYOUT_GENERAL;
    targetRelease.srcQueueFamilyIndex = session->vkQueueFamily;
    targetRelease.dstQueueFamilyIndex = VK_QUEUE_FAMILY_FOREIGN_EXT;
    targetRelease.image = slot.outputImage;
    targetRelease.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    barrier(slot.commandBuffer, VK_PIPELINE_STAGE_TRANSFER_BIT,
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT |
            VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT,
        0, 0, nullptr, 0, nullptr, releaseCount, releases);

    if (end(slot.commandBuffer) != VK_SUCCESS) return false;
    VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence completionFence = VK_NULL_HANDLE;
    if (createFence(session->vkDevice, &fenceInfo, nullptr,
                    &completionFence) != VK_SUCCESS)
        return false;
    VkSubmitInfo submitInfo{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submitInfo.commandBufferCount = 1;
    submitInfo.pCommandBuffers = &slot.commandBuffer;
    submitInfo.signalSemaphoreCount = 1;
    submitInfo.pSignalSemaphores = &slot.producerSemaphore;
    if (submit(session->vkQueue, 1, &submitInfo, completionFence) != VK_SUCCESS)
    {
        destroyFence(session->vkDevice, completionFence, nullptr);
        return false;
    }
    slot.completionFence = completionFence;
    slot.sourceLeft = left.subImage.swapchain;
    slot.sourceRight = right.subImage.swapchain;
    slot.initialized = true;
    slot.published = true;
    ApcvrGpuBridgeRequest publish{};
    publish.operation = APCVR_GPU_BRIDGE_PUBLISH;
    publish.buffer_id = slot.bufferId;
    publish.frame_id = frameId;
    publish.device = opaque_vulkan_handle(session->vkDevice);
    publish.producer_semaphore = opaque_vulkan_handle(slot.producerSemaphore);
    if (call_gpu_bridge(session, publish) != 0)
    {
        const bool queueIdle = waitIdle && waitIdle(session->vkQueue) == VK_SUCCESS;
        if (queueIdle && !wait_and_destroy_slot_fence(session, slot, 0))
            session->unsafeSwapchainTeardown = true;
        ApcvrGpuBridgeRequest wait{};
        wait.operation = APCVR_GPU_BRIDGE_TRY_WAIT;
        wait.buffer_id = slot.bufferId;
        if (call_gpu_bridge(session, wait) == 0 && queueIdle)
        {
            slot.published = false;
            auto destroySemaphore = get_device_proc<PFN_vkDestroySemaphore>(
                session, "vkDestroySemaphore");
            if (destroySemaphore)
                destroySemaphore(session->vkDevice, slot.producerSemaphore, nullptr);
            slot.producerSemaphore = VK_NULL_HANDLE;
        }
        return false;
    }
    return true;
}

void release_gpu_resources(XrSession session)
{
    if (!session) return;
    auto destroySemaphore = get_device_proc<PFN_vkDestroySemaphore>(
        session, "vkDestroySemaphore");
    auto destroyPool = get_device_proc<PFN_vkDestroyCommandPool>(
        session, "vkDestroyCommandPool");
    /* DXVK owns the D3D11 submission queue and exposes an explicit lock.
     * The Vulkan binding does not permit arbitrary queue access from session
     * teardown, so published Vulkan slots are retired through the broker's
     * producer/consumer fence chain instead of vkQueueWaitIdle here. */
    auto waitIdle = get_device_proc<PFN_vkQueueWaitIdle>(session, "vkQueueWaitIdle");
    if (session->graphicsApi == GraphicsApi::D3D11 &&
        waitIdle && session->vkQueue && session->vkInterop) {
        session->vkInterop->LockSubmissionQueue();
        (void)waitIdle(session->vkQueue);
        session->vkInterop->ReleaseSubmissionQueue();
    }
    for (auto& slot : session->gpuSlots) {
        if (!wait_and_destroy_slot_fence(session, slot, UINT64_MAX)) {
            /* Never destroy a command pool or source swapchain resource while
             * a submitted producer command buffer may still be executing. */
            session->unsafeSwapchainTeardown = true;
            slot = {};
            continue;
        }
        if (slot.bufferId && session->gpuBridgeCall) {
            ApcvrGpuBridgeRequest request{};
            request.operation = APCVR_GPU_BRIDGE_RELEASE;
            request.buffer_id = slot.bufferId;
            (void)call_gpu_bridge(session, request);
        }
        if (slot.producerSemaphore && destroySemaphore)
            destroySemaphore(session->vkDevice, slot.producerSemaphore, nullptr);
        if (slot.commandPool && destroyPool)
            destroyPool(session->vkDevice, slot.commandPool, nullptr);
        slot = {};
    }
}

void unload_gpu_bridge(XrSession session)
{
    if (!session) return;
    if (session->vkInterop) {
        session->vkInterop->Release();
        session->vkInterop = nullptr;
    }
    if (session->wineVulkanModule) {
        FreeLibrary(session->wineVulkanModule);
        session->wineVulkanModule = nullptr;
    }
    session->gpuBridgeCall = nullptr;
    session->vkGetInstanceProcAddr = nullptr;
    session->vkGetDeviceProcAddr = nullptr;
}
