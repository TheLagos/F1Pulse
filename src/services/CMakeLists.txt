find_package(Threads REQUIRED)

f1_add_module(services
    SOURCES InferenceService.cpp
    PUBLIC_DEPS f1::ai
    PRIVATE_DEPS Threads::Threads)
