# Qt Quick desktop application. Configured only when F1_BUILD_GUI is ON.
qt_standard_project_setup(REQUIRES 6.8)

# Qt bin directory (DLLs and platform plugins) for running from the build tree.
set(F1_QT_BIN_DIR "$<TARGET_FILE_DIR:Qt6::Core>")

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
target_link_libraries(f1_pulse_gui PRIVATE Qt6::Quick Qt6::QuickControls2 f1_warnings)

set_target_properties(f1_pulse_gui PROPERTIES WIN32_EXECUTABLE TRUE)

if(MSVC)
    set_target_properties(f1_pulse_gui PROPERTIES
        VS_DEBUGGER_WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
        VS_DEBUGGER_ENVIRONMENT "PATH=${F1_QT_BIN_DIR};%PATH%")
endif()
