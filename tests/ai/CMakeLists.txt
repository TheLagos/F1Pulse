add_executable(f1_ai_engine_guard_tests EngineGuardTests.cpp)
target_link_libraries(f1_ai_engine_guard_tests PRIVATE f1::ai doctest::doctest f1_warnings)

add_test(NAME ai.engine.guards COMMAND f1_ai_engine_guard_tests)
set_tests_properties(ai.engine.guards PROPERTIES LABELS unit)
