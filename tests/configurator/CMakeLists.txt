add_executable(f1_config_tests
    TestMain.cpp
    unit/AdvisorTests.cpp
    unit/ValidatorTests.cpp
    unit/HardwareTests.cpp
    unit/BackendTests.cpp
    integration/ModelTests.cpp
    integration/ModelPreflightTests.cpp)
target_compile_features(f1_config_tests PRIVATE cxx_std_23)
target_include_directories(f1_config_tests PRIVATE support)
target_link_libraries(f1_config_tests PRIVATE f1::config doctest::doctest f1_warnings ggml)

set(backend_labels unit)
if(F1_GPU_BACKEND STREQUAL "CPU")
    target_sources(f1_config_tests PRIVATE integration/BackendProbeTests.cpp)
    list(APPEND backend_labels integration)
endif()

foreach(suite IN ITEMS advisor validator hardware backend model)
    add_test(NAME config.${suite} COMMAND f1_config_tests --test-suite=${suite})
endforeach()

set_tests_properties(config.advisor config.validator config.hardware PROPERTIES LABELS unit)
set_tests_properties(config.backend PROPERTIES LABELS "${backend_labels}")
set_tests_properties(config.model PROPERTIES LABELS integration)
