add_executable(rts_headless main.cpp netplay.cpp)
target_link_libraries(rts_headless PRIVATE rts::sim rts::net)
target_compile_definitions(rts_headless PRIVATE RTS_SOURCE_ASSET_DIR="${PROJECT_SOURCE_DIR}/assets")
rts_set_warnings(rts_headless)
