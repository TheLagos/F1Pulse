add_executable(f1_telemetry_tests TestMain.cpp RaceLoaderTests.cpp)
target_link_libraries(f1_telemetry_tests PRIVATE f1::telemetry doctest::doctest f1_warnings)

add_test(NAME telemetry.loader COMMAND f1_telemetry_tests --test-suite=loader)
set_tests_properties(telemetry.loader PROPERTIES LABELS unit)
