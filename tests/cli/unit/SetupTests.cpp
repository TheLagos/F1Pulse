#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"

#include "ConfigFixture.hpp"
#include "SetupFixture.hpp"
#include "cli/Setup.hpp"
#include "configurator/ConfigAdvisor.hpp"

#include <sstream>

namespace cli = f1_pulse::cli;
namespace config = f1_pulse::config;
namespace fixture = config::test;

using cli::test::FakeEngine;
using cli::test::NoReadBuffer;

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
