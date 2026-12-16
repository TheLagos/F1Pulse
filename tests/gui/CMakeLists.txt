# QtTest suites for src/gui. Configured only when F1_BUILD_GUI is ON.
qt_standard_project_setup(REQUIRES 6.8)

# Qt DLLs for running tests from the build tree (no-op where Qt is on the loader path already).
set(f1_gui_test_environment "PATH=path_list_prepend:$<TARGET_FILE_DIR:Qt6::Core>")

qt_add_executable(f1_gui_bridge_tests ChatBridgeTests.cpp)
target_compile_features(f1_gui_bridge_tests PRIVATE cxx_std_23)
target_link_libraries(f1_gui_bridge_tests PRIVATE f1_gui_core Qt6::Test f1_warnings)

add_test(NAME gui.bridge COMMAND f1_gui_bridge_tests)
set_tests_properties(gui.bridge PROPERTIES
    LABELS unit
    TIMEOUT 60
    ENVIRONMENT_MODIFICATION "${f1_gui_test_environment}")

qt_add_executable(f1_gui_telemetry_tests TelemetryControllerTests.cpp)
target_compile_features(f1_gui_telemetry_tests PRIVATE cxx_std_23)
target_link_libraries(f1_gui_telemetry_tests PRIVATE f1_gui_core Qt6::Test f1_warnings)

add_test(NAME gui.telemetry COMMAND f1_gui_telemetry_tests)
set_tests_properties(gui.telemetry PROPERTIES
    LABELS unit
    TIMEOUT 60
    ENVIRONMENT_MODIFICATION "${f1_gui_test_environment}")

# TrackMap lives in the application's QML module, so the test compiles its source directly.
qt_add_executable(f1_gui_trackmap_tests TrackMapTests.cpp
    "${PROJECT_SOURCE_DIR}/src/gui/TrackMap.hpp" "${PROJECT_SOURCE_DIR}/src/gui/TrackMap.cpp")
target_compile_features(f1_gui_trackmap_tests PRIVATE cxx_std_23)
target_link_libraries(f1_gui_trackmap_tests PRIVATE f1_gui_core Qt6::Quick Qt6::Test f1_warnings)

add_test(NAME gui.trackmap COMMAND f1_gui_trackmap_tests)
set_tests_properties(gui.trackmap PROPERTIES
    LABELS unit
    TIMEOUT 60
    ENVIRONMENT_MODIFICATION "${f1_gui_test_environment}")

qt_add_executable(f1_gui_settings_tests AppSettingsTests.cpp)
target_compile_features(f1_gui_settings_tests PRIVATE cxx_std_23)
target_link_libraries(f1_gui_settings_tests PRIVATE f1_gui_core Qt6::Test f1_warnings)

add_test(NAME gui.settings COMMAND f1_gui_settings_tests)
set_tests_properties(gui.settings PROPERTIES
    LABELS unit
    TIMEOUT 60
    ENVIRONMENT_MODIFICATION "${f1_gui_test_environment}")

# The GUI model loader against cli::run_setup, with the configurator's doctest fixtures.
add_executable(f1_gui_preflight_tests ModelPreflightTests.cpp)
target_compile_features(f1_gui_preflight_tests PRIVATE cxx_std_23)
target_include_directories(f1_gui_preflight_tests PRIVATE ../cli/support ../configurator/support)
target_link_libraries(f1_gui_preflight_tests PRIVATE
    f1_gui_core f1::cli_setup f1::config doctest::doctest f1_warnings ggml)

add_test(NAME gui.preflight COMMAND f1_gui_preflight_tests)
set_tests_properties(gui.preflight PROPERTIES
    LABELS "unit;integration"
    TIMEOUT 60
    ENVIRONMENT_MODIFICATION "${f1_gui_test_environment}")

# Chart geometry (brake lanes), plain functions without Qt types.
add_executable(f1_gui_geometry_tests ChartGeometryTests.cpp)
target_compile_features(f1_gui_geometry_tests PRIVATE cxx_std_23)
target_link_libraries(f1_gui_geometry_tests PRIVATE f1_gui_core doctest::doctest f1_warnings)

add_test(NAME gui.geometry COMMAND f1_gui_geometry_tests)
set_tests_properties(gui.geometry PROPERTIES
    LABELS unit
    TIMEOUT 60
    ENVIRONMENT_MODIFICATION "${f1_gui_test_environment}")
