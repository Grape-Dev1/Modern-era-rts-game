add_library(rts_assets
    src/model.cpp
    src/third_party.cpp
)
add_library(rts::assets ALIAS rts_assets)
target_include_directories(rts_assets PUBLIC include PRIVATE ${RTS_CGLTF_INCLUDE_DIR} ${RTS_STB_INCLUDE_DIR})
target_link_libraries(rts_assets PUBLIC glm::glm)
rts_set_warnings(rts_assets)
# cgltf and stb_image are third-party single-header libraries; keep them out of our strict warnings.
set_source_files_properties(src/third_party.cpp PROPERTIES COMPILE_OPTIONS "$<IF:$<CXX_COMPILER_ID:MSVC>,/W0,-w>")
