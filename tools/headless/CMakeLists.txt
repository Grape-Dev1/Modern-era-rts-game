add_executable(rts_headless main.cpp netplay.cpp)
target_link_libraries(rts_headless PRIVATE rts::sim rts::net)
rts_set_warnings(rts_headless)
