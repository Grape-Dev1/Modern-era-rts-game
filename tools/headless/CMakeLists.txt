add_executable(rts_headless main.cpp)
target_link_libraries(rts_headless PRIVATE rts::sim)
rts_set_warnings(rts_headless)
