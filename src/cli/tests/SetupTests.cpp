#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"

#include "cli/Setup.hpp"
#include "config/ConfigAdvisor.hpp"
#include "config/tests/ConfigFixture.hpp"
#include "config/tests/GgufFixture.hpp"

#include <sstream>

namespace ai = f1_pulse::ai;
namespace cli = f1_pulse::cli;
namespace config = f1_pulse::config;
namespace fixture = config::test;

namespace
{
class FakeEngine final : public ai::IAIEngine
{
  public:
    auto init(const ai::EngineConfig& config) -> std::expected<void, ai::EngineError> override
    {
        ++calls;
        received = config;
        return std::unexpected(ai::EngineError{ai::EngineErrorCode::ContextCreationFailed, "fixture init error"});
    }

    auto embed(std::string_view) -> std::expected<std::vector<float>, ai::EngineError> override
    {
        return std::unexpected(ai::EngineError{ai::EngineErrorCode::NotInitialized, "fixture"});
    }

    auto infer(std::string_view, const ai::CallbackFunction&, std::stop_token, const ai::SamplingParams&)
        -> void override
    {
    }

    auto is_ready() const noexcept -> bool override
    {
        return false;
    }

    int calls{};
    ai::EngineConfig received;
};

class NoReadBuffer final : public std::streambuf
{
  public:
    bool read{};

  private:
    auto underflow() -> int_type override
    {
        read = true;
        return traits_type::eof();
    }
};
} // namespace

TEST_CASE("A27 UTF-8 paths with spaces survive selection and EOF cancels")
{
    const std::u8string value = u8"Rennstrecke \u017D test.gguf";
    std::string input_bytes(value.begin(), value.end());
    std::istringstream input(input_bytes + "\n");
    std::ostringstream output;
    const auto selected = cli::select_model({}, "default.gguf", true, input, output);
    REQUIRE(selected.has_value());
    REQUIRE(selected->has_value());
    CHECK(**selected == std::filesystem::path(value));
    std::istringstream eof;
    const auto cancelled = cli::select_model({}, "default.gguf", true, eof, output);
    REQUIRE(cancelled.has_value());
    CHECK_FALSE(cancelled->has_value());
}

TEST_CASE("A28 explicit positional path bypasses wizard input")
{
    NoReadBuffer buffer;
    std::istream input(&buffer);
    std::ostringstream output;
    const std::filesystem::path positional = "passed model.gguf";
    const auto selected = cli::select_model(positional, "default.gguf", false, input, output);
    REQUIRE(selected.has_value());
    REQUIRE(selected->has_value());
    CHECK(**selected == positional);
    CHECK_FALSE(buffer.read);
    CHECK(output.str().empty());
}

TEST_CASE("A29 a successful recommendation reaches init once and returns its failure")
{
    const fixture::ConfigFixture f;
    const auto recommendation = config::recommend(f.model, f.hardware, f.backend);
    REQUIRE(recommendation.has_value());
    FakeEngine engine;
    const auto result = cli::initialize_once(engine, recommendation->config);
    CHECK(engine.calls == 1);
    REQUIRE_FALSE(result.has_value());
    CHECK(result.error().message == "fixture init error");
}

TEST_CASE("A02 and A06 CLI rejects unsafe RAM before engine init")
{
    const fixture::TempDirectory temp;
    const auto model = temp.dir / "valid.gguf";
    fixture::write_gguf(model, fixture::MetadataFixture::Valid);
    fixture::ConfigFixture f;
    FakeEngine engine;
    for (const auto ram : {std::optional<uint64_t>{0}, std::optional<uint64_t>{}})
    {
        f.hardware.effective_available_ram = ram;
        NoReadBuffer buffer;
        std::istream input(&buffer);
        std::ostringstream output;
        std::ostringstream errors;
        CHECK(cli::run_setup(engine, model, {}, false, f.hardware, f.backend, input, output, errors) ==
              cli::StartupStatus::Failed);
        CHECK(engine.calls == 0);
        CHECK_FALSE(buffer.read);
        CHECK_FALSE(errors.str().empty());
    }
}

TEST_CASE("A29 positional startup reports failure without retries or claiming success")
{
    const fixture::TempDirectory temp;
    const auto model = temp.dir / "valid.gguf";
    fixture::write_gguf(model, fixture::MetadataFixture::Valid);
    const fixture::ConfigFixture f;
    FakeEngine engine;
    NoReadBuffer buffer;
    std::istream input(&buffer);
    std::ostringstream output;
    std::ostringstream errors;
    CHECK(cli::run_setup(engine, model, {}, false, f.hardware, f.backend, input, output, errors) ==
          cli::StartupStatus::Failed);
    CHECK(engine.calls == 1);
    CHECK_FALSE(buffer.read);
    CHECK(errors.str().find("fixture init error") != std::string::npos);
    CHECK(output.str().find("Model loaded") == std::string::npos);
}
