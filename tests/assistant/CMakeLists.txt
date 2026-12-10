add_executable(f1_assistant_tests TestMain.cpp PromptFormatTests.cpp TelemetryContextTests.cpp)
target_link_libraries(f1_assistant_tests PRIVATE f1::assistant doctest::doctest f1_warnings)

add_test(NAME assistant.prompt COMMAND f1_assistant_tests --test-suite=prompt)
set_tests_properties(assistant.prompt PROPERTIES LABELS unit)

add_test(NAME assistant.context COMMAND f1_assistant_tests --test-suite=context)
set_tests_properties(assistant.context PROPERTIES LABELS unit)
