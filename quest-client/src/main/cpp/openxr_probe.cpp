#include <jni.h>
#include <android/log.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>

#define XR_USE_PLATFORM_ANDROID
#define XR_USE_GRAPHICS_API_OPENGL_ES
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <atomic>
#include <chrono>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {
constexpr char kTag[] = "APCVR-OpenXR";
std::mutex g_mutex;
XrInstance g_instance = XR_NULL_HANDLE;
XrSystemId g_system = XR_NULL_SYSTEM_ID;
std::thread g_render_thread;
std::atomic<bool> g_stop{false};
std::string g_render_status = "OpenXR not initialized";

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

struct EyeSwapchain {
    XrSwapchain handle = XR_NULL_HANDLE;
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<XrSwapchainImageOpenGLESKHR> images;
};

void set_status(const std::string& value) {
    std::lock_guard<std::mutex> lock(g_mutex);
    g_render_status = value;
    __android_log_print(ANDROID_LOG_INFO, kTag, "%s", value.c_str());
}

void destroy_xr_session(XrSession session, XrSpace space,
                        std::vector<EyeSwapchain>& swapchains) {
    for (auto& swapchain : swapchains) {
        if (swapchain.handle != XR_NULL_HANDLE) xrDestroySwapchain(swapchain.handle);
    }
    swapchains.clear();
    if (space != XR_NULL_HANDLE) xrDestroySpace(space);
    if (session != XR_NULL_HANDLE) xrDestroySession(session);
}

void render_loop(XrInstance instance, XrSystemId system_id) {
    EGLDisplay display = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    EGLContext context = EGL_NO_CONTEXT;
    EGLSurface pbuffer = EGL_NO_SURFACE;
    XrSession session = XR_NULL_HANDLE;
    XrSpace local_space = XR_NULL_HANDLE;
    std::vector<EyeSwapchain> swapchains;

    if (display == EGL_NO_DISPLAY || !eglInitialize(display, nullptr, nullptr)) {
        set_status("OpenXR instance found, but EGL display initialization failed.");
        return;
    }

    const EGLint config_attributes[] = {
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT,
        EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_NONE
    };
    EGLConfig config = nullptr;
    EGLint config_count = 0;
    if (!eglChooseConfig(display, config_attributes, &config, 1, &config_count) ||
        config_count == 0) {
        set_status("OpenXR instance found, but no EGL ES3 pbuffer configuration is available.");
        eglTerminate(display);
        return;
    }

    const EGLint context_attributes[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
    context = eglCreateContext(display, config, EGL_NO_CONTEXT, context_attributes);
    const EGLint pbuffer_attributes[] = {EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE};
    pbuffer = eglCreatePbufferSurface(display, config, pbuffer_attributes);
    if (context == EGL_NO_CONTEXT || pbuffer == EGL_NO_SURFACE ||
        !eglMakeCurrent(display, pbuffer, pbuffer, context)) {
        set_status("OpenXR instance found, but EGL ES3 context creation failed.");
        if (pbuffer != EGL_NO_SURFACE) eglDestroySurface(display, pbuffer);
        if (context != EGL_NO_CONTEXT) eglDestroyContext(display, context);
        eglTerminate(display);
        return;
    }

    XrGraphicsBindingOpenGLESAndroidKHR graphics_binding{
        XR_TYPE_GRAPHICS_BINDING_OPENGL_ES_ANDROID_KHR
    };
    graphics_binding.display = display;
    graphics_binding.config = config;
    graphics_binding.context = context;

    XrSessionCreateInfo session_info{XR_TYPE_SESSION_CREATE_INFO};
    session_info.next = &graphics_binding;
    session_info.systemId = system_id;
    XrResult result = xrCreateSession(instance, &session_info, &session);
    if (XR_FAILED(result)) {
        set_status(xr_error("xrCreateSession", result));
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroySurface(display, pbuffer);
        eglDestroyContext(display, context);
        eglTerminate(display);
        return;
    }

    XrReferenceSpaceCreateInfo space_info{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    space_info.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    space_info.poseInReferenceSpace.orientation.w = 1.0f;
    result = xrCreateReferenceSpace(session, &space_info, &local_space);
    if (XR_FAILED(result)) {
        set_status(xr_error("xrCreateReferenceSpace", result));
        destroy_xr_session(session, local_space, swapchains);
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroySurface(display, pbuffer);
        eglDestroyContext(display, context);
        eglTerminate(display);
        return;
    }

    uint32_t view_count = 0;
    result = xrEnumerateViewConfigurationViews(
        instance, system_id, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
        0, &view_count, nullptr);
    if (XR_FAILED(result) || view_count != 2) {
        set_status("OpenXR session created, but the runtime did not expose two stereo views.");
        destroy_xr_session(session, local_space, swapchains);
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroySurface(display, pbuffer);
        eglDestroyContext(display, context);
        eglTerminate(display);
        return;
    }

    std::vector<XrViewConfigurationView> view_configs(view_count);
    for (auto& view : view_configs) view.type = XR_TYPE_VIEW_CONFIGURATION_VIEW;
    result = xrEnumerateViewConfigurationViews(
        instance, system_id, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
        view_count, &view_count, view_configs.data());
    if (XR_FAILED(result)) {
        set_status(xr_error("xrEnumerateViewConfigurationViews", result));
        destroy_xr_session(session, local_space, swapchains);
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroySurface(display, pbuffer);
        eglDestroyContext(display, context);
        eglTerminate(display);
        return;
    }

    uint32_t format_count = 0;
    result = xrEnumerateSwapchainFormats(session, 0, &format_count, nullptr);
    if (XR_FAILED(result) || format_count == 0) {
        set_status("OpenXR session created, but no swapchain formats are available.");
        destroy_xr_session(session, local_space, swapchains);
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroySurface(display, pbuffer);
        eglDestroyContext(display, context);
        eglTerminate(display);
        return;
    }
    std::vector<int64_t> formats(format_count);
    result = xrEnumerateSwapchainFormats(session, format_count, &format_count, formats.data());
    if (XR_FAILED(result)) {
        set_status(xr_error("xrEnumerateSwapchainFormats", result));
        destroy_xr_session(session, local_space, swapchains);
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroySurface(display, pbuffer);
        eglDestroyContext(display, context);
        eglTerminate(display);
        return;
    }
    int64_t color_format = 0;
    for (int64_t format : formats) {
        if (format == GL_RGBA8) { color_format = format; break; }
    }
    if (color_format == 0) {
        set_status("OpenXR runtime does not expose the required GLES RGBA8 swapchain format.");
        destroy_xr_session(session, local_space, swapchains);
        eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
        eglDestroySurface(display, pbuffer);
        eglDestroyContext(display, context);
        eglTerminate(display);
        return;
    }

    for (uint32_t eye = 0; eye < view_count; ++eye) {
        EyeSwapchain eye_swapchain;
        eye_swapchain.width = view_configs[eye].recommendedImageRectWidth;
        eye_swapchain.height = view_configs[eye].recommendedImageRectHeight;
        XrSwapchainCreateInfo swapchain_info{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        swapchain_info.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
        swapchain_info.format = color_format;
        swapchain_info.sampleCount = view_configs[eye].recommendedSwapchainSampleCount;
        swapchain_info.width = eye_swapchain.width;
        swapchain_info.height = eye_swapchain.height;
        swapchain_info.faceCount = 1;
        swapchain_info.arraySize = 1;
        swapchain_info.mipCount = 1;
        result = xrCreateSwapchain(session, &swapchain_info, &eye_swapchain.handle);
        if (XR_FAILED(result)) {
            set_status(xr_error("xrCreateSwapchain", result));
            destroy_xr_session(session, local_space, swapchains);
            eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            eglDestroySurface(display, pbuffer);
            eglDestroyContext(display, context);
            eglTerminate(display);
            return;
        }
        uint32_t image_count = 0;
        result = xrEnumerateSwapchainImages(
            eye_swapchain.handle, 0, &image_count, nullptr);
        if (XR_FAILED(result) || image_count == 0) {
            swapchains.push_back(std::move(eye_swapchain));
            set_status("OpenXR eye swapchain has no images.");
            destroy_xr_session(session, local_space, swapchains);
            eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            eglDestroySurface(display, pbuffer);
            eglDestroyContext(display, context);
            eglTerminate(display);
            return;
        }
        eye_swapchain.images.resize(image_count);
        for (auto& image : eye_swapchain.images)
            image.type = XR_TYPE_SWAPCHAIN_IMAGE_OPENGL_ES_KHR;
        result = xrEnumerateSwapchainImages(
            eye_swapchain.handle, image_count, &image_count,
            reinterpret_cast<XrSwapchainImageBaseHeader*>(eye_swapchain.images.data()));
        swapchains.push_back(std::move(eye_swapchain));
        if (XR_FAILED(result)) {
            set_status(xr_error("xrEnumerateSwapchainImages", result));
            destroy_xr_session(session, local_space, swapchains);
            eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            eglDestroySurface(display, pbuffer);
            eglDestroyContext(display, context);
            eglTerminate(display);
            return;
        }
    }

    std::vector<XrView> views(view_count);
    for (auto& view : views) view.type = XR_TYPE_VIEW;
    std::vector<XrCompositionLayerProjectionView> projection_views(view_count);
    for (auto& view : projection_views)
        view.type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW;

    GLuint framebuffer = 0;
    glGenFramebuffers(1, &framebuffer);
    bool session_running = false;
    bool session_begun = false;
    bool exit_requested = false;
    XrSessionState session_state = XR_SESSION_STATE_UNKNOWN;
    set_status("OpenXR stereo session and per-eye swapchains created; waiting for headset focus.");

    while (true) {
        if (g_stop.load() && session_running && !exit_requested) {
            xrRequestExitSession(session);
            exit_requested = true;
        }
        if (g_stop.load() && !session_running) break;
        XrEventDataBuffer event{XR_TYPE_EVENT_DATA_BUFFER};
        while (xrPollEvent(instance, &event) == XR_SUCCESS) {
            if (event.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
                const auto* changed =
                    reinterpret_cast<const XrEventDataSessionStateChanged*>(&event);
                session_state = changed->state;
                if (session_state == XR_SESSION_STATE_READY && !session_begun) {
                    XrSessionBeginInfo begin_info{XR_TYPE_SESSION_BEGIN_INFO};
                    begin_info.primaryViewConfigurationType =
                        XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                    if (XR_SUCCEEDED(xrBeginSession(session, &begin_info))) {
                        session_begun = true;
                        session_running = true;
                    }
                } else if (session_state == XR_SESSION_STATE_STOPPING && session_begun) {
                    xrEndSession(session);
                    session_begun = false;
                    session_running = false;
                    if (g_stop.load()) exit_requested = true;
                } else if (session_state == XR_SESSION_STATE_EXITING ||
                           session_state == XR_SESSION_STATE_LOSS_PENDING) {
                    g_stop.store(true);
                    session_running = false;
                }
            }
            event = {XR_TYPE_EVENT_DATA_BUFFER};
        }

        if (!session_running) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
            continue;
        }

        XrFrameWaitInfo wait_info{XR_TYPE_FRAME_WAIT_INFO};
        XrFrameState frame_state{XR_TYPE_FRAME_STATE};
        result = xrWaitFrame(session, &wait_info, &frame_state);
        if (XR_FAILED(result)) break;
        XrFrameBeginInfo begin_frame{XR_TYPE_FRAME_BEGIN_INFO};
        result = xrBeginFrame(session, &begin_frame);
        if (XR_FAILED(result)) break;

        XrViewState view_state{XR_TYPE_VIEW_STATE};
        XrViewLocateInfo locate_info{XR_TYPE_VIEW_LOCATE_INFO};
        locate_info.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
        locate_info.displayTime = frame_state.predictedDisplayTime;
        locate_info.space = local_space;
        uint32_t located_count = 0;
        result = xrLocateViews(session, &locate_info, &view_state,
                               view_count, &located_count, views.data());

        XrCompositionLayerProjection projection_layer{
            XR_TYPE_COMPOSITION_LAYER_PROJECTION
        };
        projection_layer.space = local_space;
        bool rendered = XR_SUCCEEDED(result) && located_count == view_count &&
            (view_state.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT) != 0;

        if (rendered) {
            for (uint32_t eye = 0; eye < view_count; ++eye) {
                auto& swapchain = swapchains[eye];
                XrSwapchainImageAcquireInfo acquire_info{
                    XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO
                };
                uint32_t image_index = 0;
                result = xrAcquireSwapchainImage(
                    swapchain.handle, &acquire_info, &image_index);
                if (XR_FAILED(result)) { rendered = false; break; }
                XrSwapchainImageWaitInfo image_wait{
                    XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO
                };
                image_wait.timeout = XR_INFINITE_DURATION;
                result = xrWaitSwapchainImage(swapchain.handle, &image_wait);
                if (XR_FAILED(result)) {
                    XrSwapchainImageReleaseInfo release_info{
                        XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO
                    };
                    xrReleaseSwapchainImage(swapchain.handle, &release_info);
                    rendered = false;
                    break;
                }

                glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
                glFramebufferTexture2D(
                    GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                    swapchain.images[image_index].image, 0);
                glViewport(0, 0, swapchain.width, swapchain.height);
                glClearColor(0.015f, 0.02f, 0.03f, 1.0f);
                glClear(GL_COLOR_BUFFER_BIT);
                glBindFramebuffer(GL_FRAMEBUFFER, 0);

                XrSwapchainImageReleaseInfo release_info{
                    XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO
                };
                result = xrReleaseSwapchainImage(swapchain.handle, &release_info);
                if (XR_FAILED(result)) { rendered = false; break; }

                projection_views[eye].pose = views[eye].pose;
                projection_views[eye].fov = views[eye].fov;
                projection_views[eye].subImage.swapchain = swapchain.handle;
                projection_views[eye].subImage.imageRect.offset = {0, 0};
                projection_views[eye].subImage.imageRect.extent = {
                    static_cast<int32_t>(swapchain.width),
                    static_cast<int32_t>(swapchain.height)
                };
                projection_views[eye].subImage.imageArrayIndex = 0;
            }
        }

        XrCompositionLayerBaseHeader* layers[] = {
            reinterpret_cast<XrCompositionLayerBaseHeader*>(&projection_layer)
        };
        XrFrameEndInfo end_info{XR_TYPE_FRAME_END_INFO};
        end_info.displayTime = frame_state.predictedDisplayTime;
        end_info.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        if (rendered) {
            projection_layer.viewCount = view_count;
            projection_layer.views = projection_views.data();
            end_info.layerCount = 1;
            end_info.layers = layers;
        }
        xrEndFrame(session, &end_info);
    }

    glDeleteFramebuffers(1, &framebuffer);
    destroy_xr_session(session, local_space, swapchains);
    eglMakeCurrent(display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroySurface(display, pbuffer);
    eglDestroyContext(display, context);
    eglTerminate(display);
    set_status("OpenXR stereo session stopped.");
}
}

extern "C" JNIEXPORT jstring JNICALL
Java_com_androidvrhost_questclient_QuestOpenXrBridge_nativeInitialize(
    JNIEnv* env, jobject /* thiz */, jobject activity) {
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_instance != XR_NULL_HANDLE) {
        return env->NewStringUTF(g_render_status.c_str());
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

    XrLoaderInitInfoAndroidKHR loader_info{XR_TYPE_LOADER_INIT_INFO_ANDROID_KHR};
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
    result = xrGetSystem(g_instance, &system_info, &g_system);
    if (XR_FAILED(result)) {
        xrDestroyInstance(g_instance);
        g_instance = XR_NULL_HANDLE;
        const auto message = xr_error("xrGetSystem(HMD)", result);
        return env->NewStringUTF(message.c_str());
    }

    g_stop.store(false);
    g_render_status = "OpenXR HMD runtime found. Starting stereo session and per-eye swapchains.";
    g_render_thread = std::thread(render_loop, g_instance, g_system);
    return env->NewStringUTF(g_render_status.c_str());
}

extern "C" JNIEXPORT void JNICALL
Java_com_androidvrhost_questclient_QuestOpenXrBridge_nativeShutdown(
    JNIEnv* /* env */, jobject /* thiz */) {
    g_stop.store(true);
    if (g_render_thread.joinable()) g_render_thread.join();
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_instance != XR_NULL_HANDLE) {
        xrDestroyInstance(g_instance);
        g_instance = XR_NULL_HANDLE;
        g_system = XR_NULL_SYSTEM_ID;
    }
    g_render_status = "OpenXR stopped.";
}
