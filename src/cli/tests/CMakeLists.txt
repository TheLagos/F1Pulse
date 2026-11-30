add_executable(f1_cli_setup_tests SetupTests.cpp)
target_compile_features(f1_cli_setup_tests PRIVATE cxx_std_23)
target_link_libraries(f1_cli_setup_tests PRIVATE f1::cli_setup f1::config doctest::doctest f1_warnings ggml)
add_test(NAME cli.setup COMMAND f1_cli_setup_tests)
