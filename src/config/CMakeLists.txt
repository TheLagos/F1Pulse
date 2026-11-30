f1_add_module(config
    SOURCES ResourceBudget.cpp ConfigValidator.cpp ConfigAdvisor.cpp HardwareInspector.cpp
            BackendInspector.cpp ModelInspector.cpp
    PRIVATE_DEPS ggml)
