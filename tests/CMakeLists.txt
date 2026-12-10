add_executable(rts_tests
    main.cpp
    test_fixed.cpp
    test_flowfield.cpp
    test_combat.cpp
    test_air.cpp
    test_naval.cpp
    test_nations.cpp
    test_soldier_ai.cpp
    test_determinism.cpp
    test_economy.cpp
    test_ai.cpp
    test_assets.cpp
    test_net.cpp
    test_teams.cpp
)
target_link_libraries(rts_tests PRIVATE rts::sim rts::net rts::assets doctest::doctest)
target_compile_definitions(rts_tests PRIVATE RTS_ASSET_DIR="${PROJECT_SOURCE_DIR}/assets")
rts_set_warnings(rts_tests)
add_test(NAME rts_tests COMMAND rts_tests)
