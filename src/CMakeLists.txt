# Order follows the dependency graph: lower layers first.
add_subdirectory(textstream)
add_subdirectory(telemetry)
add_subdirectory(assistant)
add_subdirectory(math)
add_subdirectory(storage)
add_subdirectory(ai)
add_subdirectory(configurator)
add_subdirectory(services)
add_subdirectory(cli)

if(F1_BUILD_GUI)
    add_subdirectory(gui)
endif()
