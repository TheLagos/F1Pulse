add_executable(f1_config_tests TestMain.cpp AdvisorTests.cpp ValidatorTests.cpp HardwareTests.cpp BackendTests.cpp
    ModelTests.cpp ModelPreflightTests.cpp)
target_compile_features(f1_config_tests PRIVATE cxx_std_23)
target_link_libraries(f1_config_tests PRIVATE f1::config doctest::doctest f1_warnings ggml)

if(F1_GPU_BACKEND STREQUAL "CPU")
    target_sources(f1_config_tests PRIVATE BackendProbeTests.cpp)
endif()

foreach(suite IN ITEMS advisor validator hardware backend model)
    add_test(NAME config.${suite} COMMAND f1_config_tests --test-suite=${suite})
endforeach()
