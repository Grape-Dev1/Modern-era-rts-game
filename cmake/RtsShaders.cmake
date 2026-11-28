# Compiles GLSL shaders to SPIR-V at build time with glslangValidator.
# vcpkg installs it under <installed>/<host-triplet>/tools/glslang; the Vulkan SDK puts it on PATH.
set(_rts_glslang_hints "")
if(DEFINED VCPKG_INSTALLED_DIR AND DEFINED VCPKG_HOST_TRIPLET)
    list(APPEND _rts_glslang_hints "${VCPKG_INSTALLED_DIR}/${VCPKG_HOST_TRIPLET}/tools/glslang")
endif()
if(DEFINED ENV{VULKAN_SDK})
    list(APPEND _rts_glslang_hints "$ENV{VULKAN_SDK}/bin")
endif()
find_program(RTS_GLSLANG_VALIDATOR NAMES glslangValidator HINTS ${_rts_glslang_hints} REQUIRED)

# rts_compile_shaders(<target> OUTPUT_DIR <dir> SOURCES <files...> [INCLUDES <files...>])
function(rts_compile_shaders target)
    cmake_parse_arguments(ARG "" "OUTPUT_DIR" "SOURCES;INCLUDES" ${ARGN})
    set(outputs "")
    foreach(src IN LISTS ARG_SOURCES)
        get_filename_component(name ${src} NAME)
        set(out "${ARG_OUTPUT_DIR}/${name}.spv")
        add_custom_command(
            OUTPUT ${out}
            COMMAND ${CMAKE_COMMAND} -E make_directory ${ARG_OUTPUT_DIR}
            COMMAND ${RTS_GLSLANG_VALIDATOR} -V --target-env vulkan1.3 -o ${out} ${src}
            DEPENDS ${src} ${ARG_INCLUDES}
            COMMENT "Compiling shader ${name}"
            VERBATIM)
        list(APPEND outputs ${out})
    endforeach()
    add_custom_target(${target} DEPENDS ${outputs})
endfunction()
