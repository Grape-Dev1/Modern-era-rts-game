cmake_minimum_required(VERSION 3.25)

project(ModernEraRTS VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(RTS_BUILD_CLIENT "Build the graphical client (needs SDL3 and Vulkan)" ON)
option(RTS_BUILD_TESTS "Build unit and determinism tests" ON)
option(RTS_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)

list(APPEND CMAKE_MODULE_PATH ${CMAKE_CURRENT_SOURCE_DIR}/cmake)
include(RtsWarnings)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/bin)
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/lib)
# Multi-config generators (Visual Studio) would add a Release/ or Debug/ subfolder;
# keep every executable next to the compiled shaders in bin/.
foreach(cfg IN ITEMS Debug Release RelWithDebInfo MinSizeRel)
    string(TOUPPER ${cfg} CFG)
    set(CMAKE_RUNTIME_OUTPUT_DIRECTORY_${CFG} ${CMAKE_BINARY_DIR}/bin)
endforeach()

if(WIN32)
    add_compile_definitions(NOMINMAX WIN32_LEAN_AND_MEAN)
endif()

find_package(EnTT CONFIG REQUIRED)
find_package(spdlog CONFIG REQUIRED)
find_package(glm CONFIG REQUIRED)
# Single-header libraries for glTF models and their PNG/JPEG textures.
find_path(RTS_CGLTF_INCLUDE_DIR cgltf.h REQUIRED)
find_path(RTS_STB_INCLUDE_DIR stb_image.h REQUIRED)

add_subdirectory(engine/core)
add_subdirectory(engine/sim)
add_subdirectory(engine/assets)
add_subdirectory(engine/net)
add_subdirectory(tools/headless)

if(RTS_BUILD_CLIENT)
    find_package(SDL3 CONFIG REQUIRED)
    find_package(VulkanHeaders CONFIG REQUIRED)
    find_package(volk CONFIG REQUIRED)
    find_package(vk-bootstrap CONFIG REQUIRED)
    find_package(VulkanMemoryAllocator CONFIG REQUIRED)
    include(RtsShaders)

    add_subdirectory(engine/platform)
    add_subdirectory(engine/render)
    add_subdirectory(game)
endif()

if(RTS_BUILD_TESTS)
    enable_testing()
    find_package(doctest CONFIG REQUIRED)
    add_subdirectory(tests)
endif()
