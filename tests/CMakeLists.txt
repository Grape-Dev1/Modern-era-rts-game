add_executable(rts_tests
    main.cpp
    test_fixed.cpp
    test_flowfield.cpp
    test_determinism.cpp
)
target_link_libraries(rts_tests PRIVATE rts::sim doctest::doctest)
rts_set_warnings(rts_tests)
add_test(NAME rts_tests COMMAND rts_tests)
