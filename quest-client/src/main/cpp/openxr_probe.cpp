#include <jni.h>
#include <android/log.h>

#define XR_USE_PLATFORM_ANDROID
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <mutex>
#include <sstream>
#include <string>
#include <vector>

namespace {
constexpr char kTag[] = "APCVR-OpenXR";
std::mutex g_mutex;
XrInstance g_instance = XR_NULL_HANDLE;

std::string xr_error(const char* operation, XrResult result) {
    std::ostringstream out;
    out << operation << " failed (OpenXR result " << static_cast<int>(result) << ")";
    __android_log_print(ANDROID_LOG_ERROR, kTag, "%s", out.str().c_str());
    return out.str();
}

bool has_extension(const std::vector<XrExtensionProperties>& extensions,
                   const char* name) {
    for (const auto& extension : extensions) {
        if (std::string(extension.extensionName) == name) return true;
    }
    return false;
}
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_androidvrhost_questclient_QuestOpenXrBridge_initialize(
    JNIEnv* env, jobject /* thiz */, jobject activity) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_instance != XR_NULL_HANDLE) {
        return env->NewStringUTF("OpenXR instance already initialized.");
    }

    JavaVM* vm = nullptr;
    if (env->GetJavaVM(&vm) != JNI_OK || vm == nullptr || activity == nullptr) {
        return env->NewStringUTF("Android VM/activity unavailable for OpenXR loader initialization.");
    }

    PFN_xrInitializeLoaderKHR initialize_loader = nullptr;
    XrResult result = xrGetInstanceProcAddr(
        XR_NULL_HANDLE, "xrInitializeLoaderKHR",
        reinterpret_cast<PFN_xrVoidFunction*>(&initialize_loader));
    if (XR_FAILED(result) || initialize_loader == nullptr) {
        return env->NewStringUTF("OpenXR Android loader initialization extension is unavailable.");
    }

    XrLoaderInitInfoAndroidKHR loader_info{
        XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR
    };
    loader_info.applicationVM = vm;
    loader_info.applicationContext = activity;
    result = initialize_loader(
        reinterpret_cast<const XrLoaderInitInfoBaseHeaderKHR*>(&loader_info));
    if (XR_FAILED(result)) {
        const auto message = xr_error("xrInitializeLoaderKHR", result);
        return env->NewStringUTF(message.c_str());
    }

    uint32_t extension_count = 0;
    result = xrEnumerateInstanceExtensionProperties(nullptr, 0, &extension_count, nullptr);
    if (XR_FAILED(result)) {
        const auto message = xr_error("xrEnumerateInstanceExtensionProperties", result);
        return env->NewStringUTF(message.c_str());
    }
    std::vector<XrExtensionProperties> extensions(extension_count);
    for (auto& extension : extensions) extension.type = XR_TYPE_EXTENSION_PROPERTIES;
    result = xrEnumerateInstanceExtensionProperties(
        nullptr, extension_count, &extension_count, extensions.data());
    if (XR_FAILED(result)) {
        const auto message = xr_error("xrEnumerateInstanceExtensionProperties", result);
        return env->NewStringUTF(message.c_str());
    }

    const char* android_extension = XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME;
    const char* gles_extension = XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME;
    if (!has_extension(extensions, android_extension) ||
        !has_extension(extensions, gles_extension)) {
        return env->NewStringUTF(
            "Quest OpenXR runtime is missing Android instance creation or OpenGL ES support.");
    }

    XrInstanceCreateInfoAndroidKHR android_info{
        XR_TYPE_INSTANCE_CREATE_INFO_ANDROID_KHR
    };
    android_info.applicationVM = vm;
    android_info.applicationActivity = activity;

    XrInstanceCreateInfo create_info{XR_TYPE_INSTANCE_CREATE_INFO};
    create_info.next = &android_info;
    create_info.applicationInfo.applicationName = "AP-CVR Quest Client";
    create_info.applicationInfo.applicationVersion = 1;
    create_info.applicationInfo.engineName = "AP-CVR";
    create_info.applicationInfo.engineVersion = 1;
    create_info.applicationInfo.apiVersion = XR_CURRENT_API_VERSION;
    const char* enabled_extensions[] = {
        XR_KHR_ANDROID_CREATE_INSTANCE_EXTENSION_NAME,
        XR_KHR_OPENGL_ES_ENABLE_EXTENSION_NAME
    };
    create_info.enabledExtensionCount = 2;
    create_info.enabledExtensionNames = enabled_extensions;

    result = xrCreateInstance(&create_info, &g_instance);
    if (XR_FAILED(result)) {
        const auto message = xr_error("xrCreateInstance", result);
        return env->NewStringUTF(message.c_str());
    }

    XrSystemGetInfo system_info{XR_TYPE_SYSTEM_GET_INFO};
    system_info.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XrSystemId system_id = XR_NULL_SYSTEM_ID;
    result = xrGetSystem(g_instance, &system_info, &system_id);
    if (XR_FAILED(result)) {
        xrDestroyInstance(g_instance);
        g_instance = XR_NULL_HANDLE;
        const auto message = xr_error("xrGetSystem(HMD)", result);
        return env->NewStringUTF(message.c_str());
    }

    uint32_t view_count = 0;
    result = xrEnumerateViewConfigurationViews(
        g_instance, system_id, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
        0, &view_count, nullptr);
    if (XR_FAILED(result) || view_count != 2) {
        xrDestroyInstance(g_instance);
        g_instance = XR_NULL_HANDLE;
        return env->NewStringUTF(
            "OpenXR runtime did not expose a two-view primary stereo configuration.");
    }

    std::vector<XrViewConfigurationView> views(view_count);
    for (auto& view : views) view.type = XR_TYPE_VIEW_CONFIGURATION_VIEW;
    result = xrEnumerateViewConfigurationViews(
        g_instance, system_id, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
        view_count, &view_count, views.data());
    if (XR_FAILED(result)) {
        xrDestroyInstance(g_instance);
        g_instance = XR_NULL_HANDLE;
        const auto message = xr_error("xrEnumerateViewConfigurationViews", result);
        return env->NewStringUTF(message.c_str());
    }

    std::ostringstream status;
    status << "OpenXR runtime found; HMD system available; stereo views: "
           << view_count << "; recommended eye size: "
           << views[0].recommendedImageRectWidth << "x"
           << views[0].recommendedImageRectHeight << ". "
           << "Session, swapchains, rendering and controller actions are not started yet.";
    return env->NewStringUTF(status.str().c_str());
}

extern "C" JNIEXPORT void JNICALL
Java_com_androidvrhost_questclient_QuestOpenXrBridge_shutdown(
    JNIEnv* /* env */, jobject /* thiz */) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_instance != XR_NULL_HANDLE) {
        xrDestroyInstance(g_instance);
        g_instance = XR_NULL_HANDLE;
    }
}
