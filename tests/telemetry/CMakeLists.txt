add_executable(f1_telemetry_tests TestMain.cpp RaceLoaderTests.cpp LapMetricsTests.cpp LocalSmokeTests.cpp
    DistanceSeriesTests.cpp TrackTests.cpp)
target_link_libraries(f1_telemetry_tests PRIVATE f1::telemetry doctest::doctest f1_warnings)

add_test(NAME telemetry.loader COMMAND f1_telemetry_tests --test-suite=loader)
set_tests_properties(telemetry.loader PROPERTIES LABELS unit)

add_test(NAME telemetry.metrics COMMAND f1_telemetry_tests --test-suite=metrics)
set_tests_properties(telemetry.metrics PROPERTIES LABELS unit)

add_test(NAME telemetry.series COMMAND f1_telemetry_tests --test-suite=series)
set_tests_properties(telemetry.series PROPERTIES LABELS unit)

add_test(NAME telemetry.track COMMAND f1_telemetry_tests --test-suite=track)
set_tests_properties(telemetry.track PROPERTIES LABELS unit)
