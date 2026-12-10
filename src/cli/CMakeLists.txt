find_package(Threads REQUIRED)

f1_add_module(cli_setup SOURCES Setup.cpp PRIVATE_DEPS f1::config)

add_executable(f1_pulse main.cpp)

target_compile_features(f1_pulse PRIVATE cxx_std_23)
target_link_libraries(f1_pulse PRIVATE
    f1::ai f1::cli_setup f1::config f1::services f1::assistant f1::telemetry Threads::Threads f1_warnings)
target_compile_definitions(f1_pulse PRIVATE
    F1_DEFAULT_MODEL_DIR="${PROJECT_SOURCE_DIR}/model"
    F1_DEFAULT_RACE_DIR="${PROJECT_SOURCE_DIR}/data/raw/tracinginsights/2024/British Grand Prix/Race")

if(MSVC)
    set_target_properties(f1_pulse PROPERTIES
        VS_DEBUGGER_WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}")
endif()
