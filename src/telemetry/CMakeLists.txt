add_library(f1_nlohmann_json INTERFACE)
target_include_directories(f1_nlohmann_json SYSTEM INTERFACE "${PROJECT_SOURCE_DIR}/third_party/nlohmann")

f1_add_module(telemetry
    SOURCES RaceLoader.cpp LapMetrics.cpp Names.cpp DistanceSeries.cpp Track.cpp
    PRIVATE_DEPS f1_nlohmann_json)
