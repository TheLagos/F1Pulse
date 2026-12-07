add_executable(f1_services_tests InferenceServiceTests.cpp)
target_link_libraries(f1_services_tests PRIVATE f1::services doctest::doctest f1_warnings)

add_test(NAME services.inference COMMAND f1_services_tests)
set_tests_properties(services.inference PROPERTIES LABELS unit TIMEOUT 30)
