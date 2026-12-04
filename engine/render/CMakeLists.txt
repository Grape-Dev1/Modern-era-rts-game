set(RTS_SHADER_DIR ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/shaders)
rts_compile_shaders(rts_shaders
    OUTPUT_DIR ${RTS_SHADER_DIR}
    SOURCES
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/terrain.vert
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/terrain.frag
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/water.vert
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/water.frag
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/unit.vert
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/unit.frag
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/model.vert
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/model.frag
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/overlay.vert
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/overlay.frag
    INCLUDES
        ${CMAKE_CURRENT_SOURCE_DIR}/shaders/common.glsl
)

add_library(rts_render
    src/camera.cpp
    src/renderer.cpp
    src/vma.cpp
    src/volk.cpp
)
add_library(rts::render ALIAS rts_render)
add_dependencies(rts_render rts_shaders)
target_include_directories(rts_render PUBLIC include)
target_compile_definitions(rts_render PRIVATE VK_NO_PROTOTYPES)
target_link_libraries(rts_render
    PUBLIC rts::core rts::platform rts::assets glm::glm
    PRIVATE SDL3::SDL3 Vulkan::Headers volk::volk_headers vk-bootstrap::vk-bootstrap GPUOpen::VulkanMemoryAllocator)
rts_set_warnings(rts_render)
# Third-party headers (VMA in particular) trip strict warnings; keep them out of our flags.
set_source_files_properties(src/vma.cpp src/volk.cpp PROPERTIES COMPILE_OPTIONS "$<IF:$<CXX_COMPILER_ID:MSVC>,/W0,-w>")
# Vulkan structs are initialised as `{VK_STRUCTURE_TYPE_...}`, leaving the rest zeroed on purpose.
if(NOT MSVC)
    target_compile_options(rts_render PRIVATE -Wno-missing-field-initializers)
endif()
