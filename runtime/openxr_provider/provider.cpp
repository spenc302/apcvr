#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D11
#define XR_USE_GRAPHICS_API_D3D12
#define XR_USE_GRAPHICS_API_VULKAN
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <d3d11.h>
#include <d3d12.h>
#include <dxgi.h>
#include <dxgi1_2.h>
#include <vulkan/vulkan.h>
#include "apcvr_gpu_bridge.h"
#include "dxvk_vulkan_interop.h"
#define XR_NO_PROTOTYPES
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>
#include <openxr/openxr_loader_negotiation.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cerrno>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

extern "C" XrResult XRAPI_CALL xrGetInstanceProcAddr(
    XrInstance instance, const char* name, PFN_xrVoidFunction* function);

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "ws2_32.lib")

namespace {

constexpr uint32_t kFrameMagic = 0x41504358; /* APCX */
constexpr uint32_t kTrackingFloats = 29;
constexpr uint32_t kMaxEyeDimension = 2048;
constexpr uint32_t kMaxFrameBytes = 32u * 1024u * 1024u;
constexpr XrSystemId kSystemId = 1;
constexpr XrDuration kFramePeriod = 13'888'889; /* 72 Hz */

struct SharedTracking {
    volatile LONG sequence;
    float values[kTrackingFloats];
};

struct SharedFrameHeader {
    volatile LONG sequence;
    uint32_t magic;
    uint32_t width;
    uint32_t height;
    uint32_t byteCount;
    uint64_t frameId;
    uint64_t reserved;
};

static_assert(sizeof(SharedTracking) == 120, "Quest tracking IPC layout changed");
static_assert(sizeof(SharedFrameHeader) == 40, "OpenXR frame IPC layout changed");

} // namespace

/* OpenXR opaque handles are declared in the global namespace by openxr.h. */
struct GpuFrameSlot {
    uint64_t bufferId = 0;
    VkImage outputImage = VK_NULL_HANDLE;
    VkSemaphore producerSemaphore = VK_NULL_HANDLE;
    VkCommandPool commandPool = VK_NULL_HANDLE;
    VkCommandBuffer commandBuffer = VK_NULL_HANDLE;
    VkFence completionFence = VK_NULL_HANDLE;
    XrSwapchain sourceLeft = XR_NULL_HANDLE;
    XrSwapchain sourceRight = XR_NULL_HANDLE;
    bool initialized = false;
    bool published = false;
};

using ApcvrGpuBridgeCall = LONG (WINAPI *)(ApcvrGpuBridgeRequest*);

struct XrInstance_T;
struct XrSession_T;
struct XrSpace_T;
struct XrSwapchain_T;
struct XrActionSet_T;
struct XrAction_T;

enum class GraphicsApi { D3D11, D3D12, Vulkan };

struct XrInstance_T {
    bool d3d11Enabled = false;
    bool d3d12Enabled = false;
    bool vulkanEnabled = false;
    std::vector<VkInstance> vulkanInstances;
    std::vector<XrSession> sessions;
    std::unordered_map<std::string, XrPath> paths;
    std::unordered_map<XrPath, std::string> pathNames;
    XrPath nextPath = 1;
};

struct XrSession_T {
    XrInstance instance = XR_NULL_HANDLE;
    GraphicsApi graphicsApi = GraphicsApi::D3D11;
    ID3D11Device* device = nullptr;
    ID3D12Device* device12 = nullptr;
    ID3D12CommandQueue* queue12 = nullptr;
    ID3D11DeviceContext* context = nullptr;
    IDXGIVkInteropDevice1* vkInterop = nullptr;
    VkInstance vkInstance = VK_NULL_HANDLE;
    VkPhysicalDevice vkPhysicalDevice = VK_NULL_HANDLE;
    VkDevice vkDevice = VK_NULL_HANDLE;
    VkQueue vkQueue = VK_NULL_HANDLE;
    uint32_t vkQueueFamily = UINT32_MAX;
    uint32_t vkQueueIndex = 0;
    HMODULE wineVulkanModule = nullptr;
    ApcvrGpuBridgeCall gpuBridgeCall = nullptr;
    bool gpuBridgeLoadAttempted = false;
    bool vulkanGpuInteropAvailable = false;
    bool unsafeSwapchainTeardown = false;
    PFN_vkGetInstanceProcAddr vkGetInstanceProcAddr = nullptr;
    PFN_vkGetDeviceProcAddr vkGetDeviceProcAddr = nullptr;
    std::array<GpuFrameSlot, 3> gpuSlots{};
    uint64_t gpuFrameId = 0;
    XrSessionState state = XR_SESSION_STATE_IDLE;
    bool running = false;
    bool frameWaited = false;
    bool frameBegun = false;
    XrTime predictedTime = 0;
    std::chrono::steady_clock::time_point nextFrameDeadline{};
    std::vector<XrSwapchain> swapchains;
    std::vector<XrActionSet> actionSets;
};

struct XrSpace_T {
    XrSession session = XR_NULL_HANDLE;
    XrReferenceSpaceType referenceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    XrPosef offset{{0, 0, 0, 1}, {0, 0, 0}};
    XrAction action = XR_NULL_HANDLE;
    XrPath subactionPath = XR_NULL_PATH;
};

struct XrSwapchain_T {
    XrSession session = XR_NULL_HANDLE;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t arraySize = 1;
    DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM;
    std::vector<ID3D11Texture2D*> images;
    std::vector<ID3D11Texture2D*> stagingImages;
    std::vector<ID3D12Resource*> images12;
    std::vector<VkImage> vkImages;
    std::vector<VkDeviceMemory> vkMemory;
    std::vector<bool> vkImageInitialized;
    uint32_t nextImage = 0;
    uint32_t acquiredImage = UINT32_MAX;
    uint32_t lastReleasedImage = UINT32_MAX;
};

struct XrActionSet_T {
    XrInstance instance = XR_NULL_HANDLE;
    std::string name;
    std::string localizedName;
    std::vector<XrAction> actions;
};

struct XrAction_T {
    XrActionSet actionSet = XR_NULL_HANDLE;
    std::string name;
    std::string localizedName;
    XrActionType type = XR_ACTION_TYPE_BOOLEAN_INPUT;
    std::vector<XrPath> subactionPaths;
    std::vector<std::string> bindings;
};

namespace {

std::mutex g_mutex;
std::unordered_map<XrSession, std::vector<XrEventDataBuffer>> g_events;
std::unordered_map<XrInstance, std::vector<XrActionSet>> g_instanceActionSets;
std::string g_trackingPath;
std::string g_framePath;
std::string g_hapticHost;
uint16_t g_hapticPort = 0;
HANDLE g_trackingFile = INVALID_HANDLE_VALUE;
HANDLE g_trackingMapping = nullptr;
SharedTracking* g_tracking = nullptr;
HANDLE g_frameFile = INVALID_HANDLE_VALUE;
HANDLE g_frameMapping = nullptr;
uint8_t* g_frameMemory = nullptr;
SOCKET g_hapticSocket = INVALID_SOCKET;
uint64_t g_frameId = 0;
bool g_winsockReady = false;

XrTime now_ns()
{
    return static_cast<XrTime>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
}

std::string to_windows_path(const char* value)
{
    if (!value || !*value) return {};
    std::string path(value);
    if (!path.empty() && path[0] == '/')
        return std::string("Z:") + path;
    return path;
}

bool map_tracking()
{
    if (g_tracking) return true;
    char value[1024]{};
    DWORD length = GetEnvironmentVariableA("APCVR_QUEST_STATE_FILE", value, sizeof(value));
    if (!length || length >= sizeof(value)) return false;
    g_trackingPath = to_windows_path(value);
    g_trackingFile = CreateFileA(g_trackingPath.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (g_trackingFile == INVALID_HANDLE_VALUE) return false;
    g_trackingMapping = CreateFileMappingA(g_trackingFile, nullptr, PAGE_READONLY,
        0, sizeof(SharedTracking), nullptr);
    if (!g_trackingMapping) return false;
    g_tracking = static_cast<SharedTracking*>(
        MapViewOfFile(g_trackingMapping, FILE_MAP_READ, 0, 0, sizeof(SharedTracking)));
    return g_tracking != nullptr;
}

bool read_tracking(float (&values)[kTrackingFloats])
{
    if (!map_tracking()) return false;
    for (unsigned attempt = 0; attempt < 8; ++attempt)
    {
        const LONG before = g_tracking->sequence;
        if (before & 1) continue;
        MemoryBarrier();
        std::memcpy(values, g_tracking->values, sizeof(values));
        MemoryBarrier();
        const LONG after = g_tracking->sequence;
        if (before == after && !(after & 1))
        {
            const double stamp = values[28];
            const double now = static_cast<double>(GetTickCount64());
            /* Android elapsedRealtime and GetTickCount64 are both uptime
               clocks; reject stale controller samples before exposing poses. */
            if (stamp > 0.0 && std::abs(now - stamp) < 500.0) return true;
        }
    }
    return false;
}

bool map_frame_output()
{
    if (g_frameMemory) return true;
    char value[1024]{};
    DWORD length = GetEnvironmentVariableA("APCVR_QUEST_FRAME_FILE", value, sizeof(value));
    if (!length || length >= sizeof(value)) return false;
    g_framePath = to_windows_path(value);
    g_frameFile = CreateFileA(g_framePath.c_str(), GENERIC_READ | GENERIC_WRITE,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
        FILE_ATTRIBUTE_NORMAL, nullptr);
    if (g_frameFile == INVALID_HANDLE_VALUE) return false;

    LARGE_INTEGER size{};
    size.QuadPart = sizeof(SharedFrameHeader) + kMaxFrameBytes;
    LARGE_INTEGER currentSize{};
    if (!GetFileSizeEx(g_frameFile, &currentSize)) return false;
    if (currentSize.QuadPart < size.QuadPart)
    {
        if (!SetFilePointerEx(g_frameFile, size, nullptr, FILE_BEGIN) ||
            !SetEndOfFile(g_frameFile)) return false;
    }
    g_frameMapping = CreateFileMappingA(g_frameFile, nullptr, PAGE_READWRITE,
        0, 0, nullptr);
    if (!g_frameMapping) return false;
    g_frameMemory = static_cast<uint8_t*>(MapViewOfFile(
        g_frameMapping, FILE_MAP_WRITE, 0, 0,
        sizeof(SharedFrameHeader) + kMaxFrameBytes));
    if (!g_frameMemory) return false;
    auto* header = reinterpret_cast<SharedFrameHeader*>(g_frameMemory);
    InterlockedExchange(&header->sequence, 0);
    header->magic = 0;
    header->width = 0;
    header->height = 0;
    header->byteCount = 0;
    header->frameId = 0;
    header->reserved = 0;
    MemoryBarrier();
    return true;
}

void queue_event(XrSession session, XrSessionState state)
{
    XrEventDataSessionStateChanged event{};
    event.type = XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED;
    event.session = session;
    event.state = state;
    event.time = now_ns();
    XrEventDataBuffer buffer{};
    std::memcpy(&buffer, &event, sizeof(event));
    std::lock_guard<std::mutex> lock(g_mutex);
    g_events[session].push_back(buffer);
}

XrPosef pose_from_tracking(const float* v, int positionOffset)
{
    XrPosef pose{};
    pose.orientation = {v[7], v[8], v[9], v[10]};
    if (positionOffset == 11)
        pose.position = {v[11], v[12], v[13]};
    else
    {
        pose.position = {v[positionOffset], v[positionOffset + 1],
                         v[positionOffset + 2]};
        pose.orientation = {v[positionOffset + 3], v[positionOffset + 4],
                            v[positionOffset + 5], v[positionOffset + 6]};
    }
    return pose;
}

bool is_left_path(XrInstance instance, XrPath path)
{
    if (!path) return false;
    auto it = instance->pathNames.find(path);
    if (it == instance->pathNames.end()) return false;
    const std::string& name = it->second;
    return name == "/user/hand/left" ||
           name.rfind("/user/hand/left/", 0) == 0;
}

std::string path_name(XrInstance instance, XrPath path)
{
    auto it = instance->pathNames.find(path);
    return it == instance->pathNames.end() ? std::string() : it->second;
}

void rotate_vector(const XrQuaternionf& q, const XrVector3f& v, XrVector3f& out)
{
    const XrVector3f u{q.x, q.y, q.z};
    const float dot = u.x*v.x + u.y*v.y + u.z*v.z;
    const float uu = u.x*u.x + u.y*u.y + u.z*u.z;
    const XrVector3f cross{
        u.y*v.z - u.z*v.y,
        u.z*v.x - u.x*v.z,
        u.x*v.y - u.y*v.x
    };
    out = {
        2.0f*dot*u.x + (q.w*q.w-uu)*v.x + 2.0f*q.w*cross.x,
        2.0f*dot*u.y + (q.w*q.w-uu)*v.y + 2.0f*q.w*cross.y,
        2.0f*dot*u.z + (q.w*q.w-uu)*v.z + 2.0f*q.w*cross.z
    };
}

XrQuaternionf multiply_quaternion(const XrQuaternionf& a, const XrQuaternionf& b)
{
    return {
        a.w*b.x + a.x*b.w + a.y*b.z - a.z*b.y,
        a.w*b.y - a.x*b.z + a.y*b.w + a.z*b.x,
        a.w*b.z + a.x*b.y - a.y*b.x + a.z*b.w,
        a.w*b.w - a.x*b.x - a.y*b.y - a.z*b.z
    };
}

XrPosef compose_pose(const XrPosef& parent, const XrPosef& child)
{
    XrPosef result{};
    result.orientation = multiply_quaternion(parent.orientation, child.orientation);
    XrVector3f translated{};
    rotate_vector(parent.orientation, child.position, translated);
    result.position = {
        parent.position.x + translated.x,
        parent.position.y + translated.y,
        parent.position.z + translated.z
    };
    return result;
}

XrPosef inverse_pose(const XrPosef& pose)
{
    XrPosef result{};
    result.orientation = {-pose.orientation.x, -pose.orientation.y,
                          -pose.orientation.z, pose.orientation.w};
    const XrVector3f negative{-pose.position.x, -pose.position.y, -pose.position.z};
    rotate_vector(result.orientation, negative, result.position);
    return result;
}

bool send_haptic(XrAction action, XrPath subaction, float amplitude, uint32_t durationMs)
{
    if (!action) return false;
    if (g_hapticSocket == INVALID_SOCKET)
    {
        char host[128]{}, port[32]{};
        DWORD h = GetEnvironmentVariableA("APCVR_QUEST_HAPTIC_HOST", host, sizeof(host));
        DWORD p = GetEnvironmentVariableA("APCVR_QUEST_HAPTIC_PORT", port, sizeof(port));
        if (!h || !p) return false;
        g_hapticHost = host;
        const long parsed = std::strtol(port, nullptr, 10);
        if (parsed < 1 || parsed > 65535) return false;
        g_hapticPort = static_cast<uint16_t>(parsed);
        WSADATA data{};
        if (WSAStartup(MAKEWORD(2, 2), &data) != 0) return false;
        g_winsockReady = true;
        g_hapticSocket = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (g_hapticSocket == INVALID_SOCKET) return false;
    }
    bool left = is_left_path(action->actionSet->instance, subaction);
    if (!subaction)
    {
        for (const auto& binding : action->bindings)
        {
            if (binding.find("/left/") != std::string::npos) { left = true; break; }
            if (binding.find("/right/") != std::string::npos) { left = false; break; }
        }
    }
    sockaddr_in target{};
    target.sin_family = AF_INET;
    target.sin_port = htons(g_hapticPort);
    target.sin_addr.s_addr = inet_addr(g_hapticHost.c_str());
    if (target.sin_addr.s_addr == INADDR_NONE) return false;

    uint8_t packet[15]{};
    const uint32_t magic = htonl(0x41504349); /* APCI */
    uint32_t ampBits = 0;
    std::memcpy(&ampBits, &amplitude, sizeof(ampBits));
    ampBits = htonl(ampBits);
    const uint32_t duration = htonl(durationMs);
    std::memcpy(packet, &magic, 4);
    packet[4] = 1;
    packet[5] = 4;
    packet[6] = left ? 0 : 1;
    std::memcpy(packet + 7, &ampBits, 4);
    std::memcpy(packet + 11, &duration, 4);
    return sendto(g_hapticSocket, reinterpret_cast<const char*>(packet),
        sizeof(packet), 0, reinterpret_cast<const sockaddr*>(&target),
        sizeof(target)) == sizeof(packet);
}

bool wait_and_destroy_slot_fence(
    XrSession session, GpuFrameSlot& slot, uint64_t timeoutNanoseconds)
{
    if (!slot.completionFence) return true;
    if (!session || !session->vkDevice || !session->vkGetDeviceProcAddr)
        return false;
    auto waitForFences = reinterpret_cast<PFN_vkWaitForFences>(
        session->vkGetDeviceProcAddr(session->vkDevice, "vkWaitForFences"));
    auto destroyFence = reinterpret_cast<PFN_vkDestroyFence>(
        session->vkGetDeviceProcAddr(session->vkDevice, "vkDestroyFence"));
    if (!waitForFences || !destroyFence ||
        waitForFences(session->vkDevice, 1, &slot.completionFence,
                      VK_TRUE, timeoutNanoseconds) != VK_SUCCESS)
        return false;
    destroyFence(session->vkDevice, slot.completionFence, nullptr);
    slot.completionFence = VK_NULL_HANDLE;
    slot.sourceLeft = XR_NULL_HANDLE;
    slot.sourceRight = XR_NULL_HANDLE;
    return true;
}

bool wait_for_swapchain_gpu_usage(XrSwapchain swapchain)
{
    if (!swapchain || !swapchain->session) return true;
    XrSession session = swapchain->session;
    if (!session->vkDevice || !session->vkGetDeviceProcAddr) return true;
    auto waitForFences = reinterpret_cast<PFN_vkWaitForFences>(
        session->vkGetDeviceProcAddr(session->vkDevice, "vkWaitForFences"));
    auto destroyFence = reinterpret_cast<PFN_vkDestroyFence>(
        session->vkGetDeviceProcAddr(session->vkDevice, "vkDestroyFence"));
    for (auto& slot : session->gpuSlots)
    {
        if (!slot.completionFence ||
            (slot.sourceLeft != swapchain && slot.sourceRight != swapchain))
            continue;
        if (!wait_and_destroy_slot_fence(session, slot, UINT64_MAX))
        {
            session->unsafeSwapchainTeardown = true;
            return false;
        }
    }
    return true;
}

void release_swapchain(XrSwapchain swapchain)
{
    if (!swapchain) return;
    if (swapchain->session)
        (void)wait_for_swapchain_gpu_usage(swapchain);
    if (!swapchain->session || !swapchain->session->unsafeSwapchainTeardown)
    {
        for (auto* staging : swapchain->stagingImages) if (staging) staging->Release();
        for (auto* image : swapchain->images) if (image) image->Release();
        for (auto* image : swapchain->images12) if (image) image->Release();
        if (swapchain->session &&
            swapchain->session->graphicsApi == GraphicsApi::Vulkan &&
            swapchain->session->vkGetDeviceProcAddr)
        {
            auto destroyImage = reinterpret_cast<PFN_vkDestroyImage>(
                swapchain->session->vkGetDeviceProcAddr(
                    swapchain->session->vkDevice, "vkDestroyImage"));
            auto freeMemory = reinterpret_cast<PFN_vkFreeMemory>(
                swapchain->session->vkGetDeviceProcAddr(
                    swapchain->session->vkDevice, "vkFreeMemory"));
            for (VkImage image : swapchain->vkImages)
                if (image && destroyImage)
                    destroyImage(swapchain->session->vkDevice, image, nullptr);
            for (VkDeviceMemory memory : swapchain->vkMemory)
                if (memory && freeMemory)
                    freeMemory(swapchain->session->vkDevice, memory, nullptr);
        }
    }
    swapchain->stagingImages.clear();
    swapchain->images.clear();
    swapchain->images12.clear();
    swapchain->vkImages.clear();
    swapchain->vkMemory.clear();
    swapchain->vkImageInitialized.clear();
}

bool copy_eye(XrSwapchain swapchain, uint32_t arrayIndex,
              const XrRect2Di& rect, uint8_t* destination,
              uint32_t destinationWidth, uint32_t destinationHeight,
              uint32_t xOffset)
{
    if (!swapchain || arrayIndex >= swapchain->arraySize ||
        rect.offset.x < 0 || rect.offset.y < 0 ||
        rect.extent.width <= 0 || rect.extent.height <= 0 ||
        static_cast<uint32_t>(rect.extent.width) > kMaxEyeDimension ||
        static_cast<uint32_t>(rect.extent.height) > kMaxEyeDimension)
        return false;

    const uint32_t width = static_cast<uint32_t>(rect.extent.width);
    const uint32_t height = static_cast<uint32_t>(rect.extent.height);
    if (destinationHeight != height || xOffset + width > destinationWidth)
        return false;

    const uint32_t imageIndex = swapchain->lastReleasedImage;
    if (imageIndex >= swapchain->images.size()) return false;
    ID3D11Texture2D* source = swapchain->images[imageIndex];

    D3D11_TEXTURE2D_DESC desc{};
    source->GetDesc(&desc);
    if (desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM ||
        desc.SampleDesc.Count != 1 ||
        static_cast<uint32_t>(std::max(0, rect.offset.x)) + width > desc.Width ||
        static_cast<uint32_t>(std::max(0, rect.offset.y)) + height > desc.Height)
        return false;

    const size_t stagingIndex =
        static_cast<size_t>(imageIndex) * swapchain->arraySize + arrayIndex;
    const size_t stagingCount =
        swapchain->images.size() * static_cast<size_t>(swapchain->arraySize);
    if (swapchain->stagingImages.size() != stagingCount)
        swapchain->stagingImages.resize(stagingCount, nullptr);

    ID3D11Texture2D*& staging = swapchain->stagingImages[stagingIndex];
    if (staging)
    {
        D3D11_TEXTURE2D_DESC cachedDesc{};
        staging->GetDesc(&cachedDesc);
        if (cachedDesc.Width != width || cachedDesc.Height != height ||
            cachedDesc.Format != desc.Format)
        {
            staging->Release();
            staging = nullptr;
        }
    }
    if (!staging)
    {
        D3D11_TEXTURE2D_DESC stagingDesc{};
        stagingDesc.Width = width;
        stagingDesc.Height = height;
        stagingDesc.MipLevels = 1;
        stagingDesc.ArraySize = 1;
        stagingDesc.Format = desc.Format;
        stagingDesc.SampleDesc.Count = 1;
        stagingDesc.Usage = D3D11_USAGE_STAGING;
        stagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(swapchain->session->device->CreateTexture2D(
                &stagingDesc, nullptr, &staging)))
            return false;
    }

    D3D11_BOX box{};
    box.left = static_cast<UINT>(rect.offset.x);
    box.top = static_cast<UINT>(rect.offset.y);
    box.front = 0;
    box.right = box.left + width;
    box.bottom = box.top + height;
    box.back = 1;
    const UINT sourceSubresource = D3D11CalcSubresource(0, arrayIndex, desc.MipLevels);
    swapchain->session->context->CopySubresourceRegion(
        staging, 0, 0, 0, 0, source, sourceSubresource, &box);
    swapchain->session->context->Flush();

    D3D11_MAPPED_SUBRESOURCE mapped{};
    const HRESULT hr = swapchain->session->context->Map(
        staging, 0, D3D11_MAP_READ, 0, &mapped);
    if (FAILED(hr)) return false;

    for (uint32_t row = 0; row < height; ++row)
    {
        const uint8_t* src = static_cast<const uint8_t*>(mapped.pData) +
                             static_cast<size_t>(row) * mapped.RowPitch;
        uint8_t* dst = destination +
                       (static_cast<size_t>(row) * destinationWidth + xOffset) * 4;
        std::memcpy(dst, src, static_cast<size_t>(width) * 4);
    }
    swapchain->session->context->Unmap(staging, 0);
    return true;
}


template<typename T>
uint64_t opaque_vulkan_handle(T handle)
{
    if constexpr (std::is_pointer_v<T>)
        return static_cast<uint64_t>(reinterpret_cast<uintptr_t>(handle));
    else
        return static_cast<uint64_t>(handle);
}

template<typename T>
T vulkan_handle_from_opaque(uint64_t value)
{
    if constexpr (std::is_pointer_v<T>)
        return reinterpret_cast<T>(static_cast<uintptr_t>(value));
    else
        return static_cast<T>(value);
}

bool load_gpu_bridge(XrSession session)
{
    if (session->gpuBridgeCall && session->vkGetInstanceProcAddr &&
        session->vkGetDeviceProcAddr) return true;
    if (session->gpuBridgeLoadAttempted) return false;
    session->gpuBridgeLoadAttempted = true;
    /* Both entry points must come from Wine's builtin Vulkan PE module.
     * Falling back to a native vulkan-1.dll would pass Wine client handles to
     * a host loader and violate the PE/Unix handle boundary. */
    session->wineVulkanModule = LoadLibraryA("winevulkan.dll");
    if (!session->wineVulkanModule) return false;
    session->gpuBridgeCall = reinterpret_cast<ApcvrGpuBridgeCall>(
        GetProcAddress(session->wineVulkanModule, "apcvrGpuBrokerCall"));
    session->vkGetInstanceProcAddr = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
        GetProcAddress(session->wineVulkanModule, "vkGetInstanceProcAddr"));
    session->vkGetDeviceProcAddr = reinterpret_cast<PFN_vkGetDeviceProcAddr>(
        GetProcAddress(session->wineVulkanModule, "vkGetDeviceProcAddr"));
    return session->gpuBridgeCall && session->vkGetInstanceProcAddr &&
           session->vkGetDeviceProcAddr;
}

int call_gpu_bridge(XrSession session, ApcvrGpuBridgeRequest& request)
{
    if (!load_gpu_bridge(session)) return -ENOSYS;
    request.size = sizeof(request);
    request.version = APCVR_GPU_BRIDGE_VERSION;
    const LONG status = session->gpuBridgeCall(&request);
    return status < 0 ? -EIO : request.result;
}

template<typename T>
T get_device_proc(XrSession session, const char* name)
{
    if (!session->vkGetDeviceProcAddr || !session->vkDevice) return nullptr;
    return reinterpret_cast<T>(session->vkGetDeviceProcAddr(session->vkDevice, name));
}

template<typename T>
T get_instance_proc(XrSession session, const char* name)
{
    if (!session->vkGetInstanceProcAddr || !session->vkInstance) return nullptr;
    return reinterpret_cast<T>(session->vkGetInstanceProcAddr(session->vkInstance, name));
}

bool ensure_gpu_slot(XrSession session, GpuFrameSlot& slot,
                     uint32_t eyeWidth, uint32_t eyeHeight)
{
    if (!slot.bufferId)
    {
        ApcvrGpuBridgeRequest request{};
        request.operation = APCVR_GPU_BRIDGE_ALLOCATE_RGBA8;
        request.physical_device = opaque_vulkan_handle(session->vkPhysicalDevice);
        request.device = opaque_vulkan_handle(session->vkDevice);
        request.width = eyeWidth;
        request.height = eyeHeight;
        const int result = call_gpu_bridge(session, request);
        if (result != 0 || !request.buffer_id || !request.output_image) return false;
        slot.bufferId = request.buffer_id;
        slot.outputImage = vulkan_handle_from_opaque<VkImage>(request.output_image);
    }
    if (!slot.commandPool)
    {
        auto createPool = get_device_proc<PFN_vkCreateCommandPool>(
            session, "vkCreateCommandPool");
        if (!createPool) return false;
        VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        poolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT |
                         VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        poolInfo.queueFamilyIndex = session->vkQueueFamily;
        if (createPool(session->vkDevice, &poolInfo, nullptr,
                       &slot.commandPool) != VK_SUCCESS)
            return false;
    }
    if (!slot.commandBuffer)
    {
        auto allocateBuffers = get_device_proc<PFN_vkAllocateCommandBuffers>(
            session, "vkAllocateCommandBuffers");
        if (!allocateBuffers) return false;
        VkCommandBufferAllocateInfo allocation{
            VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocation.commandPool = slot.commandPool;
        allocation.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocation.commandBufferCount = 1;
        if (allocateBuffers(session->vkDevice, &allocation,
                            &slot.commandBuffer) != VK_SUCCESS)
            return false;
    }
    return true;
}

bool create_exportable_producer_semaphore(XrSession session, GpuFrameSlot& slot)
{
    if (slot.producerSemaphore) return true;
    auto createSemaphore = get_device_proc<PFN_vkCreateSemaphore>(session, "vkCreateSemaphore");
    if (!createSemaphore) return false;
    VkExportSemaphoreCreateInfo exportInfo{VK_STRUCTURE_TYPE_EXPORT_SEMAPHORE_CREATE_INFO};
    exportInfo.handleTypes = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_SYNC_FD_BIT;
    VkSemaphoreCreateInfo info{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    info.pNext = &exportInfo;
    return createSemaphore(session->vkDevice, &info, nullptr, &slot.producerSemaphore) == VK_SUCCESS;
}

#include "gpu_frame_producer.inc"

bool copy_eye_d3d12(
    XrSwapchain swapchain, uint32_t arrayIndex, const XrRect2Di& rect,
    uint8_t* destination, uint32_t destinationWidth,
    uint32_t destinationHeight, uint32_t xOffset)
{
    if (!swapchain || !swapchain->session ||
        swapchain->session->graphicsApi != GraphicsApi::D3D12 ||
        arrayIndex >= swapchain->arraySize ||
        swapchain->lastReleasedImage >= swapchain->images12.size() ||
        !destination || rect.offset.x < 0 || rect.offset.y < 0 ||
        rect.extent.width <= 0 || rect.extent.height <= 0)
        return false;

    const uint32_t width = static_cast<uint32_t>(rect.extent.width);
    const uint32_t height = static_cast<uint32_t>(rect.extent.height);
    if (destinationHeight != height || xOffset + width > destinationWidth)
        return false;

    ID3D12Resource* source = swapchain->images12[swapchain->lastReleasedImage];
    const D3D12_RESOURCE_DESC sourceDesc = source->GetDesc();
    if (sourceDesc.Dimension != D3D12_RESOURCE_DIMENSION_TEXTURE2D ||
        sourceDesc.Format != DXGI_FORMAT_R8G8B8A8_UNORM ||
        sourceDesc.SampleDesc.Count != 1 ||
        static_cast<uint64_t>(rect.offset.x) + width > sourceDesc.Width ||
        static_cast<uint64_t>(rect.offset.y) + height > sourceDesc.Height)
        return false;

    const UINT subresource = D3D12CalcSubresource(
        0, arrayIndex, 0, sourceDesc.MipLevels, sourceDesc.DepthOrArraySize);
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    UINT rows = 0;
    UINT64 rowBytes = 0;
    UINT64 totalBytes = 0;
    swapchain->session->device12->GetCopyableFootprints(
        &sourceDesc, subresource, 1, 0, &footprint, &rows, &rowBytes, &totalBytes);
    if (!totalBytes || rows < sourceDesc.Height ||
        footprint.Footprint.RowPitch < sourceDesc.Width * 4 ||
        rowBytes < sourceDesc.Width * 4)
        return false;

    D3D12_HEAP_PROPERTIES readbackHeap{};
    readbackHeap.Type = D3D12_HEAP_TYPE_READBACK;
    readbackHeap.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
    readbackHeap.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
    readbackHeap.CreationNodeMask = 1;
    readbackHeap.VisibleNodeMask = 1;
    D3D12_RESOURCE_DESC readbackDesc{};
    readbackDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    readbackDesc.Width = totalBytes;
    readbackDesc.Height = 1;
    readbackDesc.DepthOrArraySize = 1;
    readbackDesc.MipLevels = 1;
    readbackDesc.SampleDesc.Count = 1;
    readbackDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

    ID3D12Resource* readback = nullptr;
    ID3D12CommandAllocator* allocator = nullptr;
    ID3D12GraphicsCommandList* commands = nullptr;
    ID3D12Fence* fence = nullptr;
    HANDLE completionEvent = nullptr;
    bool success = false;

    if (FAILED(swapchain->session->device12->CreateCommittedResource(
            &readbackHeap, D3D12_HEAP_FLAG_NONE, &readbackDesc,
            D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
            IID_PPV_ARGS(&readback))))
        goto cleanup;
    if (FAILED(swapchain->session->device12->CreateCommandAllocator(
            D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocator))))
        goto cleanup;
    if (FAILED(swapchain->session->device12->CreateCommandList(
            0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator, nullptr,
            IID_PPV_ARGS(&commands))))
        goto cleanup;

    {
        D3D12_RESOURCE_BARRIER toCopy{};
        toCopy.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        toCopy.Transition.pResource = source;
        toCopy.Transition.Subresource = subresource;
        toCopy.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        toCopy.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        commands->ResourceBarrier(1, &toCopy);

        D3D12_TEXTURE_COPY_LOCATION sourceLocation{};
        sourceLocation.pResource = source;
        sourceLocation.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        sourceLocation.SubresourceIndex = subresource;
        D3D12_TEXTURE_COPY_LOCATION destinationLocation{};
        destinationLocation.pResource = readback;
        destinationLocation.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        destinationLocation.PlacedFootprint = footprint;
        commands->CopyTextureRegion(
            &destinationLocation, 0, 0, 0, &sourceLocation, nullptr);

        D3D12_RESOURCE_BARRIER toRender{};
        toRender.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        toRender.Transition.pResource = source;
        toRender.Transition.Subresource = subresource;
        toRender.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_SOURCE;
        toRender.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        commands->ResourceBarrier(1, &toRender);
    }

    if (FAILED(commands->Close())) goto cleanup;
    if (FAILED(swapchain->session->device12->CreateFence(
            0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence))))
        goto cleanup;
    completionEvent = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    if (!completionEvent) goto cleanup;

    {
        ID3D12CommandList* submitted[] = {commands};
        swapchain->session->queue12->ExecuteCommandLists(1, submitted);
        if (FAILED(swapchain->session->queue12->Signal(fence, 1)) ||
            FAILED(fence->SetEventOnCompletion(1, completionEvent)))
            goto cleanup;
        if (WaitForSingleObject(completionEvent, INFINITE) != WAIT_OBJECT_0)
            goto cleanup;
    }

    {
        D3D12_RANGE readRange{0, static_cast<SIZE_T>(totalBytes)};
        void* mapped = nullptr;
        if (SUCCEEDED(readback->Map(0, &readRange, &mapped)) && mapped)
        {
            const auto* bytes = static_cast<const uint8_t*>(mapped);
            const size_t rowPitch = footprint.Footprint.RowPitch;
            for (uint32_t y = 0; y < height; ++y)
            {
                const uint8_t* sourceRow = bytes + footprint.Offset +
                    (static_cast<size_t>(rect.offset.y) + y) * rowPitch +
                    static_cast<size_t>(rect.offset.x) * 4;
                uint8_t* destinationRow = destination +
                    static_cast<size_t>(y) * destinationWidth * 4 +
                    static_cast<size_t>(xOffset) * 4;
                std::memcpy(destinationRow, sourceRow,
                            static_cast<size_t>(width) * 4);
            }
            D3D12_RANGE writtenRange{0, 0};
            readback->Unmap(0, &writtenRange);
            success = true;
        }
    }

cleanup:
    if (completionEvent) CloseHandle(completionEvent);
    if (fence) fence->Release();
    if (commands) commands->Release();
    if (allocator) allocator->Release();
    if (readback) readback->Release();
    return success;
}

bool copy_eye_vulkan(
    XrSwapchain swapchain, uint32_t arrayIndex, const XrRect2Di& rect,
    uint8_t* destination, uint32_t destinationWidth,
    uint32_t destinationHeight, uint32_t xOffset)
{
    if (!swapchain || !swapchain->session ||
        swapchain->session->graphicsApi != GraphicsApi::Vulkan ||
        arrayIndex >= swapchain->arraySize ||
        swapchain->lastReleasedImage >= swapchain->vkImages.size() ||
        !destination || rect.offset.x < 0 || rect.offset.y < 0 ||
        rect.extent.width <= 0 || rect.extent.height <= 0)
        return false;
    const uint32_t width = static_cast<uint32_t>(rect.extent.width);
    const uint32_t height = static_cast<uint32_t>(rect.extent.height);
    if (destinationHeight != height || xOffset + width > destinationWidth ||
        static_cast<uint64_t>(rect.offset.x) + width > swapchain->width ||
        static_cast<uint64_t>(rect.offset.y) + height > swapchain->height)
        return false;

    XrSession session = swapchain->session;
    VkImage source = swapchain->vkImages[swapchain->lastReleasedImage];
    const VkDeviceSize bufferBytes =
        static_cast<VkDeviceSize>(width) * height * 4;
    auto createBuffer = get_device_proc<PFN_vkCreateBuffer>(session, "vkCreateBuffer");
    auto destroyBuffer = get_device_proc<PFN_vkDestroyBuffer>(session, "vkDestroyBuffer");
    auto getBufferRequirements = get_device_proc<PFN_vkGetBufferMemoryRequirements>(
        session, "vkGetBufferMemoryRequirements");
    auto allocateMemory = get_device_proc<PFN_vkAllocateMemory>(session, "vkAllocateMemory");
    auto freeMemory = get_device_proc<PFN_vkFreeMemory>(session, "vkFreeMemory");
    auto bindBuffer = get_device_proc<PFN_vkBindBufferMemory>(session, "vkBindBufferMemory");
    auto mapMemory = get_device_proc<PFN_vkMapMemory>(session, "vkMapMemory");
    auto unmapMemory = get_device_proc<PFN_vkUnmapMemory>(session, "vkUnmapMemory");
    auto createPool = get_device_proc<PFN_vkCreateCommandPool>(session, "vkCreateCommandPool");
    auto destroyPool = get_device_proc<PFN_vkDestroyCommandPool>(session, "vkDestroyCommandPool");
    auto allocateCommands = get_device_proc<PFN_vkAllocateCommandBuffers>(
        session, "vkAllocateCommandBuffers");
    auto begin = get_device_proc<PFN_vkBeginCommandBuffer>(session, "vkBeginCommandBuffer");
    auto end = get_device_proc<PFN_vkEndCommandBuffer>(session, "vkEndCommandBuffer");
    auto barrier = get_device_proc<PFN_vkCmdPipelineBarrier>(
        session, "vkCmdPipelineBarrier");
    auto copy = get_device_proc<PFN_vkCmdCopyImageToBuffer>(
        session, "vkCmdCopyImageToBuffer");
    auto submit = get_device_proc<PFN_vkQueueSubmit>(session, "vkQueueSubmit");
    auto waitIdle = get_device_proc<PFN_vkQueueWaitIdle>(session, "vkQueueWaitIdle");
    auto getMemoryProperties =
        get_instance_proc<PFN_vkGetPhysicalDeviceMemoryProperties>(
            session, "vkGetPhysicalDeviceMemoryProperties");
    if (!createBuffer || !destroyBuffer || !getBufferRequirements ||
        !allocateMemory || !freeMemory || !bindBuffer || !mapMemory ||
        !unmapMemory || !createPool || !destroyPool || !allocateCommands ||
        !begin || !end || !barrier || !copy || !submit || !waitIdle ||
        !getMemoryProperties)
        return false;

    VkBufferCreateInfo bufferInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bufferInfo.size = bufferBytes;
    bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    bufferInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    VkBuffer buffer = VK_NULL_HANDLE;
    if (createBuffer(session->vkDevice, &bufferInfo, nullptr, &buffer) != VK_SUCCESS)
        return false;

    VkMemoryRequirements requirements{};
    getBufferRequirements(session->vkDevice, buffer, &requirements);
    VkPhysicalDeviceMemoryProperties properties{};
    getMemoryProperties(session->vkPhysicalDevice, &properties);
    uint32_t memoryType = UINT32_MAX;
    for (uint32_t i = 0; i < properties.memoryTypeCount; ++i)
    {
        const VkMemoryPropertyFlags flags = properties.memoryTypes[i].propertyFlags;
        if ((requirements.memoryTypeBits & (1u << i)) &&
            (flags & (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                      VK_MEMORY_PROPERTY_HOST_COHERENT_BIT)) ==
                (VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                 VK_MEMORY_PROPERTY_HOST_COHERENT_BIT))
        {
            memoryType = i;
            break;
        }
    }
    if (memoryType == UINT32_MAX)
    {
        destroyBuffer(session->vkDevice, buffer, nullptr);
        return false;
    }

    VkMemoryAllocateInfo memoryInfo{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    memoryInfo.allocationSize = requirements.size;
    memoryInfo.memoryTypeIndex = memoryType;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    if (allocateMemory(session->vkDevice, &memoryInfo, nullptr, &memory) != VK_SUCCESS)
    {
        destroyBuffer(session->vkDevice, buffer, nullptr);
        return false;
    }
    if (bindBuffer(session->vkDevice, buffer, memory, 0) != VK_SUCCESS)
    {
        destroyBuffer(session->vkDevice, buffer, nullptr);
        freeMemory(session->vkDevice, memory, nullptr);
        return false;
    }

    VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    poolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    poolInfo.queueFamilyIndex = session->vkQueueFamily;
    VkCommandPool pool = VK_NULL_HANDLE;
    if (createPool(session->vkDevice, &poolInfo, nullptr, &pool) != VK_SUCCESS)
    {
        destroyBuffer(session->vkDevice, buffer, nullptr);
        freeMemory(session->vkDevice, memory, nullptr);
        return false;
    }

    VkCommandBufferAllocateInfo commandAllocation{
        VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    commandAllocation.commandPool = pool;
    commandAllocation.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    commandAllocation.commandBufferCount = 1;
    VkCommandBuffer command = VK_NULL_HANDLE;
    bool success = false;
    if (allocateCommands(session->vkDevice, &commandAllocation, &command) == VK_SUCCESS)
    {
        VkCommandBufferBeginInfo beginInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (begin(command, &beginInfo) == VK_SUCCESS)
        {
            VkImageMemoryBarrier toCopy{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            toCopy.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            toCopy.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            toCopy.oldLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            toCopy.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            toCopy.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            toCopy.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            toCopy.image = source;
            toCopy.subresourceRange = {
                VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, arrayIndex, 1};
            barrier(command, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                    VK_PIPELINE_STAGE_TRANSFER_BIT, 0,
                    0, nullptr, 0, nullptr, 1, &toCopy);

            VkBufferImageCopy region{};
            region.imageSubresource = {
                VK_IMAGE_ASPECT_COLOR_BIT, 0, arrayIndex, 1};
            region.imageOffset = {rect.offset.x, rect.offset.y, 0};
            region.imageExtent = {width, height, 1};
            copy(command, source, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                 buffer, 1, &region);

            VkImageMemoryBarrier restore{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            restore.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            restore.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                                    VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            restore.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            restore.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            restore.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            restore.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            restore.image = source;
            restore.subresourceRange = toCopy.subresourceRange;
            barrier(command, VK_PIPELINE_STAGE_TRANSFER_BIT,
                    VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
                    0, nullptr, 0, nullptr, 1, &restore);

            if (end(command) == VK_SUCCESS)
            {
                VkSubmitInfo submitInfo{VK_STRUCTURE_TYPE_SUBMIT_INFO};
                submitInfo.commandBufferCount = 1;
                submitInfo.pCommandBuffers = &command;
                if (submit(session->vkQueue, 1, &submitInfo, VK_NULL_HANDLE) == VK_SUCCESS &&
                    waitIdle(session->vkQueue) == VK_SUCCESS)
                {
                    void* mapped = nullptr;
                    if (mapMemory(session->vkDevice, memory, 0, bufferBytes,
                                  0, &mapped) == VK_SUCCESS && mapped)
                    {
                        const auto* sourceBytes = static_cast<const uint8_t*>(mapped);
                        for (uint32_t y = 0; y < height; ++y)
                        {
                            const uint8_t* sourceRow =
                                sourceBytes + static_cast<size_t>(y) * width * 4;
                            uint8_t* destinationRow = destination +
                                static_cast<size_t>(y) * destinationWidth * 4 +
                                static_cast<size_t>(xOffset) * 4;
                            std::memcpy(destinationRow, sourceRow,
                                        static_cast<size_t>(width) * 4);
                        }
                        unmapMemory(session->vkDevice, memory);
                        success = true;
                    }
                }
            }
        }
    }
    destroyPool(session->vkDevice, pool, nullptr);
    destroyBuffer(session->vkDevice, buffer, nullptr);
    freeMemory(session->vkDevice, memory, nullptr);
    return success;
}

bool publish_projection(XrSession session, const XrCompositionLayerProjection* projection)
{
    if (!session || !projection || projection->viewCount < 2 || !projection->views ||
        !map_frame_output()) return false;

    const auto& left = projection->views[0];
    const auto& right = projection->views[1];
    if (!left.subImage.swapchain || !right.subImage.swapchain ||
        left.subImage.swapchain->session != session ||
        right.subImage.swapchain->session != session)
        return false;
    const uint32_t eyeWidth = static_cast<uint32_t>(left.subImage.imageRect.extent.width);
    const uint32_t eyeHeight = static_cast<uint32_t>(left.subImage.imageRect.extent.height);
    if (!eyeWidth || !eyeHeight ||
        eyeWidth != static_cast<uint32_t>(right.subImage.imageRect.extent.width) ||
        eyeHeight != static_cast<uint32_t>(right.subImage.imageRect.extent.height))
        return false;

    const uint32_t width = eyeWidth * 2;
    const uint32_t height = eyeHeight;
    const uint64_t bytes64 = static_cast<uint64_t>(width) * height * 4;
    if (bytes64 > kMaxFrameBytes) return false;
    const uint32_t bytes = static_cast<uint32_t>(bytes64);

    auto* header = reinterpret_cast<SharedFrameHeader*>(g_frameMemory);
    uint8_t* pixels = g_frameMemory + sizeof(SharedFrameHeader);
    InterlockedIncrement(&header->sequence); /* odd: write in progress */
    std::memset(pixels, 0, bytes);
    const auto copyEye = session->graphicsApi == GraphicsApi::D3D12
        ? copy_eye_d3d12
        : session->graphicsApi == GraphicsApi::Vulkan
            ? copy_eye_vulkan : copy_eye;
    if (!copyEye(left.subImage.swapchain, left.subImage.imageArrayIndex,
                 left.subImage.imageRect, pixels, width, height, 0) ||
        !copyEye(right.subImage.swapchain, right.subImage.imageArrayIndex,
                 right.subImage.imageRect, pixels, width, height, eyeWidth))
    {
        InterlockedIncrement(&header->sequence);
        return false;
    }
    header->magic = kFrameMagic;
    header->width = width;
    header->height = height;
    header->byteCount = bytes;
    header->frameId = ++g_frameId;
    MemoryBarrier();
    InterlockedIncrement(&header->sequence); /* even: frame published */
    return true;
}

template<typename T>
XrResult enumerate_values(uint32_t capacity, uint32_t* count,
                          T* output, const std::vector<T>& values)
{
    if (!count) return XR_ERROR_VALIDATION_FAILURE;
    *count = static_cast<uint32_t>(values.size());
    if (!capacity) return XR_SUCCESS;
    if (capacity < values.size()) return XR_ERROR_SIZE_INSUFFICIENT;
    if (!output) return XR_ERROR_VALIDATION_FAILURE;
    std::copy(values.begin(), values.end(), output);
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrEnumerateInstanceExtensionProperties(
    const char* layerName, uint32_t capacity, uint32_t* count,
    XrExtensionProperties* properties)
{
    if (layerName && layerName[0] != '\0')
        return XR_ERROR_API_LAYER_NOT_PRESENT;
    const std::vector<std::pair<const char*, uint32_t>> extensions = {
        {XR_KHR_D3D11_ENABLE_EXTENSION_NAME, XR_KHR_D3D11_enable_SPEC_VERSION},
        {XR_KHR_D3D12_ENABLE_EXTENSION_NAME, XR_KHR_D3D12_enable_SPEC_VERSION},
        {XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME, XR_KHR_vulkan_enable2_SPEC_VERSION}
    };
    if (!count) return XR_ERROR_VALIDATION_FAILURE;
    *count = static_cast<uint32_t>(extensions.size());
    if (!capacity) return XR_SUCCESS;
    if (capacity < extensions.size()) return XR_ERROR_SIZE_INSUFFICIENT;
    if (!properties) return XR_ERROR_VALIDATION_FAILURE;
    for (size_t i = 0; i < extensions.size(); ++i)
    {
        if (properties[i].type != XR_TYPE_EXTENSION_PROPERTIES)
            return XR_ERROR_VALIDATION_FAILURE;
        std::strncpy(properties[i].extensionName, extensions[i].first,
                     XR_MAX_EXTENSION_NAME_SIZE - 1);
        properties[i].extensionVersion = extensions[i].second;
    }
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrCreateInstance(const XrInstanceCreateInfo* info, XrInstance* output)
{
    if (!info || !output || info->type != XR_TYPE_INSTANCE_CREATE_INFO ||
        (info->enabledExtensionCount && !info->enabledExtensionNames))
        return XR_ERROR_VALIDATION_FAILURE;
    if (XR_VERSION_MAJOR(info->applicationInfo.apiVersion) != 1)
        return XR_ERROR_API_VERSION_UNSUPPORTED;

    auto instance = std::make_unique<XrInstance_T>();
    for (uint32_t i = 0; i < info->enabledExtensionCount; ++i)
    {
        const char* name = info->enabledExtensionNames[i];
        if (!name) return XR_ERROR_VALIDATION_FAILURE;
        if (!std::strcmp(name, XR_KHR_D3D11_ENABLE_EXTENSION_NAME))
            instance->d3d11Enabled = true;
        else if (!std::strcmp(name, XR_KHR_D3D12_ENABLE_EXTENSION_NAME))
            instance->d3d12Enabled = true;
        else if (!std::strcmp(name, XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME))
            instance->vulkanEnabled = true;
        else
            return XR_ERROR_EXTENSION_NOT_PRESENT;
    }
    *output = instance.release();
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrDestroyInstance(XrInstance instance)
{
    if (!instance) return XR_ERROR_HANDLE_INVALID;
    if (!instance->sessions.empty()) return XR_ERROR_CALL_ORDER_INVALID;
    auto sets = g_instanceActionSets.find(instance);
    if (sets != g_instanceActionSets.end())
    {
        for (auto* set : sets->second)
        {
            for (auto* action : set->actions) delete action;
            delete set;
        }
        g_instanceActionSets.erase(sets);
    }
    delete instance;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrGetInstanceProperties(XrInstance instance, XrInstanceProperties* properties)
{
    if (!instance || !properties || properties->type != XR_TYPE_INSTANCE_PROPERTIES)
        return XR_ERROR_VALIDATION_FAILURE;
    properties->runtimeVersion = XR_MAKE_VERSION(1, 0, 0);
    std::strncpy(properties->runtimeName, "APCVR Phone OpenXR Runtime",
                 XR_MAX_RUNTIME_NAME_SIZE - 1);
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrGetSystem(XrInstance instance, const XrSystemGetInfo* info,
                                XrSystemId* systemId)
{
    if (!instance || !info || !systemId ||
        info->formFactor != XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY)
        return XR_ERROR_FORM_FACTOR_UNSUPPORTED;
    *systemId = kSystemId;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrGetSystemProperties(XrInstance instance, XrSystemId systemId,
                                          XrSystemProperties* properties)
{
    if (!instance || systemId != kSystemId || !properties ||
        properties->type != XR_TYPE_SYSTEM_PROPERTIES)
        return XR_ERROR_VALIDATION_FAILURE;
    properties->systemId = kSystemId;
    properties->vendorId = 0;
    std::strncpy(properties->systemName, "APCVR Remote Quest Headset",
                 XR_MAX_SYSTEM_NAME_SIZE - 1);
    properties->graphicsProperties.maxSwapchainImageWidth = kMaxEyeDimension;
    properties->graphicsProperties.maxSwapchainImageHeight = kMaxEyeDimension;
    properties->graphicsProperties.maxLayerCount = 16;
    properties->trackingProperties.orientationTracking = XR_TRUE;
    properties->trackingProperties.positionTracking = XR_TRUE;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrEnumerateViewConfigurations(
    XrInstance instance, XrSystemId systemId, uint32_t capacity,
    uint32_t* count, XrViewConfigurationType* types)
{
    if (!instance || systemId != kSystemId) return XR_ERROR_SYSTEM_INVALID;
    return enumerate_values(capacity, count, types,
        std::vector<XrViewConfigurationType>{XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO});
}

XrResult XRAPI_CALL xrGetViewConfigurationProperties(
    XrInstance instance, XrSystemId systemId, XrViewConfigurationType type,
    XrViewConfigurationProperties* properties)
{
    if (!instance || systemId != kSystemId ||
        type != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO)
        return XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED;
    if (!properties || properties->type != XR_TYPE_VIEW_CONFIGURATION_PROPERTIES)
        return XR_ERROR_VALIDATION_FAILURE;
    properties->viewConfigurationType = type;
    properties-> fovMutable = XR_FALSE;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrEnumerateViewConfigurationViews(
    XrInstance instance, XrSystemId systemId, XrViewConfigurationType type,
    uint32_t capacity, uint32_t* count, XrViewConfigurationView* views)
{
    if (!instance || systemId != kSystemId ||
        type != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO)
        return XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED;
    if (!count) return XR_ERROR_VALIDATION_FAILURE;
    *count = 2;
    if (!capacity) return XR_SUCCESS;
    if (capacity < 2) return XR_ERROR_SIZE_INSUFFICIENT;
    if (!views) return XR_ERROR_VALIDATION_FAILURE;
    for (uint32_t i = 0; i < 2; ++i)
    {
        if (views[i].type != XR_TYPE_VIEW_CONFIGURATION_VIEW)
            return XR_ERROR_VALIDATION_FAILURE;
        views[i].recommendedImageRectWidth = 1832;
        views[i].maxImageRectWidth = kMaxEyeDimension;
        views[i].recommendedImageRectHeight = 1920;
        views[i].maxImageRectHeight = kMaxEyeDimension;
        views[i].recommendedSwapchainSampleCount = 1;
        views[i].maxSwapchainSampleCount = 1;
    }
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrEnumerateEnvironmentBlendModes(
    XrInstance instance, XrSystemId systemId, XrViewConfigurationType type,
    uint32_t capacity, uint32_t* count, XrEnvironmentBlendMode* modes)
{
    if (!instance || systemId != kSystemId ||
        type != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO)
        return XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED;
    return enumerate_values(capacity, count, modes,
        std::vector<XrEnvironmentBlendMode>{XR_ENVIRONMENT_BLEND_MODE_OPAQUE});
}

bool get_primary_adapter_luid(LUID& output)
{
    IDXGIFactory1* factory = nullptr;
    if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1),
                                  reinterpret_cast<void**>(&factory))))
        return false;
    IDXGIAdapter1* adapter = nullptr;
    const HRESULT enumResult = factory->EnumAdapters1(0, &adapter);
    factory->Release();
    if (FAILED(enumResult) || !adapter) return false;

    DXGI_ADAPTER_DESC1 desc{};
    const HRESULT descResult = adapter->GetDesc1(&desc);
    adapter->Release();
    if (FAILED(descResult)) return false;
    output = desc.AdapterLuid;
    return true;
}

bool device_uses_adapter_luid(ID3D11Device* device, const LUID& expected)
{
    IDXGIDevice* dxgiDevice = nullptr;
    if (FAILED(device->QueryInterface(__uuidof(IDXGIDevice),
                                      reinterpret_cast<void**>(&dxgiDevice))))
        return false;
    IDXGIAdapter* adapter = nullptr;
    const HRESULT adapterResult = dxgiDevice->GetAdapter(&adapter);
    dxgiDevice->Release();
    if (FAILED(adapterResult) || !adapter) return false;

    IDXGIAdapter1* adapter1 = nullptr;
    const HRESULT queryResult = adapter->QueryInterface(
        __uuidof(IDXGIAdapter1), reinterpret_cast<void**>(&adapter1));
    adapter->Release();
    if (FAILED(queryResult) || !adapter1) return false;

    DXGI_ADAPTER_DESC1 desc{};
    const HRESULT descResult = adapter1->GetDesc1(&desc);
    adapter1->Release();
    return SUCCEEDED(descResult) &&
           desc.AdapterLuid.LowPart == expected.LowPart &&
           desc.AdapterLuid.HighPart == expected.HighPart;
}

XrResult XRAPI_CALL xrGetD3D11GraphicsRequirementsKHR(
    XrInstance instance, XrSystemId systemId,
    XrGraphicsRequirementsD3D11KHR* requirements)
{
    if (!instance || !instance->d3d11Enabled) return XR_ERROR_EXTENSION_NOT_PRESENT;
    if (systemId != kSystemId || !requirements ||
        requirements->type != XR_TYPE_GRAPHICS_REQUIREMENTS_D3D11_KHR)
        return XR_ERROR_VALIDATION_FAILURE;
    requirements->minFeatureLevel = D3D_FEATURE_LEVEL_11_0;
    if (!get_primary_adapter_luid(requirements->adapterLuid))
        return XR_ERROR_RUNTIME_FAILURE;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrGetD3D12GraphicsRequirementsKHR(
    XrInstance instance, XrSystemId systemId,
    XrGraphicsRequirementsD3D12KHR* requirements)
{
    if (!instance || !instance->d3d12Enabled) return XR_ERROR_EXTENSION_NOT_PRESENT;
    if (systemId != kSystemId || !requirements ||
        requirements->type != XR_TYPE_GRAPHICS_REQUIREMENTS_D3D12_KHR)
        return XR_ERROR_VALIDATION_FAILURE;
    requirements->minFeatureLevel = D3D_FEATURE_LEVEL_11_0;
    if (!get_primary_adapter_luid(requirements->adapterLuid))
        return XR_ERROR_RUNTIME_FAILURE;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrCreateVulkanInstanceKHR(
    XrInstance instance, const XrVulkanInstanceCreateInfoKHR* createInfo,
    VkInstance* vulkanInstance, VkResult* vulkanResult)
{
    if (!instance || !instance->vulkanEnabled)
        return XR_ERROR_EXTENSION_NOT_PRESENT;
    if (!createInfo || createInfo->type != XR_TYPE_VULKAN_INSTANCE_CREATE_INFO_KHR ||
        createInfo->systemId != kSystemId || !createInfo->pfnGetInstanceProcAddr ||
        !createInfo->vulkanCreateInfo || !vulkanInstance || !vulkanResult ||
        createInfo->createFlags != 0)
        return XR_ERROR_VALIDATION_FAILURE;
    if (createInfo->next) return XR_ERROR_FEATURE_UNSUPPORTED;
    *vulkanInstance = VK_NULL_HANDLE;
    *vulkanResult = VK_ERROR_INITIALIZATION_FAILED;
    const uint32_t requestedApi = createInfo->vulkanCreateInfo->pApplicationInfo
        ? createInfo->vulkanCreateInfo->pApplicationInfo->apiVersion
        : VK_API_VERSION_1_0;
    if (requestedApi < VK_API_VERSION_1_1)
        return XR_ERROR_VALIDATION_FAILURE;
    auto create = reinterpret_cast<PFN_vkCreateInstance>(
        createInfo->pfnGetInstanceProcAddr(VK_NULL_HANDLE, "vkCreateInstance"));
    if (!create) return XR_ERROR_INITIALIZATION_FAILED;
    *vulkanResult = create(createInfo->vulkanCreateInfo,
                           createInfo->vulkanAllocator, vulkanInstance);
    if (*vulkanResult == VK_SUCCESS && *vulkanInstance)
        instance->vulkanInstances.push_back(*vulkanInstance);
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrCreateVulkanDeviceKHR(
    XrInstance instance, const XrVulkanDeviceCreateInfoKHR* createInfo,
    VkDevice* vulkanDevice, VkResult* vulkanResult)
{
    if (!instance || !instance->vulkanEnabled)
        return XR_ERROR_EXTENSION_NOT_PRESENT;
    if (!createInfo || createInfo->type != XR_TYPE_VULKAN_DEVICE_CREATE_INFO_KHR ||
        createInfo->systemId != kSystemId || !createInfo->pfnGetInstanceProcAddr ||
        !createInfo->vulkanPhysicalDevice || !createInfo->vulkanCreateInfo ||
        !vulkanDevice || !vulkanResult || createInfo->createFlags != 0 ||
        (createInfo->vulkanCreateInfo->enabledExtensionCount &&
         !createInfo->vulkanCreateInfo->ppEnabledExtensionNames))
        return XR_ERROR_VALIDATION_FAILURE;
    if (createInfo->next) return XR_ERROR_FEATURE_UNSUPPORTED;
    *vulkanDevice = VK_NULL_HANDLE;
    *vulkanResult = VK_ERROR_INITIALIZATION_FAILED;

    VkInstance matchingInstance = VK_NULL_HANDLE;
    for (VkInstance candidate : instance->vulkanInstances)
    {
        auto enumerate = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(
            createInfo->pfnGetInstanceProcAddr(candidate, "vkEnumeratePhysicalDevices"));
        if (!enumerate) continue;
        uint32_t count = 0;
        if (enumerate(candidate, &count, nullptr) != VK_SUCCESS || !count) continue;
        std::vector<VkPhysicalDevice> devices(count);
        if (enumerate(candidate, &count, devices.data()) != VK_SUCCESS) continue;
        auto getProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(
            createInfo->pfnGetInstanceProcAddr(candidate, "vkGetPhysicalDeviceProperties"));
        if (!getProperties) continue;
        VkPhysicalDevice selected = VK_NULL_HANDLE;
        for (VkPhysicalDevice device : devices)
        {
            VkPhysicalDeviceProperties properties{};
            getProperties(device, &properties);
            if (properties.apiVersion >= VK_API_VERSION_1_1 &&
                properties.deviceType != VK_PHYSICAL_DEVICE_TYPE_CPU)
            {
                selected = device;
                break;
            }
        }
        if (selected && selected == createInfo->vulkanPhysicalDevice)
        {
            matchingInstance = candidate;
            break;
        }
    }
    if (!matchingInstance) return XR_ERROR_HANDLE_INVALID;

    auto enumerateExtensions =
        reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(
            createInfo->pfnGetInstanceProcAddr(
                matchingInstance, "vkEnumerateDeviceExtensionProperties"));
    auto create = reinterpret_cast<PFN_vkCreateDevice>(
        createInfo->pfnGetInstanceProcAddr(matchingInstance, "vkCreateDevice"));
    if (!enumerateExtensions || !create)
        return XR_ERROR_INITIALIZATION_FAILED;

    uint32_t extensionCount = 0;
    VkResult queryResult = enumerateExtensions(
        createInfo->vulkanPhysicalDevice, nullptr, &extensionCount, nullptr);
    if (queryResult != VK_SUCCESS) return XR_ERROR_RUNTIME_FAILURE;
    std::vector<VkExtensionProperties> available(extensionCount);
    if (extensionCount &&
        enumerateExtensions(createInfo->vulkanPhysicalDevice, nullptr,
                            &extensionCount, available.data()) != VK_SUCCESS)
        return XR_ERROR_RUNTIME_FAILURE;

    std::vector<const char*> enabled;
    enabled.reserve(createInfo->vulkanCreateInfo->enabledExtensionCount + 8);
    for (uint32_t i = 0; i < createInfo->vulkanCreateInfo->enabledExtensionCount; ++i)
        enabled.push_back(createInfo->vulkanCreateInfo->ppEnabledExtensionNames[i]);

    const char* requiredExtensions[] = {
        VK_ANDROID_EXTERNAL_MEMORY_ANDROID_HARDWARE_BUFFER_EXTENSION_NAME,
        VK_KHR_EXTERNAL_MEMORY_EXTENSION_NAME,
        VK_KHR_DEDICATED_ALLOCATION_EXTENSION_NAME,
        VK_KHR_GET_MEMORY_REQUIREMENTS_2_EXTENSION_NAME,
        VK_KHR_EXTERNAL_SEMAPHORE_EXTENSION_NAME,
        VK_KHR_EXTERNAL_SEMAPHORE_FD_EXTENSION_NAME,
        VK_EXT_QUEUE_FAMILY_FOREIGN_EXTENSION_NAME,
        VK_KHR_SAMPLER_YCBCR_CONVERSION_EXTENSION_NAME
    };
    for (const char* required : requiredExtensions)
    {
        const bool alreadyEnabled = std::find_if(
            enabled.begin(), enabled.end(),
            [required](const char* name) { return name && !std::strcmp(name, required); })
            != enabled.end();
        if (alreadyEnabled) continue;
        const bool supported = std::any_of(
            available.begin(), available.end(),
            [required](const VkExtensionProperties& property) {
                return !std::strcmp(property.extensionName, required);
            });
        if (supported) enabled.push_back(required);
    }

    VkDeviceCreateInfo deviceInfo = *createInfo->vulkanCreateInfo;
    deviceInfo.enabledExtensionCount = static_cast<uint32_t>(enabled.size());
    deviceInfo.ppEnabledExtensionNames = enabled.empty() ? nullptr : enabled.data();
    *vulkanResult = create(createInfo->vulkanPhysicalDevice, &deviceInfo,
                           createInfo->vulkanAllocator, vulkanDevice);
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrGetVulkanGraphicsDevice2KHR(
    XrInstance instance, const XrVulkanGraphicsDeviceGetInfoKHR* getInfo,
    VkPhysicalDevice* physicalDevice)
{
    if (!instance || !instance->vulkanEnabled)
        return XR_ERROR_EXTENSION_NOT_PRESENT;
    if (!getInfo || getInfo->type != XR_TYPE_VULKAN_GRAPHICS_DEVICE_GET_INFO_KHR ||
        getInfo->systemId != kSystemId || !getInfo->vulkanInstance || !physicalDevice)
        return XR_ERROR_VALIDATION_FAILURE;
    if (getInfo->next) return XR_ERROR_FEATURE_UNSUPPORTED;
    *physicalDevice = VK_NULL_HANDLE;

    HMODULE module = LoadLibraryA("winevulkan.dll");
    if (!module) return XR_ERROR_GRAPHICS_DEVICE_INVALID;
    auto getProc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
        GetProcAddress(module, "vkGetInstanceProcAddr"));
    if (!getProc)
    {
        FreeLibrary(module);
        return XR_ERROR_GRAPHICS_DEVICE_INVALID;
    }
    auto enumerate = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(
        getProc(getInfo->vulkanInstance, "vkEnumeratePhysicalDevices"));
    auto getProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(
        getProc(getInfo->vulkanInstance, "vkGetPhysicalDeviceProperties"));
    if (!enumerate || !getProperties)
    {
        FreeLibrary(module);
        return XR_ERROR_GRAPHICS_DEVICE_INVALID;
    }
    uint32_t count = 0;
    VkResult result = enumerate(getInfo->vulkanInstance, &count, nullptr);
    if (result != VK_SUCCESS || !count)
    {
        FreeLibrary(module);
        return XR_ERROR_GRAPHICS_DEVICE_INVALID;
    }
    std::vector<VkPhysicalDevice> devices(count);
    result = enumerate(getInfo->vulkanInstance, &count, devices.data());
    if (result != VK_SUCCESS || !count)
    {
        FreeLibrary(module);
        return XR_ERROR_GRAPHICS_DEVICE_INVALID;
    }
    *physicalDevice = VK_NULL_HANDLE;
    for (VkPhysicalDevice candidate : devices)
    {
        VkPhysicalDeviceProperties properties{};
        getProperties(candidate, &properties);
        if (properties.apiVersion >= VK_API_VERSION_1_1 &&
            properties.deviceType != VK_PHYSICAL_DEVICE_TYPE_CPU)
        {
            *physicalDevice = candidate;
            break;
        }
    }
    FreeLibrary(module);
    if (!*physicalDevice) return XR_ERROR_GRAPHICS_DEVICE_INVALID;
    if (std::find(instance->vulkanInstances.begin(), instance->vulkanInstances.end(),
                  getInfo->vulkanInstance) == instance->vulkanInstances.end())
        instance->vulkanInstances.push_back(getInfo->vulkanInstance);
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrGetVulkanGraphicsRequirements2KHR(
    XrInstance instance, XrSystemId systemId,
    XrGraphicsRequirementsVulkan2KHR* requirements)
{
    if (!instance || !instance->vulkanEnabled)
        return XR_ERROR_EXTENSION_NOT_PRESENT;
    if (systemId != kSystemId || !requirements ||
        requirements->type != XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN_KHR)
        return XR_ERROR_VALIDATION_FAILURE;
    requirements->minApiVersionSupported = XR_MAKE_VERSION(1, 1, 0);
    requirements->maxApiVersionSupported = XR_MAKE_VERSION(1, 1, 0);
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrCreateSession(XrInstance instance,
                                    const XrSessionCreateInfo* info,
                                    XrSession* output)
{
    if (!instance || !info || !output || info->type != XR_TYPE_SESSION_CREATE_INFO ||
        info->systemId != kSystemId) return XR_ERROR_VALIDATION_FAILURE;
    if (!info->next) return XR_ERROR_GRAPHICS_DEVICE_INVALID;
    if (!map_frame_output()) return XR_ERROR_RUNTIME_FAILURE;

    auto session = std::make_unique<XrSession_T>();
    session->instance = instance;
    const auto* bindingHeader = static_cast<const XrBaseInStructure*>(info->next);
    while (bindingHeader &&
           bindingHeader->type != XR_TYPE_GRAPHICS_BINDING_D3D11_KHR &&
           bindingHeader->type != XR_TYPE_GRAPHICS_BINDING_D3D12_KHR &&
           bindingHeader->type != XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR)
        bindingHeader = bindingHeader->next;
    if (!bindingHeader) return XR_ERROR_GRAPHICS_DEVICE_INVALID;
    LUID requiredAdapter{};
    if ((bindingHeader->type == XR_TYPE_GRAPHICS_BINDING_D3D11_KHR ||
         bindingHeader->type == XR_TYPE_GRAPHICS_BINDING_D3D12_KHR) &&
        !get_primary_adapter_luid(requiredAdapter))
        return XR_ERROR_GRAPHICS_DEVICE_INVALID;

    if (bindingHeader->type == XR_TYPE_GRAPHICS_BINDING_D3D11_KHR &&
        instance->d3d11Enabled)
    {
        const auto* binding =
            reinterpret_cast<const XrGraphicsBindingD3D11KHR*>(bindingHeader);
        if (!binding->device ||
            !device_uses_adapter_luid(binding->device, requiredAdapter))
            return XR_ERROR_GRAPHICS_DEVICE_INVALID;
        session->graphicsApi = GraphicsApi::D3D11;
        session->device = binding->device;
        session->device->AddRef();
        session->device->QueryInterface(
            IID_IDXGIVkInteropDevice1,
            reinterpret_cast<void**>(&session->vkInterop));
        if (session->vkInterop)
        {
            session->vkInterop->GetVulkanHandles(
                &session->vkInstance, &session->vkPhysicalDevice, &session->vkDevice);
            session->vkInterop->GetSubmissionQueue1(
                &session->vkQueue, &session->vkQueueIndex, &session->vkQueueFamily);
        }
        session->device->GetImmediateContext(&session->context);
        if (!session->context)
        {
            if (session->vkInterop) session->vkInterop->Release();
            session->device->Release();
            return XR_ERROR_GRAPHICS_DEVICE_INVALID;
        }
    }
    else if (bindingHeader->type == XR_TYPE_GRAPHICS_BINDING_D3D12_KHR &&
             instance->d3d12Enabled)
    {
        const auto* binding =
            reinterpret_cast<const XrGraphicsBindingD3D12KHR*>(bindingHeader);
        if (!binding->device || !binding->queue ||
            binding->queue->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT ||
            binding->device->GetAdapterLuid().LowPart != requiredAdapter.LowPart ||
            binding->device->GetAdapterLuid().HighPart != requiredAdapter.HighPart)
            return XR_ERROR_GRAPHICS_DEVICE_INVALID;
        ID3D12Device* queueDevice = nullptr;
        if (FAILED(binding->queue->GetDevice(
                IID_PPV_ARGS(&queueDevice))) || queueDevice != binding->device)
        {
            if (queueDevice) queueDevice->Release();
            return XR_ERROR_GRAPHICS_DEVICE_INVALID;
        }
        queueDevice->Release();
        session->graphicsApi = GraphicsApi::D3D12;
        session->device12 = binding->device;
        session->queue12 = binding->queue;
        session->device12->AddRef();
        session->queue12->AddRef();
    }
    else if (bindingHeader->type == XR_TYPE_GRAPHICS_BINDING_VULKAN_KHR &&
             instance->vulkanEnabled)
    {
        const auto* binding =
            reinterpret_cast<const XrGraphicsBindingVulkan2KHR*>(bindingHeader);
        if (!binding->instance || !binding->physicalDevice || !binding->device)
            return XR_ERROR_GRAPHICS_DEVICE_INVALID;
        session->graphicsApi = GraphicsApi::Vulkan;
        session->vkInstance = binding->instance;
        session->vkPhysicalDevice = binding->physicalDevice;
        session->vkDevice = binding->device;
        if (!load_gpu_bridge(session.get()))
            return XR_ERROR_GRAPHICS_DEVICE_INVALID;
        auto enumeratePhysicalDevices =
            get_instance_proc<PFN_vkEnumeratePhysicalDevices>(
                session.get(), "vkEnumeratePhysicalDevices");
        auto getPhysicalProperties =
            get_instance_proc<PFN_vkGetPhysicalDeviceProperties>(
                session.get(), "vkGetPhysicalDeviceProperties");
        if (!enumeratePhysicalDevices || !getPhysicalProperties)
            return XR_ERROR_GRAPHICS_DEVICE_INVALID;
        uint32_t physicalCount = 0;
        if (enumeratePhysicalDevices(session->vkInstance, &physicalCount, nullptr) != VK_SUCCESS ||
            !physicalCount)
            return XR_ERROR_GRAPHICS_DEVICE_INVALID;
        std::vector<VkPhysicalDevice> physicalDevices(physicalCount);
        if (enumeratePhysicalDevices(session->vkInstance, &physicalCount,
                                     physicalDevices.data()) != VK_SUCCESS)
            return XR_ERROR_GRAPHICS_DEVICE_INVALID;
        VkPhysicalDevice selectedPhysical = VK_NULL_HANDLE;
        for (VkPhysicalDevice candidate : physicalDevices)
        {
            VkPhysicalDeviceProperties properties{};
            getPhysicalProperties(candidate, &properties);
            if (properties.apiVersion >= VK_API_VERSION_1_1 &&
                properties.deviceType != VK_PHYSICAL_DEVICE_TYPE_CPU)
            {
                selectedPhysical = candidate;
                break;
            }
        }
        if (!selectedPhysical || selectedPhysical != session->vkPhysicalDevice)
            return XR_ERROR_GRAPHICS_DEVICE_INVALID;

        auto getQueueProperties =
            get_instance_proc<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(
                session.get(), "vkGetPhysicalDeviceQueueFamilyProperties");
        auto getQueue = get_device_proc<PFN_vkGetDeviceQueue>(
            session.get(), "vkGetDeviceQueue");
        if (!getQueueProperties || !getQueue)
            return XR_ERROR_GRAPHICS_DEVICE_INVALID;
        uint32_t queueCount = 0;
        getQueueProperties(session->vkPhysicalDevice, &queueCount, nullptr);
        if (!queueCount || binding->queueFamilyIndex >= queueCount)
            return XR_ERROR_GRAPHICS_DEVICE_INVALID;
        std::vector<VkQueueFamilyProperties> queueProperties(queueCount);
        getQueueProperties(session->vkPhysicalDevice, &queueCount,
                           queueProperties.data());
        const auto& family = queueProperties[binding->queueFamilyIndex];
        if (!(family.queueFlags & VK_QUEUE_GRAPHICS_BIT) ||
            binding->queueIndex >= family.queueCount)
            return XR_ERROR_GRAPHICS_DEVICE_INVALID;
        session->vkQueueFamily = binding->queueFamilyIndex;
        session->vkQueueIndex = binding->queueIndex;
        getQueue(session->vkDevice, session->vkQueueFamily,
                 session->vkQueueIndex, &session->vkQueue);
        if (!session->vkQueue) return XR_ERROR_GRAPHICS_DEVICE_INVALID;

        ApcvrGpuBridgeRequest query{};
        query.operation = APCVR_GPU_BRIDGE_QUERY;
        query.device = opaque_vulkan_handle(session->vkDevice);
        session->vulkanGpuInteropAvailable =
            call_gpu_bridge(session.get(), query) == 0 &&
            (query.capabilities & (APCVR_GPU_BRIDGE_CAP_AHARDWAREBUFFER_VULKAN |
                                   APCVR_GPU_BRIDGE_CAP_SYNC_FD |
                                   APCVR_GPU_BRIDGE_CAP_FOREIGN_QUEUE)) ==
                (APCVR_GPU_BRIDGE_CAP_AHARDWAREBUFFER_VULKAN |
                 APCVR_GPU_BRIDGE_CAP_SYNC_FD |
                 APCVR_GPU_BRIDGE_CAP_FOREIGN_QUEUE);
    }
    else
        return XR_ERROR_GRAPHICS_DEVICE_INVALID;

    XrSession handle = session.release();
    instance->sessions.push_back(handle);
    handle->state = XR_SESSION_STATE_READY;
    queue_event(handle, XR_SESSION_STATE_READY);
    *output = handle;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrDestroySession(XrSession session)
{
    if (!session) return XR_ERROR_HANDLE_INVALID;
    if (session->running) return XR_ERROR_SESSION_RUNNING;
    release_gpu_resources(session);
    for (auto* swapchain : session->swapchains) release_swapchain(swapchain);
    for (auto* swapchain : session->swapchains) delete swapchain;
    session->swapchains.clear();
    session->actionSets.clear();
    unload_gpu_bridge(session);
    if (session->context) session->context->Release();
    if (session->device) session->device->Release();
    if (session->queue12) session->queue12->Release();
    if (session->device12) session->device12->Release();
    auto& sessions = session->instance->sessions;
    sessions.erase(std::remove(sessions.begin(), sessions.end(), session), sessions.end());
    {
        std::lock_guard<std::mutex> lock(g_mutex);
        g_events.erase(session);
    }
    delete session;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrBeginSession(XrSession session, const XrSessionBeginInfo* info)
{
    if (!session || !info || info->type != XR_TYPE_SESSION_BEGIN_INFO)
        return XR_ERROR_VALIDATION_FAILURE;
    if (info->primaryViewConfigurationType != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO)
        return XR_ERROR_VIEW_CONFIGURATION_TYPE_UNSUPPORTED;
    if (session->running) return XR_ERROR_SESSION_RUNNING;
    session->running = true;
    session->nextFrameDeadline = std::chrono::steady_clock::now();
    session->state = XR_SESSION_STATE_FOCUSED;
    queue_event(session, XR_SESSION_STATE_SYNCHRONIZED);
    queue_event(session, XR_SESSION_STATE_VISIBLE);
    queue_event(session, XR_SESSION_STATE_FOCUSED);
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrEndSession(XrSession session)
{
    if (!session || !session->running) return XR_ERROR_SESSION_NOT_RUNNING;
    session->running = false;
    session->nextFrameDeadline = {};
    session->state = XR_SESSION_STATE_IDLE;
    queue_event(session, XR_SESSION_STATE_STOPPING);
    queue_event(session, XR_SESSION_STATE_IDLE);
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrRequestExitSession(XrSession session)
{
    if (!session || !session->running) return XR_ERROR_SESSION_NOT_RUNNING;
    session->state = XR_SESSION_STATE_STOPPING;
    queue_event(session, XR_SESSION_STATE_STOPPING);
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrPollEvent(XrInstance instance, XrEventDataBuffer* event)
{
    if (!instance || !event || event->type != XR_TYPE_EVENT_DATA_BUFFER)
        return XR_ERROR_VALIDATION_FAILURE;
    std::lock_guard<std::mutex> lock(g_mutex);
    for (auto* session : instance->sessions)
    {
        auto& queue = g_events[session];
        if (!queue.empty())
        {
            *event = queue.front();
            queue.erase(queue.begin());
            return XR_SUCCESS;
        }
    }
    return XR_EVENT_UNAVAILABLE;
}

XrResult XRAPI_CALL xrWaitFrame(XrSession session, const XrFrameWaitInfo* info,
                                XrFrameState* state)
{
    if (!session || !session->running) return XR_ERROR_SESSION_NOT_RUNNING;
    if (!info || !state || state->type != XR_TYPE_FRAME_STATE)
        return XR_ERROR_VALIDATION_FAILURE;
    if (session->frameWaited) return XR_ERROR_CALL_ORDER_INVALID;

    /* Pace the game loop to the remote headset's 72 Hz refresh target. If
       rendering already missed the deadline, continue immediately and
       re-anchor instead of accumulating additional latency. */
    const auto period = std::chrono::nanoseconds(kFramePeriod);
    auto now = std::chrono::steady_clock::now();
    if (session->nextFrameDeadline.time_since_epoch().count() == 0)
        session->nextFrameDeadline = now;
    session->nextFrameDeadline += period;
    if (session->nextFrameDeadline > now)
        std::this_thread::sleep_until(session->nextFrameDeadline);
    else
        session->nextFrameDeadline = now;

    session->predictedTime = now_ns() + kFramePeriod;
    state->predictedDisplayTime = session->predictedTime;
    state->predictedDisplayPeriod = kFramePeriod;
    state->shouldRender = XR_TRUE;
    session->frameWaited = true;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrBeginFrame(XrSession session, const XrFrameBeginInfo* info)
{
    if (!session || !session->running) return XR_ERROR_SESSION_NOT_RUNNING;
    if (!info || info->type != XR_TYPE_FRAME_BEGIN_INFO || !session->frameWaited ||
        session->frameBegun) return XR_ERROR_CALL_ORDER_INVALID;
    session->frameBegun = true;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrEndFrame(XrSession session, const XrFrameEndInfo* info)
{
    if (!session || !session->running) return XR_ERROR_SESSION_NOT_RUNNING;
    if (!info || info->type != XR_TYPE_FRAME_END_INFO ||
        !session->frameBegun) return XR_ERROR_CALL_ORDER_INVALID;
    if (session->context) session->context->Flush();
    bool projectionSubmitted = false;
    bool framePublished = true;
    if (info->layerCount && info->layers)
    {
        for (uint32_t i = 0; i < info->layerCount; ++i)
        {
            if (info->layers[i] && info->layers[i]->type == XR_TYPE_COMPOSITION_LAYER_PROJECTION)
            {
                projectionSubmitted = true;
                const auto* projection =
                    reinterpret_cast<const XrCompositionLayerProjection*>(info->layers[i]);
                if (session->graphicsApi == GraphicsApi::D3D11)
                    framePublished = publish_projection_gpu(session, projection);
                else if (session->graphicsApi == GraphicsApi::Vulkan)
                    framePublished = publish_projection_gpu_vulkan(session, projection);
                else
                    framePublished = false;
                if (!framePublished)
                    framePublished = publish_projection(session, projection);
                break;
            }
        }
    }
    for (auto* swapchain : session->swapchains)
        swapchain->lastReleasedImage = UINT32_MAX;
    session->frameBegun = false;
    session->frameWaited = false;
    return (!projectionSubmitted || framePublished) ? XR_SUCCESS : XR_ERROR_RUNTIME_FAILURE;
}

XrResult XRAPI_CALL xrLocateViews(
    XrSession session, const XrViewLocateInfo* info, XrViewState* viewState,
    uint32_t capacity, uint32_t* count, XrView* views)
{
    if (!session || !info || !viewState || !count ||
        viewState->type != XR_TYPE_VIEW_STATE ||
        info->viewConfigurationType != XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO)
        return XR_ERROR_VALIDATION_FAILURE;
    *count = 2;
    if (!capacity) return XR_SUCCESS;
    if (capacity < 2) return XR_ERROR_SIZE_INSUFFICIENT;
    if (!views) return XR_ERROR_VALIDATION_FAILURE;

    float values[kTrackingFloats]{};
    const bool tracked = read_tracking(values);
    XrPosef head = tracked ? pose_from_tracking(values, 11) :
        XrPosef{{0,0,0,1},{0,0,0}};
    const XrVector3f eyeOffsets[2] = {{-0.032f,0,0},{0.032f,0,0}};
    for (uint32_t i = 0; i < 2; ++i)
    {
        if (views[i].type != XR_TYPE_VIEW) return XR_ERROR_VALIDATION_FAILURE;
        views[i].pose = head;
        XrVector3f offset{};
        rotate_vector(head.orientation, eyeOffsets[i], offset);
        views[i].pose.position.x += offset.x;
        views[i].pose.position.y += offset.y;
        views[i].pose.position.z += offset.z;
        views[i].fov = {-0.7853982f, 0.7853982f, 0.7853982f, -0.7853982f};
    }
    viewState->viewStateFlags = tracked
        ? XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT |
          XR_VIEW_STATE_ORIENTATION_TRACKED_BIT | XR_VIEW_STATE_POSITION_TRACKED_BIT
        : XR_VIEW_STATE_ORIENTATION_VALID_BIT | XR_VIEW_STATE_POSITION_VALID_BIT;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrCreateReferenceSpace(
    XrSession session, const XrReferenceSpaceCreateInfo* info, XrSpace* output)
{
    if (!session || !info || !output ||
        info->type != XR_TYPE_REFERENCE_SPACE_CREATE_INFO)
        return XR_ERROR_VALIDATION_FAILURE;
    if (info->referenceSpaceType != XR_REFERENCE_SPACE_TYPE_VIEW &&
        info->referenceSpaceType != XR_REFERENCE_SPACE_TYPE_LOCAL &&
        info->referenceSpaceType != XR_REFERENCE_SPACE_TYPE_STAGE)
        return XR_ERROR_REFERENCE_SPACE_UNSUPPORTED;
    auto space = std::make_unique<XrSpace_T>();
    space->session = session;
    space->referenceType = info->referenceSpaceType;
    space->offset = info->poseInReferenceSpace;
    *output = space.release();
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrEnumerateReferenceSpaces(
    XrSession session, uint32_t capacity, uint32_t* count, XrReferenceSpaceType* spaces)
{
    if (!session) return XR_ERROR_HANDLE_INVALID;
    return enumerate_values(capacity, count, spaces,
        std::vector<XrReferenceSpaceType>{
            XR_REFERENCE_SPACE_TYPE_VIEW, XR_REFERENCE_SPACE_TYPE_LOCAL,
            XR_REFERENCE_SPACE_TYPE_STAGE});
}

XrResult XRAPI_CALL xrGetReferenceSpaceBoundsRect(
    XrSession session, XrReferenceSpaceType type, XrExtent2Df* bounds)
{
    if (!session || !bounds) return XR_ERROR_VALIDATION_FAILURE;
    return XR_SPACE_BOUNDS_UNAVAILABLE;
}

XrResult XRAPI_CALL xrCreateActionSpace(
    XrSession session, const XrActionSpaceCreateInfo* info, XrSpace* output)
{
    if (!session || !info || !output || info->type != XR_TYPE_ACTION_SPACE_CREATE_INFO ||
        !info->action || info->action->type != XR_ACTION_TYPE_POSE_INPUT)
        return XR_ERROR_VALIDATION_FAILURE;
    auto space = std::make_unique<XrSpace_T>();
    space->session = session;
    space->action = info->action;
    space->subactionPath = info->subactionPath;
    space->offset = info->poseInActionSpace;
    *output = space.release();
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrDestroySpace(XrSpace space)
{
    if (!space) return XR_ERROR_HANDLE_INVALID;
    delete space;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrLocateSpace(
    XrSpace space, XrSpace base, XrTime time, XrSpaceLocation* location)
{
    if (!space || !base || !location || location->type != XR_TYPE_SPACE_LOCATION ||
        space->session != base->session) return XR_ERROR_VALIDATION_FAILURE;
    float values[kTrackingFloats]{};
    const bool tracked = read_tracking(values);
    XrPosef pose{{0,0,0,1},{0,0,0}};
    XrPosef basePose{{0,0,0,1},{0,0,0}};
    if (space->action)
    {
        const bool left = is_left_path(space->session->instance, space->subactionPath);
        pose = tracked ? pose_from_tracking(values, left ? 14 : 21) : pose;
    }
    else if (space->referenceType == XR_REFERENCE_SPACE_TYPE_VIEW)
        pose = tracked ? pose_from_tracking(values, 11) : pose;

    if (base->action)
    {
        const bool left = is_left_path(base->session->instance, base->subactionPath);
        basePose = tracked ? pose_from_tracking(values, left ? 14 : 21) : basePose;
    }
    else if (base->referenceType == XR_REFERENCE_SPACE_TYPE_VIEW)
        basePose = tracked ? pose_from_tracking(values, 11) : basePose;

    pose = compose_pose(pose, space->offset);
    basePose = compose_pose(basePose, base->offset);
    location->pose = compose_pose(inverse_pose(basePose), pose);
    location->locationFlags = XR_SPACE_LOCATION_ORIENTATION_VALID_BIT |
                              XR_SPACE_LOCATION_POSITION_VALID_BIT;
    if (tracked)
        location->locationFlags |= XR_SPACE_LOCATION_ORIENTATION_TRACKED_BIT |
                                   XR_SPACE_LOCATION_POSITION_TRACKED_BIT;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrCreateSwapchain(
    XrSession session, const XrSwapchainCreateInfo* info, XrSwapchain* output)
{
    if (!session || !info || !output || info->type != XR_TYPE_SWAPCHAIN_CREATE_INFO)
        return XR_ERROR_VALIDATION_FAILURE;
    if ((session->graphicsApi == GraphicsApi::Vulkan &&
         info->format != VK_FORMAT_R8G8B8A8_UNORM) ||
        (session->graphicsApi != GraphicsApi::Vulkan &&
         info->format != DXGI_FORMAT_R8G8B8A8_UNORM))
        return XR_ERROR_SWAPCHAIN_FORMAT_UNSUPPORTED;
    if (info->width < 2 || info->width > kMaxEyeDimension ||
        info->height < 2 || info->height > kMaxEyeDimension)
        return XR_ERROR_SWAPCHAIN_RECT_INVALID;
    /* The compositor publishes exactly two eyes: either two separate
       single-layer swapchains or one two-slice array swapchain. Reject
       additional slices instead of silently dropping their contents. */
    if (info->arraySize < 1 || info->arraySize > 2 ||
        info->mipCount != 1 || info->faceCount != 1 ||
        info->sampleCount != 1)
        return XR_ERROR_SWAPCHAIN_CREATE_FAILED;

    auto swapchain = std::make_unique<XrSwapchain_T>();
    swapchain->session = session;
    swapchain->width = info->width;
    swapchain->height = info->height;
    swapchain->arraySize = info->arraySize;
    if (session->graphicsApi != GraphicsApi::Vulkan)
        swapchain->format = static_cast<DXGI_FORMAT>(info->format);

    if (!(info->usageFlags & XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT))
        return XR_ERROR_VALIDATION_FAILURE;

    if (session->graphicsApi == GraphicsApi::Vulkan)
    {
        if (!(info->usageFlags & XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT))
            return XR_ERROR_VALIDATION_FAILURE;
        auto createImage = get_device_proc<PFN_vkCreateImage>(
            session, "vkCreateImage");
        auto getRequirements = get_device_proc<PFN_vkGetImageMemoryRequirements>(
            session, "vkGetImageMemoryRequirements");
        auto allocateMemory = get_device_proc<PFN_vkAllocateMemory>(
            session, "vkAllocateMemory");
        auto bindMemory = get_device_proc<PFN_vkBindImageMemory>(
            session, "vkBindImageMemory");
        auto getMemoryProperties =
            get_instance_proc<PFN_vkGetPhysicalDeviceMemoryProperties>(
                session, "vkGetPhysicalDeviceMemoryProperties");
        if (!createImage || !getRequirements || !allocateMemory ||
            !bindMemory || !getMemoryProperties)
            return XR_ERROR_RUNTIME_FAILURE;

        VkImageUsageFlags usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                                  VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        if (info->usageFlags & XR_SWAPCHAIN_USAGE_SAMPLED_BIT)
            usage |= VK_IMAGE_USAGE_SAMPLED_BIT;
        if (info->usageFlags & XR_SWAPCHAIN_USAGE_UNORDERED_ACCESS_BIT)
            usage |= VK_IMAGE_USAGE_STORAGE_BIT;
        if (info->usageFlags & XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT)
            usage |= VK_IMAGE_USAGE_TRANSFER_DST_BIT;

        VkPhysicalDeviceMemoryProperties memoryProperties{};
        getMemoryProperties(session->vkPhysicalDevice, &memoryProperties);
        for (uint32_t i = 0; i < 3; ++i)
        {
            VkImageCreateInfo imageInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
            imageInfo.imageType = VK_IMAGE_TYPE_2D;
            if (info->usageFlags & XR_SWAPCHAIN_USAGE_MUTABLE_FORMAT_BIT)
                imageInfo.flags |= VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
            imageInfo.format = VK_FORMAT_R8G8B8A8_UNORM;
            imageInfo.extent = {info->width, info->height, 1};
            imageInfo.mipLevels = info->mipCount;
            imageInfo.arrayLayers = info->arraySize;
            imageInfo.samples = static_cast<VkSampleCountFlagBits>(info->sampleCount);
            imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
            imageInfo.usage = usage;
            imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

            VkImage image = VK_NULL_HANDLE;
            if (createImage(session->vkDevice, &imageInfo, nullptr, &image) != VK_SUCCESS)
            {
                release_swapchain(swapchain.get());
                return XR_ERROR_RUNTIME_FAILURE;
            }
            swapchain->vkImages.push_back(image);

            VkMemoryRequirements requirements{};
            getRequirements(session->vkDevice, image, &requirements);
            uint32_t memoryType = UINT32_MAX;
            for (uint32_t m = 0; m < memoryProperties.memoryTypeCount; ++m)
            {
                if ((requirements.memoryTypeBits & (1u << m)) &&
                    (memoryProperties.memoryTypes[m].propertyFlags &
                     VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT))
                {
                    memoryType = m;
                    break;
                }
            }
            if (memoryType == UINT32_MAX)
            {
                for (uint32_t m = 0; m < memoryProperties.memoryTypeCount; ++m)
                    if (requirements.memoryTypeBits & (1u << m)) {
                        memoryType = m;
                        break;
                    }
            }
            if (memoryType == UINT32_MAX)
            {
                release_swapchain(swapchain.get());
                return XR_ERROR_RUNTIME_FAILURE;
            }
            VkMemoryAllocateInfo allocation{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            allocation.allocationSize = requirements.size;
            allocation.memoryTypeIndex = memoryType;
            VkDeviceMemory memory = VK_NULL_HANDLE;
            if (allocateMemory(session->vkDevice, &allocation, nullptr, &memory) != VK_SUCCESS)
            {
                release_swapchain(swapchain.get());
                return XR_ERROR_RUNTIME_FAILURE;
            }
            swapchain->vkMemory.push_back(memory);
            if (bindMemory(session->vkDevice, image, memory, 0) != VK_SUCCESS)
            {
                release_swapchain(swapchain.get());
                return XR_ERROR_RUNTIME_FAILURE;
            }
            swapchain->vkImageInitialized.push_back(false);
        }
    }
    else if (session->graphicsApi == GraphicsApi::D3D12)
    {
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = info->width;
        desc.Height = info->height;
        desc.DepthOrArraySize = static_cast<UINT16>(info->arraySize);
        desc.MipLevels = static_cast<UINT16>(info->mipCount);
        desc.Format = static_cast<DXGI_FORMAT>(info->format);
        desc.SampleDesc.Count = info->sampleCount;
        desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        if (!(info->usageFlags & XR_SWAPCHAIN_USAGE_SAMPLED_BIT))
            desc.Flags |= D3D12_RESOURCE_FLAG_DENY_SHADER_RESOURCE;
        if (info->usageFlags & XR_SWAPCHAIN_USAGE_UNORDERED_ACCESS_BIT)
            desc.Flags |= D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;

        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        heap.CPUPageProperty = D3D12_CPU_PAGE_PROPERTY_UNKNOWN;
        heap.MemoryPoolPreference = D3D12_MEMORY_POOL_UNKNOWN;
        heap.CreationNodeMask = 1;
        heap.VisibleNodeMask = 1;
        for (uint32_t i = 0; i < 3; ++i)
        {
            ID3D12Resource* image = nullptr;
            if (FAILED(session->device12->CreateCommittedResource(
                    &heap, D3D12_HEAP_FLAG_NONE, &desc,
                    D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr,
                    IID_PPV_ARGS(&image))))
            {
                release_swapchain(swapchain.get());
                return XR_ERROR_RUNTIME_FAILURE;
            }
            swapchain->images12.push_back(image);
        }
    }
    else
    {
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = info->width;
        desc.Height = info->height;
        desc.MipLevels = info->mipCount;
        desc.ArraySize = info->arraySize;
        desc.Format = swapchain->format;
        desc.SampleDesc.Count = info->sampleCount;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        for (uint32_t i = 0; i < 3; ++i)
        {
            ID3D11Texture2D* image = nullptr;
            if (FAILED(session->device->CreateTexture2D(&desc, nullptr, &image)))
            {
                release_swapchain(swapchain.get());
                return XR_ERROR_RUNTIME_FAILURE;
            }
            swapchain->images.push_back(image);
        }
    }
    XrSwapchain handle = swapchain.release();
    session->swapchains.push_back(handle);
    *output = handle;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrDestroySwapchain(XrSwapchain swapchain)
{
    if (!swapchain) return XR_ERROR_HANDLE_INVALID;
    release_swapchain(swapchain);
    auto& list = swapchain->session->swapchains;
    list.erase(std::remove(list.begin(), list.end(), swapchain), list.end());
    delete swapchain;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrEnumerateSwapchainFormats(
    XrSession session, uint32_t capacity, uint32_t* count, int64_t* formats)
{
    if (!session) return XR_ERROR_HANDLE_INVALID;
    const int64_t format = session->graphicsApi == GraphicsApi::Vulkan
        ? static_cast<int64_t>(VK_FORMAT_R8G8B8A8_UNORM)
        : static_cast<int64_t>(DXGI_FORMAT_R8G8B8A8_UNORM);
    return enumerate_values(capacity, count, formats, std::vector<int64_t>{format});
}

XrResult XRAPI_CALL xrEnumerateSwapchainImages(
    XrSwapchain swapchain, uint32_t capacity, uint32_t* count,
    XrSwapchainImageBaseHeader* images)
{
    if (!swapchain || !count) return XR_ERROR_VALIDATION_FAILURE;
    const uint32_t imageCount =
        swapchain->session->graphicsApi == GraphicsApi::Vulkan
            ? static_cast<uint32_t>(swapchain->vkImages.size())
            : swapchain->session->graphicsApi == GraphicsApi::D3D12
                ? static_cast<uint32_t>(swapchain->images12.size())
                : static_cast<uint32_t>(swapchain->images.size());
    *count = imageCount;
    if (!capacity) return XR_SUCCESS;
    if (capacity < imageCount) return XR_ERROR_SIZE_INSUFFICIENT;
    if (!images) return XR_ERROR_VALIDATION_FAILURE;
    if (swapchain->session->graphicsApi == GraphicsApi::Vulkan)
    {
        auto* vkImages = reinterpret_cast<XrSwapchainImageVulkan2KHR*>(images);
        for (uint32_t i = 0; i < imageCount; ++i)
        {
            if (vkImages[i].type != XR_TYPE_SWAPCHAIN_IMAGE_VULKAN_KHR)
                return XR_ERROR_VALIDATION_FAILURE;
            vkImages[i].image = swapchain->vkImages[i];
        }
    }
    else if (swapchain->session->graphicsApi == GraphicsApi::D3D12)
    {
        auto* d3dImages = reinterpret_cast<XrSwapchainImageD3D12KHR*>(images);
        for (uint32_t i = 0; i < imageCount; ++i)
        {
            if (d3dImages[i].type != XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR)
                return XR_ERROR_VALIDATION_FAILURE;
            d3dImages[i].texture = swapchain->images12[i];
        }
    }
    else
    {
        auto* d3dImages = reinterpret_cast<XrSwapchainImageD3D11KHR*>(images);
        for (uint32_t i = 0; i < imageCount; ++i)
        {
            if (d3dImages[i].type != XR_TYPE_SWAPCHAIN_IMAGE_D3D11_KHR)
                return XR_ERROR_VALIDATION_FAILURE;
            d3dImages[i].texture = swapchain->images[i];
        }
    }
    return XR_SUCCESS;
}

bool initialize_vk_swapchain_image(XrSwapchain swapchain, uint32_t imageIndex)
{
    if (!swapchain || !swapchain->session ||
        swapchain->session->graphicsApi != GraphicsApi::Vulkan ||
        imageIndex >= swapchain->vkImages.size() ||
        imageIndex >= swapchain->vkImageInitialized.size())
        return false;
    if (swapchain->vkImageInitialized[imageIndex]) return true;

    XrSession session = swapchain->session;
    auto createPool = get_device_proc<PFN_vkCreateCommandPool>(session, "vkCreateCommandPool");
    auto destroyPool = get_device_proc<PFN_vkDestroyCommandPool>(session, "vkDestroyCommandPool");
    auto allocate = get_device_proc<PFN_vkAllocateCommandBuffers>(session, "vkAllocateCommandBuffers");
    auto begin = get_device_proc<PFN_vkBeginCommandBuffer>(session, "vkBeginCommandBuffer");
    auto end = get_device_proc<PFN_vkEndCommandBuffer>(session, "vkEndCommandBuffer");
    auto barrier = get_device_proc<PFN_vkCmdPipelineBarrier>(session, "vkCmdPipelineBarrier");
    auto submit = get_device_proc<PFN_vkQueueSubmit>(session, "vkQueueSubmit");
    auto waitIdle = get_device_proc<PFN_vkQueueWaitIdle>(session, "vkQueueWaitIdle");
    if (!createPool || !destroyPool || !allocate || !begin || !end ||
        !barrier || !submit || !waitIdle)
        return false;

    VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    poolInfo.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
    poolInfo.queueFamilyIndex = session->vkQueueFamily;
    VkCommandPool pool = VK_NULL_HANDLE;
    if (createPool(session->vkDevice, &poolInfo, nullptr, &pool) != VK_SUCCESS)
        return false;

    VkCommandBufferAllocateInfo allocation{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    allocation.commandPool = pool;
    allocation.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    allocation.commandBufferCount = 1;
    VkCommandBuffer command = VK_NULL_HANDLE;
    bool success = false;
    if (allocate(session->vkDevice, &allocation, &command) == VK_SUCCESS)
    {
        VkCommandBufferBeginInfo beginInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (begin(command, &beginInfo) == VK_SUCCESS)
        {
            VkImageMemoryBarrier imageBarrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            imageBarrier.srcAccessMask = 0;
            imageBarrier.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                                         VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            imageBarrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            imageBarrier.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            imageBarrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            imageBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            imageBarrier.image = swapchain->vkImages[imageIndex];
            imageBarrier.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            imageBarrier.subresourceRange.baseMipLevel = 0;
            imageBarrier.subresourceRange.levelCount = 1;
            imageBarrier.subresourceRange.baseArrayLayer = 0;
            imageBarrier.subresourceRange.layerCount = swapchain->arraySize;
            barrier(command, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                    VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
                    0, nullptr, 0, nullptr, 1, &imageBarrier);
            if (end(command) == VK_SUCCESS)
            {
                VkSubmitInfo submitInfo{VK_STRUCTURE_TYPE_SUBMIT_INFO};
                submitInfo.commandBufferCount = 1;
                submitInfo.pCommandBuffers = &command;
                if (submit(session->vkQueue, 1, &submitInfo, VK_NULL_HANDLE) == VK_SUCCESS &&
                    waitIdle(session->vkQueue) == VK_SUCCESS)
                    success = true;
            }
        }
    }
    destroyPool(session->vkDevice, pool, nullptr);
    if (success) swapchain->vkImageInitialized[imageIndex] = true;
    return success;
}

XrResult XRAPI_CALL xrAcquireSwapchainImage(
    XrSwapchain swapchain, const XrSwapchainImageAcquireInfo* info, uint32_t* index)
{
    if (!swapchain || !info || !index || info->type != XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO)
        return XR_ERROR_VALIDATION_FAILURE;
    if (swapchain->acquiredImage != UINT32_MAX) return XR_ERROR_CALL_ORDER_INVALID;
    const uint32_t imageCount =
        swapchain->session->graphicsApi == GraphicsApi::Vulkan
            ? static_cast<uint32_t>(swapchain->vkImages.size())
            : swapchain->session->graphicsApi == GraphicsApi::D3D12
                ? static_cast<uint32_t>(swapchain->images12.size())
                : static_cast<uint32_t>(swapchain->images.size());
    if (!imageCount) return XR_ERROR_RUNTIME_FAILURE;
    const uint32_t nextImage = swapchain->nextImage++ % imageCount;
    if (swapchain->session->graphicsApi == GraphicsApi::Vulkan &&
        !initialize_vk_swapchain_image(swapchain, nextImage))
        return XR_ERROR_RUNTIME_FAILURE;
    swapchain->lastReleasedImage = UINT32_MAX;
    swapchain->acquiredImage = nextImage;
    *index = swapchain->acquiredImage;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrWaitSwapchainImage(
    XrSwapchain swapchain, const XrSwapchainImageWaitInfo* info)
{
    if (!swapchain || !info || info->type != XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO ||
        swapchain->acquiredImage == UINT32_MAX) return XR_ERROR_CALL_ORDER_INVALID;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrReleaseSwapchainImage(
    XrSwapchain swapchain, const XrSwapchainImageReleaseInfo* info)
{
    if (!swapchain || !info || info->type != XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO ||
        swapchain->acquiredImage == UINT32_MAX) return XR_ERROR_CALL_ORDER_INVALID;
    swapchain->lastReleasedImage = swapchain->acquiredImage;
    swapchain->acquiredImage = UINT32_MAX;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrStringToPath(XrInstance instance, const char* text, XrPath* path)
{
    if (!instance || !text || !path || text[0] != '/') return XR_ERROR_PATH_FORMAT_INVALID;
    auto found = instance->paths.find(text);
    if (found != instance->paths.end()) { *path = found->second; return XR_SUCCESS; }
    const XrPath id = instance->nextPath++;
    instance->paths.emplace(text, id);
    instance->pathNames.emplace(id, text);
    *path = id;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrPathToString(
    XrInstance instance, XrPath path, uint32_t capacity, uint32_t* count, char* buffer)
{
    if (!instance || !count) return XR_ERROR_VALIDATION_FAILURE;
    const auto value = path_name(instance, path);
    if (value.empty()) return XR_ERROR_PATH_INVALID;
    *count = static_cast<uint32_t>(value.size() + 1);
    if (!capacity) return XR_SUCCESS;
    if (capacity < *count) return XR_ERROR_SIZE_INSUFFICIENT;
    if (!buffer) return XR_ERROR_VALIDATION_FAILURE;
    std::memcpy(buffer, value.c_str(), *count);
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrCreateActionSet(
    XrInstance instance, const XrActionSetCreateInfo* info, XrActionSet* output)
{
    if (!instance || !info || !output || info->type != XR_TYPE_ACTION_SET_CREATE_INFO)
        return XR_ERROR_VALIDATION_FAILURE;
    auto set = std::make_unique<XrActionSet_T>();
    set->instance = instance;
    set->name = info->actionSetName;
    set->localizedName = info->localizedActionSetName;
    XrActionSet handle = set.release();
    g_instanceActionSets[instance].push_back(handle);
    *output = handle;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrDestroyActionSet(XrActionSet set)
{
    if (!set) return XR_ERROR_HANDLE_INVALID;
    for (auto* action : set->actions) delete action;
    set->actions.clear();
    auto& sets = g_instanceActionSets[set->instance];
    sets.erase(std::remove(sets.begin(), sets.end(), set), sets.end());
    delete set;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrCreateAction(
    XrActionSet set, const XrActionCreateInfo* info, XrAction* output)
{
    if (!set || !info || !output || info->type != XR_TYPE_ACTION_CREATE_INFO)
        return XR_ERROR_VALIDATION_FAILURE;
    auto action = std::make_unique<XrAction_T>();
    action->actionSet = set;
    action->name = info->actionName;
    action->localizedName = info->localizedActionName;
    action->type = info->actionType;
    if (info->countSubactionPaths && info->subactionPaths)
        action->subactionPaths.assign(info->subactionPaths,
            info->subactionPaths + info->countSubactionPaths);
    XrAction handle = action.release();
    set->actions.push_back(handle);
    *output = handle;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrDestroyAction(XrAction action)
{
    if (!action) return XR_ERROR_HANDLE_INVALID;
    auto& actions = action->actionSet->actions;
    actions.erase(std::remove(actions.begin(), actions.end(), action), actions.end());
    delete action;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrSuggestInteractionProfileBindings(
    XrInstance instance, const XrInteractionProfileSuggestedBinding* info)
{
    if (!instance || !info || info->type != XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING)
        return XR_ERROR_VALIDATION_FAILURE;
    for (uint32_t i = 0; i < info->countSuggestedBindings; ++i)
    {
        const auto& binding = info->suggestedBindings[i];
        if (!binding.action) continue;
        binding.action->bindings.push_back(path_name(instance, binding.binding));
    }
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrAttachSessionActionSets(
    XrSession session, const XrSessionActionSetsAttachInfo* info)
{
    if (!session || !info || info->type != XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO ||
        (info->countActionSets && !info->actionSets))
        return XR_ERROR_VALIDATION_FAILURE;
    if (!session->actionSets.empty()) return XR_ERROR_ACTIONSETS_ALREADY_ATTACHED;
    for (uint32_t i = 0; i < info->countActionSets; ++i)
    {
        if (!info->actionSets[i] || info->actionSets[i]->instance != session->instance)
            return XR_ERROR_HANDLE_INVALID;
        session->actionSets.push_back(info->actionSets[i]);
    }
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrSyncActions(XrSession session, const XrActionsSyncInfo* info)
{
    if (!session || !info || info->type != XR_TYPE_ACTIONS_SYNC_INFO)
        return XR_ERROR_VALIDATION_FAILURE;
    return session->actionSets.empty() ? XR_ERROR_ACTIONSET_NOT_ATTACHED : XR_SUCCESS;
}

bool action_left(XrAction action, XrPath subaction)
{
    if (subaction) return is_left_path(action->actionSet->instance, subaction);
    for (const auto& binding : action->bindings)
        if (binding.find("/left/") != std::string::npos) return true;
    return false;
}

std::string action_binding(XrAction action, XrPath subaction)
{
    if (subaction)
    {
        const bool left = is_left_path(action->actionSet->instance, subaction);
        const std::string side = left ? "/left/" : "/right/";
        for (const auto& binding : action->bindings)
            if (binding.find(side) != std::string::npos) return binding;
    }
    return action->bindings.empty() ? action->name : action->bindings.front();
}

XrResult XRAPI_CALL xrGetActionStateBoolean(
    XrSession session, const XrActionStateGetInfo* info, XrActionStateBoolean* state)
{
    if (!session || !info || !state || state->type != XR_TYPE_ACTION_STATE_BOOLEAN ||
        !info->action || info->action->type != XR_ACTION_TYPE_BOOLEAN_INPUT)
        return XR_ERROR_ACTION_TYPE_MISMATCH;
    float v[kTrackingFloats]{};
    const bool tracked = read_tracking(v);
    const bool left = action_left(info->action, info->subactionPath);
    const std::string binding = action_binding(info->action, info->subactionPath);
    state->currentState = XR_FALSE;
    uint32_t bit = UINT32_MAX;
    if (binding.find("/input/a/") != std::string::npos) bit = left ? 2 : 0;
    else if (binding.find("/input/b/") != std::string::npos) bit = left ? 3 : 1;
    else if (binding.find("/input/x/") != std::string::npos) bit = 2;
    else if (binding.find("/input/y/") != std::string::npos) bit = 3;
    else if (binding.find("thumbstick/click") != std::string::npos) bit = left ? 7 : 8;
    else if (binding.find("menu/click") != std::string::npos) bit = 6;
    else if (binding.find("squeeze/click") != std::string::npos ||
             binding.find("grip/click") != std::string::npos) bit = left ? 4 : 5;
    else if (binding.find("trigger/click") != std::string::npos)
        state->currentState = (tracked && v[left ? 5 : 6] > 0.5f) ? XR_TRUE : XR_FALSE;
    if (bit != UINT32_MAX)
        state->currentState = tracked && (static_cast<uint32_t>(v[0]) & (1u << bit))
            ? XR_TRUE : XR_FALSE;
    state->changedSinceLastSync = XR_TRUE;
    state->lastChangeTime = now_ns();
    state->isActive = tracked ? XR_TRUE : XR_FALSE;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrGetActionStateFloat(
    XrSession session, const XrActionStateGetInfo* info, XrActionStateFloat* state)
{
    if (!session || !info || !state || state->type != XR_TYPE_ACTION_STATE_FLOAT ||
        !info->action || info->action->type != XR_ACTION_TYPE_FLOAT_INPUT)
        return XR_ERROR_ACTION_TYPE_MISMATCH;
    float v[kTrackingFloats]{};
    const bool tracked = read_tracking(v);
    const bool left = action_left(info->action, info->subactionPath);
    const std::string binding = action_binding(info->action, info->subactionPath);
    state->currentState = 0.0f;
    if (binding.find("trigger") != std::string::npos)
        state->currentState = tracked ? v[left ? 5 : 6] : 0.0f;
    else if (binding.find("squeeze") != std::string::npos ||
             binding.find("grip") != std::string::npos)
        state->currentState = tracked &&
            (static_cast<uint32_t>(v[0]) & (1u << (left ? 4 : 5))) ? 1.0f : 0.0f;
    else
        state->currentState = 0.0f;
    state->changedSinceLastSync = XR_TRUE;
    state->lastChangeTime = now_ns();
    state->isActive = tracked ? XR_TRUE : XR_FALSE;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrGetActionStateVector2f(
    XrSession session, const XrActionStateGetInfo* info, XrActionStateVector2f* state)
{
    if (!session || !info || !state || state->type != XR_TYPE_ACTION_STATE_VECTOR2F ||
        !info->action || info->action->type != XR_ACTION_TYPE_VECTOR2F_INPUT)
        return XR_ERROR_ACTION_TYPE_MISMATCH;
    float v[kTrackingFloats]{};
    const bool tracked = read_tracking(v);
    const bool left = action_left(info->action, info->subactionPath);
    state->currentState = tracked
        ? XrVector2f{v[left ? 1 : 3], v[left ? 2 : 4]} : XrVector2f{0,0};
    state->changedSinceLastSync = XR_TRUE;
    state->lastChangeTime = now_ns();
    state->isActive = tracked ? XR_TRUE : XR_FALSE;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrGetActionStatePose(
    XrSession session, const XrActionStateGetInfo* info, XrActionStatePose* state)
{
    if (!session || !info || !state || state->type != XR_TYPE_ACTION_STATE_POSE ||
        !info->action || info->action->type != XR_ACTION_TYPE_POSE_INPUT)
        return XR_ERROR_ACTION_TYPE_MISMATCH;
    float v[kTrackingFloats]{};
    state->isActive = read_tracking(v) ? XR_TRUE : XR_FALSE;
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrEnumerateBoundSourcesForAction(
    XrSession session, const XrBoundSourcesForActionEnumerateInfo* info,
    uint32_t capacity, uint32_t* count, XrPath* sources)
{
    if (!session || !info || info->type != XR_TYPE_BOUND_SOURCES_FOR_ACTION_ENUMERATE_INFO ||
        !info->action || !count)
        return XR_ERROR_VALIDATION_FAILURE;
    std::vector<XrPath> paths;
    for (const auto& binding : info->action->bindings)
    {
        XrPath path = XR_NULL_PATH;
        if (XR_SUCCEEDED(xrStringToPath(session->instance, binding.c_str(), &path)))
            paths.push_back(path);
    }
    return enumerate_values(capacity, count, sources, paths);
}

XrResult XRAPI_CALL xrGetInputSourceLocalizedName(
    XrSession session, const XrInputSourceLocalizedNameGetInfo* info,
    uint32_t capacity, uint32_t* count, char* buffer)
{
    if (!session || !info ||
        info->type != XR_TYPE_INPUT_SOURCE_LOCALIZED_NAME_GET_INFO || !count)
        return XR_ERROR_VALIDATION_FAILURE;
    const std::string path = path_name(session->instance, info->sourcePath);
    if (path.empty()) return XR_ERROR_PATH_INVALID;
    const char* name = is_left_path(session->instance, info->sourcePath)
        ? "Left Touch Controller" : "Right Touch Controller";
    const uint32_t required = static_cast<uint32_t>(std::strlen(name) + 1);
    *count = required;
    if (!capacity) return XR_SUCCESS;
    if (capacity < required) return XR_ERROR_SIZE_INSUFFICIENT;
    if (!buffer) return XR_ERROR_VALIDATION_FAILURE;
    std::memcpy(buffer, name, required);
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrGetCurrentInteractionProfile(
    XrSession session, XrPath, XrInteractionProfileState* state)
{
    if (!session || !state || state->type != XR_TYPE_INTERACTION_PROFILE_STATE)
        return XR_ERROR_VALIDATION_FAILURE;
    xrStringToPath(session->instance, "/interaction_profiles/oculus/touch_controller",
                   &state->interactionProfile);
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrApplyHapticFeedback(
    XrSession session, const XrHapticActionInfo* info,
    const XrHapticBaseHeader* haptic)
{
    if (!session || !info || !haptic || haptic->type != XR_TYPE_HAPTIC_VIBRATION)
        return XR_ERROR_VALIDATION_FAILURE;
    const auto* vibration = reinterpret_cast<const XrHapticVibration*>(haptic);
    const float amplitude = std::clamp(vibration->amplitude, 0.0f, 1.0f);
    uint32_t duration = vibration->duration == XR_INFINITE_DURATION
        ? 1000u : static_cast<uint32_t>(std::clamp<XrDuration>(
            vibration->duration / 1'000'000, 1, 1000));
    return send_haptic(info->action, info->subactionPath, amplitude, duration)
        ? XR_SUCCESS : XR_ERROR_RUNTIME_FAILURE;
}

XrResult XRAPI_CALL xrStopHapticFeedback(
    XrSession session, const XrHapticActionInfo* info)
{
    if (!session || !info) return XR_ERROR_VALIDATION_FAILURE;
    return send_haptic(info->action, info->subactionPath, 0.0f, 1)
        ? XR_SUCCESS : XR_ERROR_RUNTIME_FAILURE;
}

XrResult XRAPI_CALL xrResultToString(XrInstance, XrResult result, char buffer[XR_MAX_RESULT_STRING_SIZE])
{
    if (!buffer) return XR_ERROR_VALIDATION_FAILURE;
    std::snprintf(buffer, XR_MAX_RESULT_STRING_SIZE, "XrResult(%d)", static_cast<int>(result));
    return XR_SUCCESS;
}

XrResult XRAPI_CALL xrStructureTypeToString(
    XrInstance, XrStructureType type, char buffer[XR_MAX_STRUCTURE_NAME_SIZE])
{
    if (!buffer) return XR_ERROR_VALIDATION_FAILURE;
    std::snprintf(buffer, XR_MAX_STRUCTURE_NAME_SIZE, "XrStructureType(%d)", static_cast<int>(type));
    return XR_SUCCESS;
}

#define XR_ENTRY(name) {#name, reinterpret_cast<PFN_xrVoidFunction>(name)}
const std::unordered_map<std::string, PFN_xrVoidFunction> g_functions = {
    XR_ENTRY(xrGetInstanceProcAddr),
    XR_ENTRY(xrEnumerateInstanceExtensionProperties),
    XR_ENTRY(xrCreateInstance),
    XR_ENTRY(xrDestroyInstance),
    XR_ENTRY(xrGetInstanceProperties),
    XR_ENTRY(xrGetSystem),
    XR_ENTRY(xrGetSystemProperties),
    XR_ENTRY(xrEnumerateViewConfigurations),
    XR_ENTRY(xrGetViewConfigurationProperties),
    XR_ENTRY(xrEnumerateViewConfigurationViews),
    XR_ENTRY(xrEnumerateEnvironmentBlendModes),
    XR_ENTRY(xrCreateSession),
    XR_ENTRY(xrDestroySession),
    XR_ENTRY(xrBeginSession),
    XR_ENTRY(xrEndSession),
    XR_ENTRY(xrRequestExitSession),
    XR_ENTRY(xrPollEvent),
    XR_ENTRY(xrWaitFrame),
    XR_ENTRY(xrBeginFrame),
    XR_ENTRY(xrEndFrame),
    XR_ENTRY(xrLocateViews),
    XR_ENTRY(xrCreateReferenceSpace),
    XR_ENTRY(xrEnumerateReferenceSpaces),
    XR_ENTRY(xrGetReferenceSpaceBoundsRect),
    XR_ENTRY(xrCreateActionSpace),
    XR_ENTRY(xrDestroySpace),
    XR_ENTRY(xrLocateSpace),
    XR_ENTRY(xrCreateSwapchain),
    XR_ENTRY(xrDestroySwapchain),
    XR_ENTRY(xrEnumerateSwapchainFormats),
    XR_ENTRY(xrEnumerateSwapchainImages),
    XR_ENTRY(xrAcquireSwapchainImage),
    XR_ENTRY(xrWaitSwapchainImage),
    XR_ENTRY(xrReleaseSwapchainImage),
    XR_ENTRY(xrStringToPath),
    XR_ENTRY(xrPathToString),
    XR_ENTRY(xrCreateActionSet),
    XR_ENTRY(xrDestroyActionSet),
    XR_ENTRY(xrCreateAction),
    XR_ENTRY(xrDestroyAction),
    XR_ENTRY(xrSuggestInteractionProfileBindings),
    XR_ENTRY(xrAttachSessionActionSets),
    XR_ENTRY(xrSyncActions),
    XR_ENTRY(xrGetActionStateBoolean),
    XR_ENTRY(xrGetActionStateFloat),
    XR_ENTRY(xrGetActionStateVector2f),
    XR_ENTRY(xrGetActionStatePose),
    XR_ENTRY(xrEnumerateBoundSourcesForAction),
    XR_ENTRY(xrGetInputSourceLocalizedName),
    XR_ENTRY(xrGetCurrentInteractionProfile),
    XR_ENTRY(xrApplyHapticFeedback),
    XR_ENTRY(xrStopHapticFeedback),
    XR_ENTRY(xrGetD3D11GraphicsRequirementsKHR),
    XR_ENTRY(xrGetD3D12GraphicsRequirementsKHR),
    XR_ENTRY(xrCreateVulkanInstanceKHR),
    XR_ENTRY(xrCreateVulkanDeviceKHR),
    XR_ENTRY(xrGetVulkanGraphicsDevice2KHR),
    XR_ENTRY(xrGetVulkanGraphicsRequirements2KHR),
    XR_ENTRY(xrResultToString),
    XR_ENTRY(xrStructureTypeToString)
};
#undef XR_ENTRY

} // namespace

extern "C" XrResult XRAPI_CALL xrGetInstanceProcAddr(
    XrInstance, const char* name, PFN_xrVoidFunction* function)
{
    if (!name || !function) return XR_ERROR_VALIDATION_FAILURE;
    *function = nullptr;
    const auto it = g_functions.find(name);
    if (it == g_functions.end()) return XR_ERROR_FUNCTION_UNSUPPORTED;
    *function = it->second;
    return XR_SUCCESS;
}

extern "C" XrResult XRAPI_CALL xrNegotiateLoaderRuntimeInterface(
    const XrNegotiateLoaderInfo* loaderInfo, XrNegotiateRuntimeRequest* runtimeRequest)
{
    if (!loaderInfo || !runtimeRequest ||
        loaderInfo->structType != XR_LOADER_INTERFACE_STRUCT_LOADER_INFO ||
        runtimeRequest->structType != XR_LOADER_INTERFACE_STRUCT_RUNTIME_REQUEST ||
        loaderInfo->structVersion != XR_LOADER_INFO_STRUCT_VERSION ||
        runtimeRequest->structVersion != XR_RUNTIME_INFO_STRUCT_VERSION ||
        loaderInfo->structSize < sizeof(XrNegotiateLoaderInfo) ||
        runtimeRequest->structSize < sizeof(XrNegotiateRuntimeRequest) ||
        loaderInfo->minInterfaceVersion > XR_CURRENT_LOADER_RUNTIME_VERSION ||
        loaderInfo->maxInterfaceVersion < XR_CURRENT_LOADER_RUNTIME_VERSION ||
        XR_VERSION_MAJOR(loaderInfo->minApiVersion) != 1)
        return XR_ERROR_INITIALIZATION_FAILED;
    runtimeRequest->runtimeInterfaceVersion = XR_CURRENT_LOADER_RUNTIME_VERSION;
    runtimeRequest->runtimeApiVersion = XR_MAKE_VERSION(1, 0, 0);
    runtimeRequest->getInstanceProcAddr = xrGetInstanceProcAddr;
    return XR_SUCCESS;
}

BOOL WINAPI DllMain(HINSTANCE, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_DETACH)
    {
        if (g_tracking) UnmapViewOfFile(g_tracking);
        if (g_trackingMapping) CloseHandle(g_trackingMapping);
        if (g_trackingFile != INVALID_HANDLE_VALUE) CloseHandle(g_trackingFile);
        if (g_frameMemory) UnmapViewOfFile(g_frameMemory);
        if (g_frameMapping) CloseHandle(g_frameMapping);
        if (g_frameFile != INVALID_HANDLE_VALUE) CloseHandle(g_frameFile);
        if (g_hapticSocket != INVALID_SOCKET) closesocket(g_hapticSocket);
        if (g_winsockReady) WSACleanup();
    }
    return TRUE;
}
