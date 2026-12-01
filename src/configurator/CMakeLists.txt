f1_add_module(config
    SOURCES ResourceBudget.cpp ConfigValidator.cpp ConfigAdvisor.cpp HardwareInspector.cpp
            BackendInspector.cpp ModelInspector.cpp
    PRIVATE_DEPS ggml)

if(F1_GPU_BACKEND STREQUAL "VULKAN")
    target_compile_definitions(f1_config PRIVATE F1_CONFIG_VULKAN)
    target_link_libraries(f1_config PRIVATE Vulkan::Vulkan)
endif()
