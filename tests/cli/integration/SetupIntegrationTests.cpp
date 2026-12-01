#include "ConfigFixture.hpp"
#include "GgufFixture.hpp"
#include "SetupFixture.hpp"
#include "cli/Setup.hpp"

#include <sstream>

namespace cli = f1_pulse::cli;
namespace fixture = f1_pulse::config::test;

using cli::test::FakeEngine;
using cli::test::NoReadBuffer;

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
