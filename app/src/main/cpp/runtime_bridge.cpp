#include <jni.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <android/log.h>
#include "gpu_broker_ipc.h"
#include "gpu_broker_client.h"

#include <cerrno>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <cstdlib>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <new>
#include <spawn.h>
#include <string>
#include <thread>
#include <vector>

#include <signal.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/mman.h>
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace {
constexpr char kTag[] = "APCVRRuntime";
constexpr int kLaunchInProgress = -EINPROGRESS;

std::mutex g_state_mutex;
std::condition_variable g_state_changed;
pid_t g_game_pid = -1;
int g_last_exit_code = -1;
std::string g_last_error = "No game has been launched";
std::string g_app_native_library_dir;
std::thread g_wait_thread;

struct QuestSharedState {
    uint32_t sequence;
    float values[29];
};

constexpr uint32_t kOpenXrFrameMagic = 0x41504358; /* APCX */
constexpr size_t kOpenXrFrameHeaderBytes = 40;
constexpr size_t kOpenXrFrameMaxBytes = 32u * 1024u * 1024u;

struct OpenXrFrameHeader {
    uint32_t sequence;
    uint32_t magic;
    uint32_t width;
    uint32_t height;
    uint32_t byte_count;
    uint32_t reserved0;
    uint64_t frame_id;
    uint64_t reserved1;
};
static_assert(sizeof(OpenXrFrameHeader) == kOpenXrFrameHeaderBytes,
              "OpenXR frame IPC header layout changed");

struct OpenXrFrameReader {
    int fd = -1;
    size_t mapped_size = 0;
    const uint8_t* mapping = nullptr;
    uint64_t last_frame_id = 0;
};

std::mutex g_quest_input_mutex;
float g_quest_input_state[29] = {};
QuestSharedState* g_quest_shared_state = nullptr;
int g_quest_shared_state_fd = -1;
std::string g_quest_shared_state_path;

std::mutex g_quest_endpoint_mutex;
int g_quest_haptic_socket = -1;
sockaddr_in g_quest_haptic_target{};
std::string g_quest_haptic_host;
int g_quest_haptic_port = 0;


class UtfChars {
public:
    UtfChars(JNIEnv* env, jstring value) : env_(env), value_(value) {
        if (value_) chars_ = env_->GetStringUTFChars(value_, nullptr);
    }
    ~UtfChars() {
        if (chars_) env_->ReleaseStringUTFChars(value_, chars_);
    }
    const char* get() const { return chars_; }
private:
    JNIEnv* env_;
    jstring value_;
    const char* chars_ = nullptr;
};

std::string join_path(const std::string& root, const char* child) {
    return root + "/" + child;
}

int ensure_gpu_broker_server(const std::string& socket_path) {
    const int started = apcvr_gpu_broker_server_start(socket_path.c_str());
    if (started != -EADDRINUSE) return started;
    ApcvrGpuBrokerClient* existing =
        apcvr_gpu_broker_connect(socket_path.c_str());
    if (!existing) return -ECONNREFUSED;
    apcvr_gpu_broker_disconnect(existing);
    return 0;
}



std::string app_home_directory(const std::string& runtime) {
    const std::string parent = std::filesystem::path(runtime).parent_path().string();
    return parent.empty() ? runtime : parent;
}

bool prepare_quest_shared_state(const std::string& path) {
    std::lock_guard<std::mutex> lock(g_quest_input_mutex);
    if (g_quest_shared_state && g_quest_shared_state_path == path) return true;

    if (g_quest_shared_state) {
        munmap(g_quest_shared_state, sizeof(QuestSharedState));
        g_quest_shared_state = nullptr;
    }
    if (g_quest_shared_state_fd >= 0) {
        close(g_quest_shared_state_fd);
        g_quest_shared_state_fd = -1;
    }

    const int fd = open(path.c_str(), O_CREAT | O_RDWR | O_CLOEXEC, 0600);
    if (fd < 0) return false;
    if (ftruncate(fd, sizeof(QuestSharedState)) != 0) {
        close(fd);
        return false;
    }
    void* mapping = mmap(nullptr, sizeof(QuestSharedState),
                         PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mapping == MAP_FAILED) {
        close(fd);
        return false;
    }

    g_quest_shared_state_fd = fd;
    g_quest_shared_state = static_cast<QuestSharedState*>(mapping);
    g_quest_shared_state_path = path;
    std::memset(g_quest_shared_state, 0, sizeof(QuestSharedState));
    __atomic_store_n(&g_quest_shared_state->sequence, 1u, __ATOMIC_RELEASE);
    std::memcpy(g_quest_shared_state->values, g_quest_input_state,
                sizeof(g_quest_input_state));
    __atomic_store_n(&g_quest_shared_state->sequence, 2u, __ATOMIC_RELEASE);
    return true;
}

std::vector<std::string> make_environment(
    const std::string& runtime,
    const std::string& prefix,
    const std::string& quest_state_path,
    const std::string& haptic_host,
    int haptic_port,
    const std::string& gpu_broker_socket = "",
    const std::string& frame_path = "") {
    const std::string bin = join_path(runtime, "bin");
    const std::string lib = join_path(runtime, "lib");
    const std::string unix_lib = join_path(lib, "wine/aarch64-unix");
    const std::string windows_lib = join_path(lib, "wine/aarch64-windows");
    const std::string home = app_home_directory(runtime);
    const std::string temp = join_path(home, "tmp");

    const std::string path = bin + ":/system/bin:/system/xbin";
    // Keep Android's inherited native-library search path. wineserver and
    // Wine helper processes may depend on JNI/NDK libraries shipped in the APK.
    const char* inherited_library_path = std::getenv("LD_LIBRARY_PATH");
    std::string library_path = lib + ":" + unix_lib + ":" + windows_lib;
    if (!g_app_native_library_dir.empty()) {
        library_path += ":" + g_app_native_library_dir;
    }
    if (inherited_library_path && inherited_library_path[0] != '\0') {
        library_path += ":";
        library_path += inherited_library_path;
    }
    const std::string dll_path = unix_lib + ":" + windows_lib + ":" +
                                 join_path(lib, "wine");

    const char* replaced[] = {
        "PATH", "LD_LIBRARY_PATH", "WINEPREFIX", "WINEARCH", "WINEDEBUG",
        "WINELOADER", "WINESERVER", "WINEDLLPATH", "HOME", "TMPDIR",
        "APCVR_QUEST_STATE_FILE", "APCVR_QUEST_HAPTIC_HOST",
        "APCVR_QUEST_HAPTIC_PORT", "APCVR_GPU_BROKER_SOCKET", "APCVR_QUEST_FRAME_FILE"
    };
    auto is_replaced = [&](const char* entry) {
        const char* equal = std::strchr(entry, '=');
        if (!equal) return false;
        const std::string key(entry, static_cast<size_t>(equal - entry));
        for (const char* item : replaced) {
            if (key == item) return true;
        }
        return false;
    };

    std::vector<std::string> result;
    for (char** item = environ; item && *item; ++item) {
        if (!is_replaced(*item)) result.emplace_back(*item);
    }
    result.emplace_back("PATH=" + path);
    result.emplace_back("LD_LIBRARY_PATH=" + library_path);
    result.emplace_back("WINEPREFIX=" + prefix);
    result.emplace_back("WINEARCH=win64");
    result.emplace_back("WINEDEBUG=-all");
    result.emplace_back("WINELOADER=" + join_path(bin, "wine"));
    result.emplace_back("WINESERVER=" + join_path(bin, "wineserver"));
    result.emplace_back("WINEDLLPATH=" + dll_path);
    result.emplace_back("HOME=" + (home.empty() ? runtime : home));
    result.emplace_back("TMPDIR=" + temp);
    result.emplace_back("APCVR_QUEST_STATE_FILE=" + quest_state_path);
    result.emplace_back("APCVR_QUEST_HAPTIC_HOST=" + haptic_host);
    result.emplace_back("APCVR_QUEST_HAPTIC_PORT=" + std::to_string(haptic_port));
    if (!gpu_broker_socket.empty())
        result.emplace_back("APCVR_GPU_BROKER_SOCKET=" + gpu_broker_socket);
    if (!frame_path.empty())
        result.emplace_back("APCVR_QUEST_FRAME_FILE=" + frame_path);
    return result;
}

void reap_game(pid_t child) {
    int status = 0;
    pid_t result;
    do {
        result = waitpid(child, &status, 0);
    } while (result < 0 && errno == EINTR);

    apcvr_gpu_broker_server_stop();

    int exit_code = -ECHILD;
    std::string error;
    if (result == child) {
        if (WIFEXITED(status)) {
            exit_code = WEXITSTATUS(status);
        } else if (WIFSIGNALED(status)) {
            exit_code = 128 + WTERMSIG(status);
            error = "Wine process terminated by signal " +
                    std::to_string(WTERMSIG(status));
        }
    } else {
        error = std::string("waitpid failed: ") + std::strerror(errno);
    }

    {
        std::lock_guard<std::mutex> lock(g_state_mutex);
        g_last_exit_code = exit_code;
        g_last_error = error;
        if (g_game_pid == child) g_game_pid = -1;
    }
    g_state_changed.notify_all();
    __android_log_print(ANDROID_LOG_INFO, kTag,
                        "Wine process %d exited with code %d",
                        static_cast<int>(child), exit_code);
}

int run_waiting_process(
    const std::string& executable,
    const std::vector<std::string>& arguments,
    const std::vector<std::string>& environment) {
    std::vector<char*> argv;
    argv.reserve(arguments.size() + 2);
    argv.push_back(const_cast<char*>(executable.c_str()));
    for (const auto& argument : arguments) {
        argv.push_back(const_cast<char*>(argument.c_str()));
    }
    argv.push_back(nullptr);

    std::vector<char*> envp;
    envp.reserve(environment.size() + 1);
    for (const auto& item : environment) {
        envp.push_back(const_cast<char*>(item.c_str()));
    }
    envp.push_back(nullptr);

    pid_t child = -1;
    const int spawned = posix_spawn(
        &child, executable.c_str(), nullptr, nullptr, argv.data(), envp.data());
    if (spawned != 0) return -spawned;

    int status = 0;
    pid_t waited;
    do {
        waited = waitpid(child, &status, 0);
    } while (waited < 0 && errno == EINTR);
    if (waited < 0) return -errno;
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    if (WIFSIGNALED(status)) return 128 + WTERMSIG(status);
    return -ECHILD;
}

jobject make_status(JNIEnv* env, bool running, jint pid,
                    jint exit_code, const std::string& error) {
    jclass status_class = env->FindClass(
        "com/androidvrhost/windows/Win32CoreBridge$GameStatus");
    if (status_class == nullptr) return nullptr;

    jmethodID constructor = env->GetMethodID(
        status_class, "<init>", "(ZIILjava/lang/String;)V");
    if (constructor == nullptr) {
        env->DeleteLocalRef(status_class);
        return nullptr;
    }

    jstring message = error.empty() ? nullptr : env->NewStringUTF(error.c_str());
    jobject status = env->NewObject(
        status_class, constructor, running ? JNI_TRUE : JNI_FALSE,
        pid, exit_code, message);
    if (message) env->DeleteLocalRef(message);
    env->DeleteLocalRef(status_class);
    return status;
}
}  // namespace

extern "C" JNIEXPORT jint JNICALL
Java_com_androidvrhost_windows_Win32CoreBridge_nativeLaunchGame(
    JNIEnv* env, jobject /* thiz */, jstring game_path,
    jstring prefix_path, jstring runtime_path) {
    if (!game_path || !prefix_path || !runtime_path) return -EINVAL;

    UtfChars game(env, game_path);
    UtfChars prefix(env, prefix_path);
    UtfChars runtime(env, runtime_path);
    if (!game.get() || !prefix.get() || !runtime.get()) return -ENOMEM;

    const std::string game_file(game.get());
    const std::string prefix_dir(prefix.get());
    const std::string runtime_dir(runtime.get());
    const std::string wine = join_path(join_path(runtime_dir, "bin"), "wine");
    const std::string temp_dir = join_path(app_home_directory(runtime_dir), "tmp");
    if (mkdir(temp_dir.c_str(), 0700) != 0 && errno != EEXIST) return -errno;

    if (access(wine.c_str(), X_OK) != 0) {
        const int error = errno;
        __android_log_print(ANDROID_LOG_ERROR, kTag,
                            "Wine executable unavailable at %s: %s",
                            wine.c_str(), std::strerror(error));
        return -error;
    }
    if (access(game_file.c_str(), R_OK) != 0) return -errno;
    if (access(prefix_dir.c_str(), F_OK) != 0) return -errno;

    std::unique_lock<std::mutex> lock(g_state_mutex);
    if (g_game_pid > 0) return -EBUSY;
    if (g_wait_thread.joinable()) {
        lock.unlock();
        g_wait_thread.join();
        lock.lock();
        if (g_game_pid > 0) return -EBUSY;
    }

    const std::string gpu_broker_socket = temp_dir + "/apcvr-gpu.sock";
    const int broker_result = ensure_gpu_broker_server(gpu_broker_socket);
    if (broker_result != 0) return broker_result;

    const std::string quest_state_path =
        join_path(runtime_dir, "quest-input-state.bin");
    const std::string quest_frame_path =
        join_path(runtime_dir, "openxr-frame.bin");
    if (!prepare_quest_shared_state(quest_state_path)) {
        apcvr_gpu_broker_server_stop();
        return -errno;
    }

    std::string haptic_host;
    int haptic_port = 0;
    {
        std::lock_guard<std::mutex> endpoint_lock(g_quest_endpoint_mutex);
        haptic_host = g_quest_haptic_host;
        haptic_port = g_quest_haptic_port;
    }
    const std::vector<std::string> environment =
        make_environment(runtime_dir, prefix_dir, quest_state_path,
                         haptic_host, haptic_port, gpu_broker_socket, quest_frame_path);
    std::vector<char*> envp;
    envp.reserve(environment.size() + 1);
    for (const auto& item : environment) {
        envp.push_back(const_cast<char*>(item.c_str()));
    }
    envp.push_back(nullptr);

    char* argv[] = {
        const_cast<char*>(wine.c_str()),
        const_cast<char*>(game_file.c_str()),
        nullptr
    };

    posix_spawnattr_t attributes;
    int result = posix_spawnattr_init(&attributes);
    if (result != 0) { apcvr_gpu_broker_server_stop(); return -result; }
    result = posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP);
    if (result == 0) result = posix_spawnattr_setpgroup(&attributes, 0);

    pid_t child = -1;
    if (result == 0) {
        result = posix_spawn(&child, wine.c_str(), nullptr, &attributes,
                             argv, envp.data());
    }
    posix_spawnattr_destroy(&attributes);
    if (result != 0) {
        apcvr_gpu_broker_server_stop();
        g_last_exit_code = -result;
        g_last_error = std::string("Could not start Wine: ") +
                       std::strerror(result);
        return -result;
    }

    g_game_pid = child;
    g_last_exit_code = kLaunchInProgress;
    g_last_error.clear();
    g_wait_thread = std::thread(reap_game, child);
    lock.unlock();

    __android_log_print(ANDROID_LOG_INFO, kTag,
                        "Started Wine process %d for %s",
                        static_cast<int>(child), game_file.c_str());
    return 0;
}

extern "C" JNIEXPORT jstring JNICALL
Java_org_winehq_wine_WineActivity_nativeStartGpuBroker(
    JNIEnv* env, jobject /* thiz */, jstring temp_directory) {
    if (!temp_directory) return nullptr;
    UtfChars chars(env, temp_directory);
    if (!chars.get()) return nullptr;
    const std::string socket_path = join_path(chars.get(), "apcvr-gpu.sock");
    const int result = ensure_gpu_broker_server(socket_path);
    if (result != 0) {
        __android_log_print(ANDROID_LOG_ERROR, kTag,
                            "Could not start GPU broker: %d", result);
        return nullptr;
    }
    return env->NewStringUTF(socket_path.c_str());
}

extern "C" JNIEXPORT void JNICALL
Java_org_winehq_wine_WineActivity_nativeStopGpuBroker(
    JNIEnv*, jobject /* thiz */) {
    apcvr_gpu_broker_server_stop();
}

extern "C" JNIEXPORT void JNICALL
Java_com_androidvrhost_windows_Win32CoreBridge_nativeSetNativeLibraryDirectory(
    JNIEnv* env, jobject /* thiz */, jstring path) {
    if (!path) return;
    UtfChars chars(env, path);
    if (!chars.get()) return;
    std::lock_guard<std::mutex> lock(g_state_mutex);
    g_app_native_library_dir = chars.get();
}

extern "C" JNIEXPORT jint JNICALL
Java_com_androidvrhost_windows_Win32CoreBridge_nativeInitializePrefix(
    JNIEnv* env, jobject /* thiz */, jstring runtime_path, jstring prefix_path) {
    if (!runtime_path || !prefix_path) return -EINVAL;
    UtfChars runtime(env, runtime_path);
    UtfChars prefix(env, prefix_path);
    if (!runtime.get() || !prefix.get()) return -ENOMEM;

    const std::string runtime_dir(runtime.get());
    const std::string prefix_dir(prefix.get());
    const std::string bin = join_path(runtime_dir, "bin");
    const std::string wine = join_path(bin, "wine");
    const std::string wineboot = join_path(bin, "wineboot");
    const std::string temp = join_path(app_home_directory(runtime_dir), "tmp");

    if (access(wine.c_str(), X_OK) != 0) return -errno;
    if (access(wineboot.c_str(), X_OK) != 0) return -errno;
    if (mkdir(temp.c_str(), 0700) != 0 && errno != EEXIST) return -errno;
    if (mkdir(prefix_dir.c_str(), 0700) != 0 && errno != EEXIST) return -errno;

    {
        std::lock_guard<std::mutex> lock(g_state_mutex);
        if (g_game_pid > 0) return -EBUSY;
    }

    const auto environment = make_environment(runtime_dir, prefix_dir, "", "", 0);
    const int boot_result = run_waiting_process(wineboot, {"-u"}, environment);
    if (boot_result != 0) {
        __android_log_print(ANDROID_LOG_ERROR, kTag,
                            "wineboot failed with status %d", boot_result);
        return boot_result < 0 ? boot_result : -ECHILD;
    }

    try {
        const std::filesystem::path dll_source =
            std::filesystem::path(runtime_dir) / "lib" / "apcvr-dlls";
        const std::filesystem::path system32 =
            std::filesystem::path(prefix_dir) / "drive_c" / "windows" / "system32";
        std::filesystem::create_directories(system32);

        const char* dlls[] = {
            "libarm64ecfex.dll", "libwow64fex.dll", "dxgi.dll", "d3d8.dll", "d3d9.dll",
            "d3d10.dll", "d3d10core.dll", "d3d11.dll", "d3d12.dll",
            "d3d12core.dll", "openxr_apcvr.dll", "openxr_apcvr.json"
        };
        for (const char* name : dlls) {
            const auto source = dll_source / name;
            if (!std::filesystem::is_regular_file(source)) {
                __android_log_print(ANDROID_LOG_ERROR, kTag,
                                    "Required runtime DLL missing: %s", source.c_str());
                return -ENOENT;
            }
            std::filesystem::copy_file(
                source, system32 / name,
                std::filesystem::copy_options::overwrite_existing);
        }
        for (const auto& entry : std::filesystem::directory_iterator(dll_source)) {
            if (!entry.is_regular_file()) continue;
            std::string extension = entry.path().extension().string();
            for (char& value : extension) {
                value = static_cast<char>(std::tolower(static_cast<unsigned char>(value)));
            }
            if (extension != ".dll") continue;
            std::filesystem::copy_file(
                entry.path(), system32 / entry.path().filename(),
                std::filesystem::copy_options::overwrite_existing);
        }
    } catch (const std::filesystem::filesystem_error& error) {
        __android_log_print(ANDROID_LOG_ERROR, kTag,
                            "Could not install prefix DLLs: %s", error.what());
        return -EIO;
    }

    const auto set_registry = [&](const std::vector<std::string>& args) {
        std::vector<std::string> command = {"reg"};
        command.insert(command.end(), args.begin(), args.end());
        return run_waiting_process(wine, command, environment);
    };

    int result = set_registry({
        "add", "HKEY_LOCAL_MACHINE\\Software\\Microsoft\\Wow64\\amd64",
        "/ve", "/d", "libarm64ecfex.dll", "/f"
    });
    if (result != 0) return result < 0 ? result : -ECHILD;

    result = set_registry({
        "add", "HKEY_LOCAL_MACHINE\\Software\\Khronos\\OpenXR\\1\\ActiveRuntime",
        "/ve", "/d", "C:\\windows\\system32\\openxr_apcvr.json", "/f"
    });
    if (result != 0) return result < 0 ? result : -ECHILD;

    const char* overrides[] = {
        "dxgi", "d3d8", "d3d9", "d3d10", "d3d10core", "d3d11", "d3d12", "d3d12core"
    };
    for (const char* dll : overrides) {
        result = set_registry({
            "add", "HKEY_CURRENT_USER\\Software\\Wine\\DllOverrides",
            "/v", dll, "/d", "native", "/f"
        });
        if (result != 0) return result < 0 ? result : -ECHILD;
    }

    __android_log_print(ANDROID_LOG_INFO, kTag,
                        "Wine prefix initialized and ARM64EC DLLs configured");
    return 0;
}

extern "C" JNIEXPORT jint JNICALL
Java_com_androidvrhost_windows_Win32CoreBridge_nativeTerminateWineSession(
    JNIEnv* env, jobject /* thiz */, jstring runtime_path, jstring prefix_path) {
    if (!runtime_path || !prefix_path) return -EINVAL;
    UtfChars runtime(env, runtime_path);
    UtfChars prefix(env, prefix_path);
    if (!runtime.get() || !prefix.get()) return -ENOMEM;

    const std::string runtime_dir(runtime.get());
    const std::string prefix_dir(prefix.get());
    const std::string wineserver = join_path(join_path(runtime_dir, "bin"), "wineserver");
    const std::string temp = join_path(app_home_directory(runtime_dir), "tmp");
    if (access(wineserver.c_str(), X_OK) != 0) return -errno;
    if (mkdir(temp.c_str(), 0700) != 0 && errno != EEXIST) return -errno;

    const auto environment = make_environment(runtime_dir, prefix_dir, "", "", 0);
    const int result = run_waiting_process(wineserver, {"-k"}, environment);
    if (result != 0) {
        __android_log_print(ANDROID_LOG_WARN, kTag,
                            "wineserver shutdown returned status %d", result);
    }
    return result;
}

extern "C" JNIEXPORT jint JNICALL
Java_com_androidvrhost_windows_Win32CoreBridge_nativeStopGame(
    JNIEnv* /* env */, jobject /* thiz */) {
    pid_t child;
    {
        std::lock_guard<std::mutex> lock(g_state_mutex);
        child = g_game_pid;
    }
    if (child <= 0) return 0;

    if (kill(-child, SIGTERM) != 0 && errno != ESRCH) return -errno;

    std::unique_lock<std::mutex> lock(g_state_mutex);
    if (!g_state_changed.wait_for(lock, std::chrono::seconds(3),
                                  [&] { return g_game_pid != child; })) {
        lock.unlock();
        if (kill(-child, SIGKILL) != 0 && errno != ESRCH) return -errno;
        lock.lock();
        g_state_changed.wait_for(lock, std::chrono::seconds(2),
                                 [&] { return g_game_pid != child; });
    }
    return g_game_pid == child ? -ETIMEDOUT : 0;
}


extern "C" JNIEXPORT void JNICALL
Java_com_androidvrhost_windows_Win32CoreBridge_nativeSetQuestControllerState(
    JNIEnv* env, jobject /* thiz */, jfloatArray values) {
    if (!values) return;
    const jsize length = env->GetArrayLength(values);
    if (length < 29) return;
    jfloat local[29] = {};
    env->GetFloatArrayRegion(values, 0, 29, local);
    if (env->ExceptionCheck()) return;
    std::lock_guard<std::mutex> lock(g_quest_input_mutex);
    std::memcpy(g_quest_input_state, local, sizeof(g_quest_input_state));
    if (g_quest_shared_state) {
        uint32_t sequence = __atomic_load_n(
            &g_quest_shared_state->sequence, __ATOMIC_RELAXED);
        if (sequence & 1u) ++sequence;
        __atomic_store_n(&g_quest_shared_state->sequence,
                         sequence + 1u, __ATOMIC_RELEASE);
        std::memcpy(g_quest_shared_state->values, local, sizeof(local));
        __atomic_store_n(&g_quest_shared_state->sequence,
                         sequence + 2u, __ATOMIC_RELEASE);
    }
}


extern "C" JNIEXPORT jstring JNICALL
Java_com_androidvrhost_windows_Win32CoreBridge_nativePrepareQuestIpc(
    JNIEnv* env, jobject /* thiz */, jstring runtime_path) {
    if (!runtime_path) return nullptr;
    UtfChars runtime_chars(env, runtime_path);
    if (!runtime_chars.get()) return nullptr;
    const std::string state_path =
        join_path(runtime_chars.get(), "quest-input-state.bin");
    if (!prepare_quest_shared_state(state_path)) return nullptr;
    return env->NewStringUTF(state_path.c_str());
}

extern "C" JNIEXPORT jint JNICALL
Java_com_androidvrhost_windows_Win32CoreBridge_nativeSetQuestEndpoint(
    JNIEnv* env, jobject /* thiz */, jstring host, jint video_port) {
    if (!host || video_port < 1 || video_port > 65532) return -EINVAL;
    UtfChars host_chars(env, host);
    if (!host_chars.get()) return -ENOMEM;

    sockaddr_in target{};
    target.sin_family = AF_INET;
    target.sin_port = htons(static_cast<uint16_t>(video_port + 2));
    if (inet_pton(AF_INET, host_chars.get(), &target.sin_addr) != 1)
        return -EINVAL;

    const int next_socket = socket(AF_INET, SOCK_DGRAM, 0);
    if (next_socket < 0) return -errno;
    {
        std::lock_guard<std::mutex> lock(g_quest_endpoint_mutex);
        if (g_quest_haptic_socket >= 0) close(g_quest_haptic_socket);
        g_quest_haptic_socket = next_socket;
        g_quest_haptic_target = target;
        g_quest_haptic_host = host_chars.get();
        g_quest_haptic_port = video_port + 2;
    }
    return 0;
}

extern "C" JNIEXPORT void JNICALL
Java_com_androidvrhost_windows_Win32CoreBridge_nativeInjectHaptic(
    JNIEnv* /* env */, jobject /* thiz */, jstring /* session_id */,
    jint /* controller */, jfloat /* amplitude */, jlong /* duration_ms */) {
    // Quest controller/haptic transport is implemented by the input service.
}

extern "C" JNIEXPORT jobject JNICALL
Java_com_androidvrhost_windows_Win32CoreBridge_nativeGetGameStatus(
    JNIEnv* env, jobject /* thiz */, jstring /* session_id */) {
    std::lock_guard<std::mutex> lock(g_state_mutex);
    const bool running = g_game_pid > 0;
    return make_status(env, running,
                       running ? static_cast<jint>(g_game_pid) : -1,
                       static_cast<jint>(g_last_exit_code), g_last_error);
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_androidvrhost_windows_Win32CoreBridge_nativeOpenOpenXrFrameReader(
    JNIEnv* env, jobject /* thiz */, jstring path) {
    if (!path) return 0;
    UtfChars chars(env, path);
    if (!chars.get()) return 0;

    const int fd = open(chars.get(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return 0;
    struct stat info {};
    if (fstat(fd, &info) != 0 ||
        info.st_size < static_cast<off_t>(kOpenXrFrameHeaderBytes + kOpenXrFrameMaxBytes)) {
        close(fd);
        return 0;
    }

    void* mapping = mmap(nullptr, static_cast<size_t>(info.st_size),
                         PROT_READ, MAP_SHARED, fd, 0);
    if (mapping == MAP_FAILED) {
        close(fd);
        return 0;
    }

    auto* reader = new (std::nothrow) OpenXrFrameReader();
    if (!reader) {
        munmap(mapping, static_cast<size_t>(info.st_size));
        close(fd);
        return 0;
    }
    reader->fd = fd;
    reader->mapped_size = static_cast<size_t>(info.st_size);
    reader->mapping = static_cast<const uint8_t*>(mapping);
    return reinterpret_cast<jlong>(reader);
}

extern "C" JNIEXPORT jlong JNICALL
Java_com_androidvrhost_windows_Win32CoreBridge_nativeReadOpenXrFrame(
    JNIEnv* env, jobject /* thiz */, jlong handle, jobject destination) {
    auto* reader = reinterpret_cast<OpenXrFrameReader*>(handle);
    if (!reader || !reader->mapping || !destination) return -EINVAL;

    auto* output = static_cast<uint8_t*>(env->GetDirectBufferAddress(destination));
    const jlong capacity = env->GetDirectBufferCapacity(destination);
    if (!output || capacity < static_cast<jlong>(8 + kOpenXrFrameMaxBytes))
        return -ENOBUFS;

    const auto* header = reinterpret_cast<const OpenXrFrameHeader*>(reader->mapping);
    const uint32_t before = __atomic_load_n(&header->sequence, __ATOMIC_ACQUIRE);
    if (before & 1u) return 0;

    const uint32_t magic = header->magic;
    const uint32_t width = header->width;
    const uint32_t height = header->height;
    const uint32_t byte_count = header->byte_count;
    const uint64_t frame_id = header->frame_id;
    if (magic != kOpenXrFrameMagic || !frame_id || frame_id == reader->last_frame_id)
        return 0;
    if (width < 2 || width > 4096 || height < 2 || height > 2048 ||
        static_cast<uint64_t>(width) * height * 4u != byte_count ||
        byte_count > kOpenXrFrameMaxBytes ||
        kOpenXrFrameHeaderBytes + byte_count > reader->mapped_size)
        return -EPROTO;

    const uint8_t* pixels = reader->mapping + kOpenXrFrameHeaderBytes;
    std::memcpy(output, &width, sizeof(width));
    std::memcpy(output + sizeof(width), &height, sizeof(height));
    std::memcpy(output + 8, pixels, byte_count);

    __atomic_thread_fence(__ATOMIC_ACQUIRE);
    const uint32_t after = __atomic_load_n(&header->sequence, __ATOMIC_ACQUIRE);
    if (before != after || (after & 1u)) return 0;

    reader->last_frame_id = frame_id;
    return static_cast<jlong>(frame_id);
}

extern "C" JNIEXPORT void JNICALL
Java_com_androidvrhost_windows_Win32CoreBridge_nativeCloseOpenXrFrameReader(
    JNIEnv* /* env */, jobject /* thiz */, jlong handle) {
    auto* reader = reinterpret_cast<OpenXrFrameReader*>(handle);
    if (!reader) return;
    if (reader->mapping) munmap(const_cast<uint8_t*>(reader->mapping), reader->mapped_size);
    if (reader->fd >= 0) close(reader->fd);
    delete reader;
}

extern "C" JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* /* vm */, void* /* reserved */) {
    return JNI_VERSION_1_6;
}

extern "C" JNIEXPORT void JNICALL JNI_OnUnload(JavaVM* /* vm */, void* /* reserved */) {
    pid_t child = -1;
    {
        std::lock_guard<std::mutex> lock(g_state_mutex);
        child = g_game_pid;
    }
    if (child > 0) kill(-child, SIGKILL);
    if (g_wait_thread.joinable()) g_wait_thread.join();
    apcvr_gpu_broker_server_stop();
    {
        std::lock_guard<std::mutex> lock(g_quest_endpoint_mutex);
        if (g_quest_haptic_socket >= 0) close(g_quest_haptic_socket);
        g_quest_haptic_socket = -1;
        g_quest_haptic_host.clear();
        g_quest_haptic_port = 0;
    }
    {
        std::lock_guard<std::mutex> lock(g_quest_input_mutex);
        if (g_quest_shared_state) {
            munmap(g_quest_shared_state, sizeof(QuestSharedState));
            g_quest_shared_state = nullptr;
        }
        if (g_quest_shared_state_fd >= 0) {
            close(g_quest_shared_state_fd);
            g_quest_shared_state_fd = -1;
        }
        g_quest_shared_state_path.clear();
    }
}



/* Send an XInput-style motor command to the Quest OpenXR haptic action. */
extern "C" __attribute__((visibility("default"))) int
apcvr_send_quest_haptic(int controller, float amplitude, uint32_t duration_ms) {
    if (controller < 0 || controller > 1) return -EINVAL;
    if (amplitude < 0.0f) amplitude = 0.0f;
    if (amplitude > 1.0f) amplitude = 1.0f;
    if (duration_ms < 1) duration_ms = 1;
    if (duration_ms > 1000) duration_ms = 1000;

    unsigned char packet[15];
    const uint32_t magic = htonl(0x41504349);
    uint32_t amplitude_bits = 0;
    std::memcpy(&amplitude_bits, &amplitude, sizeof(amplitude_bits));
    amplitude_bits = htonl(amplitude_bits);
    const uint32_t duration_network = htonl(duration_ms);
    std::memcpy(packet, &magic, sizeof(magic));
    packet[4] = 1;
    packet[5] = 4;
    packet[6] = static_cast<unsigned char>(controller);
    std::memcpy(packet + 7, &amplitude_bits, sizeof(amplitude_bits));
    std::memcpy(packet + 11, &duration_network, sizeof(duration_network));

    std::lock_guard<std::mutex> lock(g_quest_endpoint_mutex);
    if (g_quest_haptic_socket < 0) return -ENOTCONN;
    const ssize_t sent = sendto(g_quest_haptic_socket, packet, sizeof(packet), 0,
        reinterpret_cast<const sockaddr*>(&g_quest_haptic_target),
        sizeof(g_quest_haptic_target));
    return sent == static_cast<ssize_t>(sizeof(packet)) ? 0 : -errno;
}

/*
 * In-process C ABI for native consumers.
 * Wine runs after posix_spawn/exec and therefore reads the same 29-float
 * tracking state from the shared mmap file instead of calling this symbol.
 */
extern "C" __attribute__((visibility("default"))) int
apcvr_read_quest_controller_state(float* output, size_t count) {
    if (!output || count < 29) return -EINVAL;
    std::lock_guard<std::mutex> lock(g_quest_input_mutex);
    std::memcpy(output, g_quest_input_state, sizeof(g_quest_input_state));
    return 29;
}

