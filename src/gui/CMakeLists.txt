# Qt Quick desktop application. Configured only when F1_BUILD_GUI is ON.
qt_standard_project_setup(REQUIRES 6.8)

# Qt bin directory (DLLs and platform plugins) for running from the build tree.
set(F1_QT_BIN_DIR "$<TARGET_FILE_DIR:Qt6::Core>")

# QObject controllers shared by the application and tests/gui. QtCore and QtConcurrent only, no QML module.
qt_add_library(f1_gui_core STATIC AppSettings.cpp ChartGeometry.cpp ChatBridge.cpp ChatMessageModel.cpp
    ModelPreflight.cpp TelemetryController.cpp)
target_include_directories(f1_gui_core PUBLIC "${PROJECT_SOURCE_DIR}/src")
target_compile_features(f1_gui_core PUBLIC cxx_std_23)
target_link_libraries(f1_gui_core
    PUBLIC Qt6::Core Qt6::Concurrent f1::ai f1::assistant f1::services f1::telemetry
    PRIVATE f1::cli_setup f1::config f1_warnings)

qt_add_executable(f1_pulse_gui main.cpp)
if(WIN32)
    target_sources(f1_pulse_gui PRIVATE f1_pulse_gui.rc) # executable icon
endif()
# Window and taskbar icon, set with QGuiApplication::setWindowIcon from :/assets/app_icon_1024.png.
qt_add_resources(f1_pulse_gui "app_icon" PREFIX "/" FILES assets/app_icon_1024.png)
# Inter (SIL OFL 1.1, Cyrillic included) with its licence, loaded by main.cpp as the application font.
qt_add_resources(f1_pulse_gui "fonts" PREFIX "/" FILES fonts/InterVariable.ttf fonts/OFL.txt)

set(f1_gui_qml_files qml/Main.qml qml/Theme.qml qml/LeftPanel.qml qml/ChartsPanel.qml qml/ChatView.qml
    qml/TopBar.qml qml/IconButton.qml qml/ValueText.qml qml/Block.qml qml/SectionLabel.qml
    qml/SelectorField.qml qml/ListPopup.qml qml/SettingsView.qml qml/TextButton.qml
    qml/InlineCard.qml qml/ContextSheet.qml qml/Clipboard.qml qml/LinkButton.qml)
set_source_files_properties(qml/Theme.qml PROPERTIES QT_QML_SINGLETON_TYPE TRUE)
# Serve every QML file from the module root so they share one implicit import.
foreach(qml_file IN LISTS f1_gui_qml_files)
    get_filename_component(qml_name "${qml_file}" NAME)
    set_source_files_properties(${qml_file} PROPERTIES QT_RESOURCE_ALIAS ${qml_name})
endforeach()

# Images ship inside the executable, served as assets/<name> next to the QML files. The SVGs are drawn by the
# qsvg image plugin (Qt6::Svg), which windeployqt copies next to the executable.
set(f1_gui_assets qml/assets/chat.svg qml/assets/settings.svg qml/assets/logo.svg)
foreach(asset IN LISTS f1_gui_assets)
    get_filename_component(asset_name "${asset}" NAME)
    set_source_files_properties(${asset} PROPERTIES QT_RESOURCE_ALIAS assets/${asset_name})
endforeach()

qt_add_qml_module(f1_pulse_gui
    URI F1Pulse
    VERSION 1.0
    DEPENDENCIES QtQuick # lets qmllint resolve TraceChart's QQuickPaintedItem base
    SOURCES TraceChart.hpp TraceChart.cpp TrackMap.hpp TrackMap.cpp QmlTypes.hpp
    QML_FILES ${f1_gui_qml_files}
    RESOURCES ${f1_gui_assets})

target_compile_features(f1_pulse_gui PRIVATE cxx_std_23)
target_link_libraries(f1_pulse_gui PRIVATE
    Qt6::Quick Qt6::QuickControls2 Qt6::Svg f1_gui_core f1::ai f1::config f1_warnings)
target_compile_definitions(f1_pulse_gui PRIVATE
    F1_APP_VERSION="v0.2" # the settings footer and the brand pill
    F1_GPU_BACKEND_NAME="${F1_GPU_BACKEND}" # llama.cpp backend of this build, shown in the settings footer
    F1_DEFAULT_MODEL_DIR="${PROJECT_SOURCE_DIR}/model"
    F1_DEFAULT_RACE_DIR="${PROJECT_SOURCE_DIR}/data/raw/tracinginsights/2024/British Grand Prix/Race")

set_target_properties(f1_pulse_gui PROPERTIES WIN32_EXECUTABLE TRUE)

# MSVC reports C4702 (unreachable code) inside Qt's own header templates (qmetatype.h, qvariant.h,
# qjsengine.h) when optimizing the C++ that qmlcachegen generates from QML files. Silence that one warning
# in those generated files only; every hand-written source keeps the full f1_warnings set.
if(MSVC)
    set(f1_gui_generated_sources "")
    foreach(qml_file IN LISTS f1_gui_qml_files)
        get_filename_component(qml_stem "${qml_file}" NAME_WE)
        list(APPEND f1_gui_generated_sources
            "${CMAKE_CURRENT_BINARY_DIR}/.rcc/qmlcache/f1_pulse_gui_qml/${qml_stem}_qml.cpp")
    endforeach()
    set_source_files_properties(${f1_gui_generated_sources} TARGET_DIRECTORY f1_pulse_gui
        PROPERTIES GENERATED TRUE COMPILE_OPTIONS /wd4702)
endif()

# Windows: copy the Qt runtime next to f1_pulse_gui.exe after every link, so the build folder runs
# without Qt on PATH (double-click or any shell).
if(WIN32)
    option(F1_GUI_DEPLOY "Run windeployqt after building f1_pulse_gui" ON)
    if(F1_GUI_DEPLOY)
        find_program(F1_WINDEPLOYQT windeployqt
            HINTS "${QT6_INSTALL_PREFIX}/${QT6_INSTALL_BINS}" NO_DEFAULT_PATH REQUIRED)
        add_custom_command(TARGET f1_pulse_gui POST_BUILD
            COMMAND "${F1_WINDEPLOYQT}" $<IF:$<CONFIG:Debug>,--debug,--release>
                --qmldir "${CMAKE_CURRENT_SOURCE_DIR}/qml"
                --no-translations --no-system-d3d-compiler --verbose 0
                "$<TARGET_FILE:f1_pulse_gui>"
            COMMENT "Deploying the Qt runtime next to f1_pulse_gui.exe"
            VERBATIM)
    endif()
endif()

if(MSVC)
    set_target_properties(f1_pulse_gui PROPERTIES
        VS_DEBUGGER_WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
        VS_DEBUGGER_ENVIRONMENT "PATH=${F1_QT_BIN_DIR};%PATH%")
endif()
