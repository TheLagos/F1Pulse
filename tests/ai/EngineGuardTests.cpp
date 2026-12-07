#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"

#include "ai/LlamaEngine.hpp"

#include <expected>
#include <filesystem>
#include <stop_token>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace
{
namespace ai = f1_pulse::ai;

TEST_CASE("B01 pre-stopped inference reports cancellation before other guards")
{
    ai::LlamaEngine engine;
    std::stop_source stop;
    REQUIRE(stop.request_stop());
    std::vector<ai::GenerationEvent> events;
    const ai::CallbackFunction record = [&](const ai::GenerationEvent& event) { events.push_back(event); };

    REQUIRE_NOTHROW(engine.infer("", record, stop.get_token(), {}));
    REQUIRE(events.size() == 1);
    CHECK(std::holds_alternative<ai::Cancelled>(events.front()));
}

TEST_CASE("B02 inference distinguishes empty input from an uninitialized engine")
{
    ai::LlamaEngine engine;
    const std::stop_source stop;
    const std::pair<std::string_view, ai::EngineErrorCode> cases[] = {
        {"", ai::EngineErrorCode::EmptyInput},
        {"prompt", ai::EngineErrorCode::NotInitialized},
    };
    for (const auto& [prompt, expected_code] : cases)
    {
        CAPTURE(prompt);
        std::vector<ai::GenerationEvent> events;
        const ai::CallbackFunction record = [&](const ai::GenerationEvent& event) { events.push_back(event); };

        REQUIRE_NOTHROW(engine.infer(prompt, record, stop.get_token(), {}));
        REQUIRE(events.size() == 1);
        REQUIRE(std::holds_alternative<ai::Failed>(events.front()));
        CHECK(std::get<ai::Failed>(events.front()).error.code == expected_code);
    }
}

TEST_CASE("B03 a missing model file leaves the engine uninitialized")
{
    ai::LlamaEngine engine;
    CHECK_FALSE(engine.is_ready());

    const ai::EngineConfig config{.model_path = "f1pulse-engine-guards-missing.gguf"};
    REQUIRE_FALSE(std::filesystem::exists(config.model_path));

    std::expected<void, ai::EngineError> result;
    REQUIRE_NOTHROW(result = engine.init(config));
    REQUIRE_FALSE(result.has_value());
    CHECK(result.error().code == ai::EngineErrorCode::ModelFileNotFound);
    CHECK_FALSE(engine.is_ready());
}
} // namespace
