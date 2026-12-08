cmake_minimum_required(VERSION 3.22.1)
project(quest_openxr LANGUAGES CXX)

find_package(OpenXR REQUIRED CONFIG)

add_library(quest_openxr SHARED openxr_probe.cpp)
target_compile_features(quest_openxr PRIVATE cxx_std_17)
target_compile_definitions(quest_openxr PRIVATE XR_USE_PLATFORM_ANDROID)
target_compile_options(quest_openxr PRIVATE -Wall -Wextra -Werror=return-type)
target_link_libraries(quest_openxr PRIVATE OpenXR::openxr_loader EGL GLESv3 android log)
