add_executable(rts_game
    src/game.cpp
    src/main.cpp
)
target_link_libraries(rts_game PRIVATE rts::sim rts::render rts::platform SDL3::SDL3)
rts_set_warnings(rts_game)
if(WIN32)
    # Put SDL3.dll next to the executable so it runs straight from the build folder.
    add_custom_command(TARGET rts_game POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_RUNTIME_DLLS:rts_game> $<TARGET_FILE_DIR:rts_game>
        COMMAND_EXPAND_LISTS)
endif()
