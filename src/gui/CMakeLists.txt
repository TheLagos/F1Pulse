# Qt Quick desktop application. Configured only when F1_BUILD_GUI is ON.
qt_standard_project_setup(REQUIRES 6.8)

# Qt bin directory (DLLs and platform plugins) for running from the build tree.
set(F1_QT_BIN_DIR "$<TARGET_FILE_DIR:Qt6::Core>")

# QObject controllers shared by the application and tests/gui. QtCore and QtConcurrent only, no QML module.
qt_add_library(f1_gui_core STATIC ChatBridge.cpp TelemetryController.cpp)
target_include_directories(f1_gui_core PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_compile_features(f1_gui_core PUBLIC cxx_std_23)
target_link_libraries(f1_gui_core
    PUBLIC Qt6::Core Qt6::Concurrent f1::ai f1::services f1::telemetry
    PRIVATE f1::assistant f1_warnings)

qt_add_executable(f1_pulse_gui main.cpp)

set(f1_gui_qml_files qml/Main.qml qml/Theme.qml)
set_source_files_properties(qml/Theme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
# Serve every QML file from the module root so they share one implicit import.
foreach(qml_file IN LISTS f1_gui_qml_files)
    get_filename_component(qml_name "${qml_file}" NAME)
    set_source_files_properties(${qml_file} PROPERTIES QT_RESOURCE_ALIAS ${qml_name})
endforeach()

qt_add_qml_module(f1_pulse_gui
    URI F1Pulse
    VERSION 1.0
    QML_FILES ${f1_gui_qml_files})

target_compile_features(f1_pulse_gui PRIVATE cxx_std_23)
target_link_libraries(f1_pulse_gui PRIVATE
    Qt6::Quick Qt6::QuickControls2 f1_gui_core f1::ai f1::cli_setup f1::config f1_warnings)
target_compile_definitions(f1_pulse_gui PRIVATE
    F1_DEFAULT_MODEL_DIR="${PROJECT_SOURCE_DIR}/model"
    F1_DEFAULT_RACE_DIR="${PROJECT_SOURCE_DIR}/data/raw/tracinginsights/2024/British Grand Prix/Race")

set_target_properties(f1_pulse_gui PROPERTIES WIN32_EXECUTABLE TRUE)

if(MSVC)
    set_target_properties(f1_pulse_gui PROPERTIES
        VS_DEBUGGER_WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
        VS_DEBUGGER_ENVIRONMENT "PATH=${F1_QT_BIN_DIR};%PATH%")
endif()
