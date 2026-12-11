cmake_minimum_required(VERSION 3.22)
project(apcvr_openxr_provider LANGUAGES CXX)

if(NOT DEFINED OPENXR_SDK_ROOT)
    message(FATAL_ERROR "OPENXR_SDK_ROOT is required")
endif()
if(NOT DEFINED VULKAN_HEADERS_ROOT)
    message(FATAL_ERROR "VULKAN_HEADERS_ROOT is required")
endif()

add_library(openxr_apcvr SHARED provider.cpp openxr_apcvr.def)
target_compile_features(openxr_apcvr PRIVATE cxx_std_17)
target_compile_definitions(openxr_apcvr PRIVATE
    XR_USE_PLATFORM_WIN32
    XR_USE_GRAPHICS_API_D3D11
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    _WIN32_WINNT=0x0A00
    WINVER=0x0A00
)
target_include_directories(openxr_apcvr PRIVATE "${OPENXR_SDK_ROOT}/include" "${VULKAN_HEADERS_ROOT}" "${CMAKE_CURRENT_SOURCE_DIR}/../include")
target_link_libraries(openxr_apcvr PRIVATE d3d11 d3d12 dxgi dxguid ws2_32)
target_compile_options(openxr_apcvr PRIVATE -Wall -Wextra -Wno-unused-parameter)
set_target_properties(openxr_apcvr PROPERTIES
    PREFIX ""
    OUTPUT_NAME "openxr_apcvr"
    SUFFIX ".dll"
)
