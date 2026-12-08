#include <jni.h>
#include <android/log.h>
#include <EGL/egl.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>

#define XR_USE_PLATFORM_ANDROID
#define XR_USE_GRAPHICS_API_OPENGL_ES
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <atomic>
#include <cstring>
#include <chrono>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {
constexpr char kTag[] = "APCVR-OpenXR";
std::mutex g_mutex;
XrInstance g_instance = XR_NULL_HANDLE;
XrSystemId g_system = XR_NULL_SYSTEM_ID;
std::thread g_render_thread;
std::atomic<bool> g_stop{false};
std::string g_render_status = "OpenXR not initialized";
JavaVM* g_java_vm = nullptr;
jobject g_activity_global = nullptr;

struct ControllerState {
    uint32_t buttons = 0;
    float left_x = 0, left_y = 0, right_x = 0, right_y = 0;
    float left_trigger = 0, right_trigger = 0;
    float head_qx = 0, head_qy = 0, head_qz = 0, head_qw = 1;
    XrPosef head_pose{{0, 0, 0, 1}, {0, 0, 0}};
    XrPosef left_pose{{0, 0, 0, 1}, {0, 0, 0}};
    XrPosef right_pose{{0, 0, 0, 1}, {0, 0, 0}};
};
std::mutex g_input_mutex;
ControllerState g_controller_state;
std::mutex g_video_surface_mutex;
jobject g_video_surface_texture_global = nullptr;
std::atomic<bool> g_actions_active{false};
std::atomic<bool> g_stereo_side_by_side{false};
std::atomic<uint32_t> g_pending_haptics{0};
std::atomic<float> g_haptic_left_amplitude{0};
std::atomic<float> g_haptic_right_amplitude{0};
std::atomic<int64_t> g_haptic_left_duration{0};
std::atomic<int64_t> g_haptic_right_duration{0};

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


struct OpenXrActions {
    XrActionSet set = XR_NULL_HANDLE;
    XrAction pose = XR_NULL_HANDLE;
    XrAction stick = XR_NULL_HANDLE;
    XrAction trigger = XR_NULL_HANDLE;
    XrAction grip = XR_NULL_HANDLE;
    XrAction a = XR_NULL_HANDLE;
    XrAction b = XR_NULL_HANDLE;
    XrAction x = XR_NULL_HANDLE;
    XrAction y = XR_NULL_HANDLE;
    XrAction menu = XR_NULL_HANDLE;
    XrAction thumbstick_click = XR_NULL_HANDLE;
    XrAction haptic = XR_NULL_HANDLE;
    XrSpace left_pose_space = XR_NULL_HANDLE;
    XrSpace right_pose_space = XR_NULL_HANDLE;
    XrPath left_hand = XR_NULL_PATH;
    XrPath right_hand = XR_NULL_PATH;
};

bool create_action(OpenXrActions& actions, XrInstance instance,
                   const char* name, const char* localized,
                   XrActionType type, XrAction* output) {
    XrActionCreateInfo info{XR_TYPE_ACTION_CREATE_INFO};
    std::strncpy(info.actionName, name, XR_MAX_ACTION_NAME_SIZE - 1);
    std::strncpy(info.localizedActionName, localized,
                 XR_MAX_LOCALIZED_ACTION_NAME_SIZE - 1);
    info.actionType = type;
    const XrPath hands[] = {actions.left_hand, actions.right_hand};
    info.countSubactionPaths = 2;
    info.subactionPaths = hands;
    return XR_SUCCEEDED(xrCreateAction(actions.set, &info, output));
}

bool create_openxr_actions(XrInstance instance, XrSession session,
                           OpenXrActions& actions) {
    if (XR_FAILED(xrStringToPath(instance, "/user/hand/left", &actions.left_hand)) ||
        XR_FAILED(xrStringToPath(instance, "/user/hand/right", &actions.right_hand)))
        return false;

    XrActionSetCreateInfo set_info{XR_TYPE_ACTION_SET_CREATE_INFO};
    std::strncpy(set_info.actionSetName, "apcvr_gameplay",
                 XR_MAX_ACTION_SET_NAME_SIZE - 1);
    std::strncpy(set_info.localizedActionSetName, "AP-CVR Gameplay",
                 XR_MAX_LOCALIZED_ACTION_SET_NAME_SIZE - 1);
    set_info.priority = 0;
    if (XR_FAILED(xrCreateActionSet(instance, &set_info, &actions.set))) return false;

    if (!create_action(actions, instance, "hand_pose", "Hand Pose",
                       XR_ACTION_TYPE_POSE_INPUT, &actions.pose) ||
        !create_action(actions, instance, "thumbstick", "Thumbstick",
                       XR_ACTION_TYPE_VECTOR2F_INPUT, &actions.stick) ||
        !create_action(actions, instance, "trigger", "Trigger",
                       XR_ACTION_TYPE_FLOAT_INPUT, &actions.trigger) ||
        !create_action(actions, instance, "grip", "Grip",
                       XR_ACTION_TYPE_FLOAT_INPUT, &actions.grip) ||
        !create_action(actions, instance, "button_a", "Button A",
                       XR_ACTION_TYPE_BOOLEAN_INPUT, &actions.a) ||
        !create_action(actions, instance, "button_b", "Button B",
                       XR_ACTION_TYPE_BOOLEAN_INPUT, &actions.b) ||
        !create_action(actions, instance, "button_x", "Button X",
                       XR_ACTION_TYPE_BOOLEAN_INPUT, &actions.x) ||
        !create_action(actions, instance, "button_y", "Button Y",
                       XR_ACTION_TYPE_BOOLEAN_INPUT, &actions.y) ||
        !create_action(actions, instance, "menu", "Menu",
                       XR_ACTION_TYPE_BOOLEAN_INPUT, &actions.menu) ||
        !create_action(actions, instance, "stick_click", "Thumbstick Click",
                       XR_ACTION_TYPE_BOOLEAN_INPUT, &actions.thumbstick_click) ||
        !create_action(actions, instance, "controller_haptic", "Controller Haptic",
                       XR_ACTION_TYPE_VIBRATION_OUTPUT, &actions.haptic))
        return false;

    XrPath profile = XR_NULL_PATH;
    if (XR_FAILED(xrStringToPath(instance,
            "/interaction_profiles/oculus/touch_controller", &profile))) return false;

    std::vector<XrActionSuggestedBinding> bindings;
    auto add_binding = [&](XrAction action, const char* path) {
        XrPath value = XR_NULL_PATH;
        if (XR_SUCCEEDED(xrStringToPath(instance, path, &value)))
            bindings.push_back({action, value});
    };
    add_binding(actions.pose, "/user/hand/left/input/grip/pose");
    add_binding(actions.pose, "/user/hand/right/input/grip/pose");
    add_binding(actions.stick, "/user/hand/left/input/thumbstick");
    add_binding(actions.stick, "/user/hand/right/input/thumbstick");
    add_binding(actions.trigger, "/user/hand/left/input/trigger/value");
    add_binding(actions.trigger, "/user/hand/right/input/trigger/value");
    add_binding(actions.grip, "/user/hand/left/input/squeeze/value");
    add_binding(actions.grip, "/user/hand/right/input/squeeze/value");
    add_binding(actions.a, "/user/hand/right/input/a/click");
    add_binding(actions.b, "/user/hand/right/input/b/click");
    add_binding(actions.x, "/user/hand/left/input/x/click");
    add_binding(actions.y, "/user/hand/left/input/y/click");
    add_binding(actions.menu, "/user/hand/left/input/menu/click");
    add_binding(actions.thumbstick_click, "/user/hand/left/input/thumbstick/click");
    add_binding(actions.thumbstick_click, "/user/hand/right/input/thumbstick/click");
    add_binding(actions.haptic, "/user/hand/left/output/haptic");
    add_binding(actions.haptic, "/user/hand/right/output/haptic");

    XrInteractionProfileSuggestedBinding suggested{
        XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING
    };
    suggested.interactionProfile = profile;
    suggested.countSuggestedBindings = static_cast<uint32_t>(bindings.size());
    suggested.suggestedBindings = bindings.data();
    if (XR_FAILED(xrSuggestInteractionProfileBindings(instance, &suggested)))
        return false;

    XrSessionActionSetsAttachInfo attach{
        XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO
    };
    attach.countActionSets = 1;
    attach.actionSets = &actions.set;
    if (XR_FAILED(xrAttachSessionActionSets(session, &attach))) return false;

    XrActionSpaceCreateInfo space_info{XR_TYPE_ACTION_SPACE_CREATE_INFO};
    space_info.action = actions.pose;
    space_info.poseInActionSpace.orientation.w = 1.0f;
    space_info.subactionPath = actions.left_hand;
    if (XR_FAILED(xrCreateActionSpace(session, &space_info, &actions.left_pose_space)))
        return false;
    space_info.subactionPath = actions.right_hand;
    if (XR_FAILED(xrCreateActionSpace(session, &space_info, &actions.right_pose_space)))
        return false;
    return true;
}

void destroy_openxr_actions(OpenXrActions& actions) {
    if (actions.left_pose_space) xrDestroySpace(actions.left_pose_space);
    if (actions.right_pose_space) xrDestroySpace(actions.right_pose_space);
    if (actions.set) xrDestroyActionSet(actions.set);
    actions = {};
}

bool get_boolean(XrSession session, XrAction action, XrPath hand) {
    XrActionStateGetInfo get_info{XR_TYPE_ACTION_STATE_GET_INFO};
    get_info.action = action;
    get_info.subactionPath = hand;
    XrActionStateBoolean state{XR_TYPE_ACTION_STATE_BOOLEAN};
    return XR_SUCCEEDED(xrGetActionStateBoolean(session, &get_info, &state)) &&
           state.isActive && state.currentState;
}

float get_float(XrSession session, XrAction action, XrPath hand) {
    XrActionStateGetInfo get_info{XR_TYPE_ACTION_STATE_GET_INFO};
    get_info.action = action;
    get_info.subactionPath = hand;
    XrActionStateFloat state{XR_TYPE_ACTION_STATE_FLOAT};
    return XR_SUCCEEDED(xrGetActionStateFloat(session, &get_info, &state)) &&
           state.isActive ? state.currentState : 0.0f;
}

XrVector2f get_vector2(XrSession session, XrAction action, XrPath hand) {
    XrActionStateGetInfo get_info{XR_TYPE_ACTION_STATE_GET_INFO};
    get_info.action = action;
    get_info.subactionPath = hand;
    XrActionStateVector2f state{XR_TYPE_ACTION_STATE_VECTOR2F};
    if (XR_SUCCEEDED(xrGetActionStateVector2f(session, &get_info, &state)) &&
        state.isActive) return state.currentState;
    return {0.0f, 0.0f};
}

void apply_pending_haptics(XrSession session, const OpenXrActions& actions) {
    const uint32_t pending = g_pending_haptics.exchange(0);
    for (int hand = 0; hand < 2; ++hand) {
        if (!(pending & (1u << hand))) continue;
        const float amplitude = hand == 0 ?
            g_haptic_left_amplitude.load() : g_haptic_right_amplitude.load();
        const int64_t duration = hand == 0 ?
            g_haptic_left_duration.load() : g_haptic_right_duration.load();
        XrHapticVibration vibration{XR_TYPE_HAPTIC_VIBRATION};
        vibration.duration = duration;
        vibration.frequency = XR_FREQUENCY_UNSPECIFIED;
        vibration.amplitude = amplitude;
        XrHapticActionInfo info{XR_TYPE_HAPTIC_ACTION_INFO};
        info.action = actions.haptic;
        info.subactionPath = hand == 0 ? actions.left_hand : actions.right_hand;
        xrApplyHapticFeedback(session, &info,
            reinterpret_cast<const XrHapticBaseHeader*>(&vibration));
    }
}

void sync_controller_state(XrSession session, XrTime display_time,
                           XrSpace base_space, const OpenXrActions& actions,
                           const XrView& head_view) {
    XrActiveActionSet active{actions.set, XR_NULL_PATH};
    XrActionsSyncInfo sync{XR_TYPE_ACTIONS_SYNC_INFO};
    sync.countActiveActionSets = 1;
    sync.activeActionSets = &active;
    xrSyncActions(session, &sync);

    ControllerState state;
    const XrVector2f left = get_vector2(session, actions.stick, actions.left_hand);
    const XrVector2f right = get_vector2(session, actions.stick, actions.right_hand);
    state.left_x = left.x;
    state.left_y = left.y;
    state.right_x = right.x;
    state.right_y = right.y;
    state.left_trigger = get_float(session, actions.trigger, actions.left_hand);
    state.right_trigger = get_float(session, actions.trigger, actions.right_hand);
    if (get_boolean(session, actions.a, actions.right_hand)) state.buttons |= 1u << 0;
    if (get_boolean(session, actions.b, actions.right_hand)) state.buttons |= 1u << 1;
    if (get_boolean(session, actions.x, actions.left_hand)) state.buttons |= 1u << 2;
    if (get_boolean(session, actions.y, actions.left_hand)) state.buttons |= 1u << 3;
    if (get_float(session, actions.grip, actions.left_hand) > 0.5f) state.buttons |= 1u << 4;
    if (get_float(session, actions.grip, actions.right_hand) > 0.5f) state.buttons |= 1u << 5;
    if (get_boolean(session, actions.menu, actions.left_hand)) state.buttons |= 1u << 6;
    if (get_boolean(session, actions.thumbstick_click, actions.left_hand)) state.buttons |= 1u << 7;
    if (get_boolean(session, actions.thumbstick_click, actions.right_hand)) state.buttons |= 1u << 8;

    state.head_qx = head_view.pose.orientation.x;
    state.head_qy = head_view.pose.orientation.y;
    state.head_qz = head_view.pose.orientation.z;
    state.head_qw = head_view.pose.orientation.w;
    state.head_pose = head_view.pose;

    XrSpaceLocation left_location{XR_TYPE_SPACE_LOCATION};
    if (XR_SUCCEEDED(xrLocateSpace(actions.left_pose_space, base_space,
                                   display_time, &left_location)) &&
        (left_location.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) &&
        (left_location.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT))
        state.left_pose = left_location.pose;
    XrSpaceLocation right_location{XR_TYPE_SPACE_LOCATION};
    if (XR_SUCCEEDED(xrLocateSpace(actions.right_pose_space, base_space,
                                   display_time, &right_location)) &&
        (right_location.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) &&
        (right_location.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT))
        state.right_pose = right_location.pose;

    {
        std::lock_guard<std::mutex> lock(g_input_mutex);
        g_controller_state = state;
    }
    apply_pending_haptics(session, actions);
}


GLuint compile_shader(GLenum type, const char* source) {
    GLuint shader = glCreateShader(type);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint compiled = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if (compiled != GL_TRUE) {
        GLint length = 0;
        glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &length);
        std::vector<char> log(static_cast<size_t>(length) + 1);
        glGetShaderInfoLog(shader, length, nullptr, log.data());
        __android_log_print(ANDROID_LOG_ERROR, kTag, "GLES shader compile failed: %s", log.data());
        glDeleteShader(shader);
        return 0;
    }
    return shader;
}

GLuint create_video_program() {
    static const char vertex_source[] = R"(
        #version 300 es
        out vec2 vTexCoord;
        const vec2 positions[4] = vec2[4](
            vec2(-1.0, -1.0), vec2(1.0, -1.0),
            vec2(-1.0,  1.0), vec2(1.0,  1.0));
        const vec2 coordinates[4] = vec2[4](
            vec2(0.0, 1.0), vec2(1.0, 1.0),
            vec2(0.0, 0.0), vec2(1.0, 0.0));
        void main() {
            gl_Position = vec4(positions[gl_VertexID], 0.0, 1.0);
            vTexCoord = coordinates[gl_VertexID];
        }
    )";
    static const char fragment_source[] = R"(
        #version 300 es
        #extension GL_OES_EGL_image_external_essl3 : require
        precision mediump float;
        uniform samplerExternalOES videoTexture;
        uniform mat4 textureTransform;
        uniform float eyeIndex;
        uniform float stereoMode;
        in vec2 vTexCoord;
        out vec4 fragmentColor;
        void main() {
            vec4 transformed = textureTransform * vec4(vTexCoord, 0.0, 1.0);
            float sampleX = stereoMode > 0.5
                ? transformed.x * 0.5 + eyeIndex * 0.5
                : transformed.x;
            fragmentColor = texture(videoTexture, vec2(sampleX, transformed.y));
        }
    )";
    GLuint vertex = compile_shader(GL_VERTEX_SHADER, vertex_source);
    GLuint fragment = compile_shader(GL_FRAGMENT_SHADER, fragment_source);
    if (!vertex || !fragment) {
        if (vertex) glDeleteShader(vertex);
        if (fragment) glDeleteShader(fragment);
        return 0;
    }
    GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, fragment);
    glLinkProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(fragment);
    GLint linked = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &linked);
    if (linked != GL_TRUE) {
        glDeleteProgram(program);
        return 0;
    }
    return program;
}

bool create_decoder_surface(JNIEnv* env, jobject activity,
                            GLuint texture, jobject* surface_texture_global,
                            jobject* surface_global) {
    jclass texture_class = env->FindClass("android/graphics/SurfaceTexture");
    if (!texture_class) return false;
    jmethodID texture_ctor = env->GetMethodID(texture_class, "<init>", "(I)V");
    jmethodID set_size = env->GetMethodID(texture_class, "setDefaultBufferSize", "(II)V");
    if (!texture_ctor || !set_size) {
        env->DeleteLocalRef(texture_class);
        return false;
    }
    jobject texture_object = env->NewObject(texture_class, texture_ctor,
                                             static_cast<jint>(texture));
    if (!texture_object) {
        env->DeleteLocalRef(texture_class);
        return false;
    }
    env->CallVoidMethod(texture_object, set_size, 1920, 1080);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        env->DeleteLocalRef(texture_object);
        env->DeleteLocalRef(texture_class);
        return false;
    }

    jclass surface_class = env->FindClass("android/view/Surface");
    jmethodID surface_ctor = surface_class ?
        env->GetMethodID(surface_class, "<init>", "(Landroid/graphics/SurfaceTexture;)V") : nullptr;
    jobject surface_object = surface_ctor ?
        env->NewObject(surface_class, surface_ctor, texture_object) : nullptr;
    if (!surface_object) {
        if (env->ExceptionCheck()) env->ExceptionClear();
        env->DeleteLocalRef(texture_object);
        if (surface_class) env->DeleteLocalRef(surface_class);
        env->DeleteLocalRef(texture_class);
        return false;
    }

    *surface_texture_global = env->NewGlobalRef(texture_object);
    *surface_global = env->NewGlobalRef(surface_object);
    if (*surface_texture_global) {
        std::lock_guard<std::mutex> lock(g_video_surface_mutex);
        g_video_surface_texture_global = *surface_texture_global;
    }
    jclass activity_class = env->GetObjectClass(activity);
    jmethodID callback = activity_class ? env->GetMethodID(
        activity_class, "onOpenXrVideoSurfaceReady", "(Landroid/view/Surface;)V") : nullptr;
    if (callback) {
        env->CallVoidMethod(activity, callback, surface_object);
        if (env->ExceptionCheck()) env->ExceptionClear();
    } else if (env->ExceptionCheck()) {
        env->ExceptionClear();
    }
    if (activity_class) env->DeleteLocalRef(activity_class);
    env->DeleteLocalRef(surface_object);
    env->DeleteLocalRef(texture_object);
    if (surface_class) env->DeleteLocalRef(surface_class);
    env->DeleteLocalRef(texture_class);
    return *surface_texture_global && *surface_global;
}

void update_video_texture(JNIEnv* env, jobject surface_texture,
                          jmethodID update_method, jmethodID matrix_method,
                          jfloatArray matrix_array, GLfloat* matrix) {
    if (!surface_texture) return;
    env->CallVoidMethod(surface_texture, update_method);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        return;
    }
    env->CallVoidMethod(surface_texture, matrix_method, matrix_array);
    if (env->ExceptionCheck()) {
        env->ExceptionClear();
        return;
    }
    env->GetFloatArrayRegion(matrix_array, 0, 16, matrix);
    if (env->ExceptionCheck()) env->ExceptionClear();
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

void render_loop(XrInstance instance, XrSystemId system_id, JavaVM* vm, jobject activity) {
    PFN_xrGetOpenGLESGraphicsRequirementsKHR get_graphics_requirements = nullptr;
    XrResult requirements_result = xrGetInstanceProcAddr(
        instance, "xrGetOpenGLESGraphicsRequirementsKHR",
        reinterpret_cast<PFN_xrVoidFunction*>(&get_graphics_requirements));
    if (XR_FAILED(requirements_result) || !get_graphics_requirements) {
        set_status("OpenXR runtime does not expose GLES graphics requirements.");
        return;
    }
    XrGraphicsRequirementsOpenGLESKHR graphics_requirements{
        XR_TYPE_GRAPHICS_REQUIREMENTS_OPENGL_ES_KHR
    };
    requirements_result = get_graphics_requirements(
        instance, system_id, &graphics_requirements);
    if (XR_FAILED(requirements_result)) {
        set_status(xr_error("xrGetOpenGLESGraphicsRequirementsKHR", requirements_result));
        return;
    }
    const XrVersion requested_gles = XR_MAKE_VERSION(3, 0, 0);
    if (requested_gles < graphics_requirements.minApiVersionSupported ||
        requested_gles > graphics_requirements.maxApiVersionSupported) {
        set_status("Quest OpenXR runtime does not support the requested GLES 3.0 context.");
        return;
    }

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

    if (!eglBindAPI(EGL_OPENGL_ES_API)) {
        set_status("Could not bind the EGL OpenGL ES API.");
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

    OpenXrActions actions;
    const bool actions_ready = create_openxr_actions(instance, session, actions);
    if (!actions_ready) {
        destroy_openxr_actions(actions);
        g_actions_active.store(false);
        set_status("OpenXR stereo session is active, but Touch controller action setup failed.");
    }

    if (actions_ready) g_actions_active.store(true);

    std::vector<XrView> views(view_count);
    for (auto& view : views) view.type = XR_TYPE_VIEW;
    std::vector<XrCompositionLayerProjectionView> projection_views(view_count);
    for (auto& view : projection_views)
        view.type = XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW;


    JNIEnv* jni_env = nullptr;
    bool attached_to_vm = false;
    jobject video_texture_global = nullptr;
    jobject video_surface_global = nullptr;
    jfloatArray texture_matrix_array = nullptr;
    jmethodID update_tex_image = nullptr;
    jmethodID get_transform_matrix = nullptr;
    GLfloat texture_matrix[16] = {
        1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1
    };
    GLuint video_texture = 0;
    GLuint video_program = 0;
    GLuint video_vao = 0;
    bool video_surface_ready = false;

    if (vm->GetEnv(reinterpret_cast<void**>(&jni_env), JNI_VERSION_1_6) != JNI_OK) {
        if (vm->AttachCurrentThread(&jni_env, nullptr) == JNI_OK)
            attached_to_vm = true;
    }
    if (jni_env) {
        glGenTextures(1, &video_texture);
        glBindTexture(GL_TEXTURE_EXTERNAL_OES, video_texture);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_EXTERNAL_OES, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        video_surface_ready = create_decoder_surface(
            jni_env, activity, video_texture,
            &video_texture_global, &video_surface_global);
        if (video_surface_ready) {
            jclass texture_class = jni_env->GetObjectClass(video_texture_global);
            update_tex_image = jni_env->GetMethodID(texture_class, "updateTexImage", "()V");
            get_transform_matrix = jni_env->GetMethodID(
                texture_class, "getTransformMatrix", "([F)V");
            texture_matrix_array = jni_env->NewFloatArray(16);
            jni_env->DeleteLocalRef(texture_class);
            if (!update_tex_image || !get_transform_matrix || !texture_matrix_array) {
                if (jni_env->ExceptionCheck()) jni_env->ExceptionClear();
                video_surface_ready = false;
            }
        }
    }

    video_program = create_video_program();
    glGenVertexArrays(1, &video_vao);
    glBindVertexArray(video_vao);

    GLuint framebuffer = 0;
    glGenFramebuffers(1, &framebuffer);
    bool session_running = false;
    bool session_begun = false;
    bool exit_requested = false;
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
                if (changed->state == XR_SESSION_STATE_READY && !session_begun) {
                    XrSessionBeginInfo begin_info{XR_TYPE_SESSION_BEGIN_INFO};
                    begin_info.primaryViewConfigurationType =
                        XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                    if (XR_SUCCEEDED(xrBeginSession(session, &begin_info))) {
                        session_begun = true;
                        session_running = true;
                    }
                } else if (changed->state == XR_SESSION_STATE_STOPPING && session_begun) {
                    xrEndSession(session);
                    session_begun = false;
                    session_running = false;
                    if (g_stop.load()) exit_requested = true;
                } else if (changed->state == XR_SESSION_STATE_EXITING ||
                           changed->state == XR_SESSION_STATE_LOSS_PENDING) {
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
        if (actions_ready && XR_SUCCEEDED(result) && located_count == view_count) {
            // OpenXR reports one pose per eye. Use their midpoint for the
            // headset center instead of leaking the left-eye IPD offset.
            XrView head_view = views[0];
            head_view.pose.position.x =
                0.5f * (views[0].pose.position.x + views[1].pose.position.x);
            head_view.pose.position.y =
                0.5f * (views[0].pose.position.y + views[1].pose.position.y);
            head_view.pose.position.z =
                0.5f * (views[0].pose.position.z + views[1].pose.position.z);
            sync_controller_state(session, frame_state.predictedDisplayTime,
                                  local_space, actions, head_view);
        }

        XrCompositionLayerProjection projection_layer{
            XR_TYPE_COMPOSITION_LAYER_PROJECTION
        };
        projection_layer.space = local_space;
        bool rendered = XR_SUCCEEDED(result) && located_count == view_count &&
            (view_state.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT) != 0 &&
            (view_state.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT) != 0;

        if (video_surface_ready && jni_env) {
            update_video_texture(jni_env, video_texture_global, update_tex_image,
                                 get_transform_matrix, texture_matrix_array, texture_matrix);
        }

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
                if (video_surface_ready && video_program && video_texture) {
                    glUseProgram(video_program);
                    glActiveTexture(GL_TEXTURE0);
                    glBindTexture(GL_TEXTURE_EXTERNAL_OES, video_texture);
                    const GLint sampler = glGetUniformLocation(video_program, "videoTexture");
                    const GLint transform = glGetUniformLocation(video_program, "textureTransform");
                    const GLint eye_uniform = glGetUniformLocation(video_program, "eyeIndex");
                    const GLint stereo_uniform = glGetUniformLocation(video_program, "stereoMode");
                    glUniform1i(sampler, 0);
                    glUniformMatrix4fv(transform, 1, GL_FALSE, texture_matrix);
                    glUniform1f(eye_uniform, static_cast<GLfloat>(eye));
                    glUniform1f(stereo_uniform, g_stereo_side_by_side.load() ? 1.0f : 0.0f);
                    glBindVertexArray(video_vao);
                    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
                    glBindVertexArray(0);
                    glUseProgram(0);
                }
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
    if (video_program) glDeleteProgram(video_program);
    if (video_vao) glDeleteVertexArrays(1, &video_vao);
    if (jni_env) {
        if (video_surface_global) {
            jclass surface_class = jni_env->GetObjectClass(video_surface_global);
            jmethodID release = jni_env->GetMethodID(surface_class, "release", "()V");
            if (release) jni_env->CallVoidMethod(video_surface_global, release);
            if (jni_env->ExceptionCheck()) jni_env->ExceptionClear();
            jni_env->DeleteLocalRef(surface_class);
            jni_env->DeleteGlobalRef(video_surface_global);
        }
        if (video_texture_global) {
            {
                std::lock_guard<std::mutex> lock(g_video_surface_mutex);
                if (g_video_surface_texture_global == video_texture_global)
                    g_video_surface_texture_global = nullptr;
            }
            jclass texture_class = jni_env->GetObjectClass(video_texture_global);
            jmethodID release = jni_env->GetMethodID(texture_class, "release", "()V");
            if (release) jni_env->CallVoidMethod(video_texture_global, release);
            if (jni_env->ExceptionCheck()) jni_env->ExceptionClear();
            jni_env->DeleteLocalRef(texture_class);
            jni_env->DeleteGlobalRef(video_texture_global);
        }
        if (texture_matrix_array) jni_env->DeleteLocalRef(texture_matrix_array);
    }
    if (video_texture) glDeleteTextures(1, &video_texture);
    if (attached_to_vm) vm->DetachCurrentThread();
    if (actions_ready) { g_actions_active.store(false); destroy_openxr_actions(actions); }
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
    g_pending_haptics.store(0);
    g_actions_active.store(false);
    g_render_status = "OpenXR HMD runtime found. Starting stereo session and per-eye swapchains.";
    g_java_vm = vm;
    g_activity_global = env->NewGlobalRef(activity);
    if (!g_activity_global) {
        xrDestroyInstance(g_instance);
        g_instance = XR_NULL_HANDLE;
        g_system = XR_NULL_SYSTEM_ID;
        g_java_vm = nullptr;
        return env->NewStringUTF("Could not retain Quest Activity for the OpenXR render thread.");
    }
    g_render_thread = std::thread(render_loop, g_instance, g_system, g_java_vm, g_activity_global);
    return env->NewStringUTF(g_render_status.c_str());
}


extern "C" JNIEXPORT jboolean JNICALL
Java_com_androidvrhost_questclient_QuestOpenXrBridge_nativeSetVideoSurfaceSize(
    JNIEnv* env, jobject /* thiz */, jint width, jint height) {
    if (width <= 0 || height <= 0 || width > 4096 || height > 4096)
        return JNI_FALSE;
    jobject texture = nullptr;
    {
        std::lock_guard<std::mutex> lock(g_video_surface_mutex);
        if (g_video_surface_texture_global)
            texture = env->NewLocalRef(g_video_surface_texture_global);
    }
    if (!texture) return JNI_FALSE;
    jclass texture_class = env->GetObjectClass(texture);
    jmethodID set_size = texture_class ? env->GetMethodID(
        texture_class, "setDefaultBufferSize", "(II)V") : nullptr;
    if (set_size) env->CallVoidMethod(texture, set_size, width, height);
    const bool ok = set_size && !env->ExceptionCheck();
    if (env->ExceptionCheck()) env->ExceptionClear();
    if (texture_class) env->DeleteLocalRef(texture_class);
    env->DeleteLocalRef(texture);
    return ok ? JNI_TRUE : JNI_FALSE;
}

extern "C" JNIEXPORT void JNICALL
Java_com_androidvrhost_questclient_QuestOpenXrBridge_nativeSetStereoSideBySide(
    JNIEnv* /* env */, jobject /* thiz */, jboolean enabled) {
    g_stereo_side_by_side.store(enabled == JNI_TRUE);
}

extern "C" JNIEXPORT jfloatArray JNICALL
Java_com_androidvrhost_questclient_QuestOpenXrBridge_nativePollControllerState(
    JNIEnv* env, jobject /* thiz */) {
    ControllerState state;
    {
        std::lock_guard<std::mutex> lock(g_input_mutex);
        state = g_controller_state;
    }
    const jfloat values[] = {
        static_cast<jfloat>(state.buttons),
        state.left_x, state.left_y, state.right_x, state.right_y,
        state.left_trigger, state.right_trigger,
        state.head_qx, state.head_qy, state.head_qz, state.head_qw,
        state.head_pose.position.x, state.head_pose.position.y, state.head_pose.position.z,
        state.left_pose.position.x, state.left_pose.position.y, state.left_pose.position.z,
        state.left_pose.orientation.x, state.left_pose.orientation.y,
        state.left_pose.orientation.z, state.left_pose.orientation.w,
        state.right_pose.position.x, state.right_pose.position.y, state.right_pose.position.z,
        state.right_pose.orientation.x, state.right_pose.orientation.y,
        state.right_pose.orientation.z, state.right_pose.orientation.w
    };
    jfloatArray result = env->NewFloatArray(28);
    if (result) env->SetFloatArrayRegion(result, 0, 28, values);
    return result;
}

extern "C" JNIEXPORT jboolean JNICALL
Java_com_androidvrhost_questclient_QuestOpenXrBridge_nativeQueueHaptic(
    JNIEnv* /* env */, jobject /* thiz */, jint controller,
    jfloat amplitude, jlong duration_ms) {
    if (!g_actions_active.load() || controller < 0 || controller > 1)
        return JNI_FALSE;
    const float bounded_amplitude = amplitude < 0.0f ? 0.0f :
                                    amplitude > 1.0f ? 1.0f : amplitude;
    const int64_t bounded_duration = duration_ms < 1 ? 1 :
                                     duration_ms > 1000 ? 1000 : duration_ms;
    if (controller == 0) {
        g_haptic_left_amplitude.store(bounded_amplitude);
        g_haptic_left_duration.store(bounded_duration * 1000000LL);
    } else {
        g_haptic_right_amplitude.store(bounded_amplitude);
        g_haptic_right_duration.store(bounded_duration * 1000000LL);
    }
    g_pending_haptics.fetch_or(1u << controller);
    return JNI_TRUE;
}

extern "C" JNIEXPORT void JNICALL
Java_com_androidvrhost_questclient_QuestOpenXrBridge_nativeShutdown(
    JNIEnv* env, jobject /* thiz */) {
    g_stop.store(true);
    if (g_render_thread.joinable()) g_render_thread.join();
    std::lock_guard<std::mutex> lock(g_mutex);
    if (g_activity_global) {
        env->DeleteGlobalRef(g_activity_global);
        g_activity_global = nullptr;
    }
    g_java_vm = nullptr;
    if (g_instance != XR_NULL_HANDLE) {
        xrDestroyInstance(g_instance);
        g_instance = XR_NULL_HANDLE;
        g_system = XR_NULL_SYSTEM_ID;
    }
    g_render_status = "OpenXR stopped.";
}
