cmake_minimum_required(VERSION 3.22.1)
project(win32core LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_library(win32core SHARED
    ../core/ntdll/ntdll_syscalls.c
    ../core/kernel32/kernel32_file.c
    ../core/loader/pe_loader.c
    ../core/handle/handle_table.c
    ../core/tls/tls_state.c
    ../core/sync/sync_primitives.c
    ../graphics/d3d11/d3d11_device.cpp
    ../graphics/dxgi/dxgi_factory.cpp
    ../graphics/vulkan_icd/icd_swapchain.cpp
    ../input/xinput/xinput.c
    ../audio/xaudio2/xaudio2.cpp
    ../runtime/advapi32/advapi32.c
    ../runtime/shell32/shell32.c
    ../runtime/winhttp/winhttp.c
    ../android/android_main.cpp
)

target_include_directories(win32core PRIVATE
    ../core/ntdll
    ../core/kernel32
    ../core/loader
    ../core/handle
    ../core/tls
    ../core/sync
    ../graphics/d3d11
    ../graphics/dxgi
    ../graphics/vulkan_icd
    ../input/xinput
    ../audio/xaudio2
    ../runtime/advapi32
    ../runtime/shell32
    ../runtime/winhttp
    ../android
)

find_library(log-lib log)
find_library(android-lib android)
target_link_libraries(win32core PRIVATE ${log-lib} ${android-lib})
target_link_options(win32core PRIVATE "-Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/../exports.map")

set_target_properties(win32core PROPERTIES
    OUTPUT_NAME win32core
    C_VISIBILITY_PRESET hidden
    CXX_VISIBILITY_PRESET hidden
)
