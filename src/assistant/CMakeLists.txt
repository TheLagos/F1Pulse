f1_add_module(assistant
    SOURCES PromptFormat.cpp TelemetryContext.cpp Conversation.cpp
    PUBLIC_DEPS f1::telemetry)
