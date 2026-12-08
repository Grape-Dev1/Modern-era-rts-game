add_executable(rts_game
    src/game.cpp
    src/hud.cpp
    src/main.cpp
)
target_link_libraries(rts_game PRIVATE rts::sim rts::net rts::render rts::assets rts::platform SDL3::SDL3)
rts_set_warnings(rts_game)
# Models and textures live in the repository's assets/ folder; copy them next to the executable on
# every build, so an edited .glb shows up without touching any code.
add_custom_target(rts_game_assets ALL
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${PROJECT_SOURCE_DIR}/assets ${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/assets
    COMMENT "Copying game assets")
add_dependencies(rts_game rts_game_assets)
if(WIN32)
    # Put SDL3.dll next to the executable so it runs straight from the build folder.
    add_custom_command(TARGET rts_game POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different $<TARGET_RUNTIME_DLLS:rts_game> $<TARGET_FILE_DIR:rts_game>
        COMMAND_EXPAND_LISTS)
endif()
