#include "ConfigFixture.hpp"
#include "GgufFixture.hpp"
#include "SetupFixture.hpp"
#include "cli/Setup.hpp"

#ifdef _WIN32
#include "cli/WindowsConsole.hpp"
#include <memory>
#endif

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

TEST_CASE("retry prompt EOF cancels after inspection or initialization fails")
{
    const fixture::TempDirectory temp;
    const auto model = temp.dir / "valid.gguf";
    fixture::write_gguf(model, fixture::MetadataFixture::Valid);
    const fixture::ConfigFixture f;
    for (const bool accepts_model : {false, true})
    {
        CAPTURE(accepts_model);
        const auto path = accepts_model ? model : temp.dir / "missing.gguf";
        FakeEngine engine;
        std::istringstream input(accepts_model ? "\na\n" : "\n");
        std::ostringstream output;
        std::ostringstream errors;
        CHECK(cli::run_setup(engine, {}, path, true, f.hardware, f.backend, input, output, errors) ==
              cli::StartupStatus::Cancelled);
        CHECK(output.str().find("[R] Reconfigure") != std::string::npos);
        CHECK(engine.calls == (accepts_model ? 1 : 0));
        CHECK_FALSE(errors.str().empty());
    }
}

TEST_CASE("Metal startup with unknown effective RAM fails before loading")
{
    const fixture::TempDirectory temp;
    const auto model = temp.dir / "valid.gguf";
    fixture::write_gguf(model, fixture::MetadataFixture::Valid);
    const f1_pulse::config::HardwareInfo hardware;
    const f1_pulse::config::BackendInfo backend{{{f1_pulse::config::DeviceKind::SharedGpu, "Apple GPU"}}};
    FakeEngine engine;
    NoReadBuffer buffer;
    std::istream input(&buffer);
    std::ostringstream output;
    std::ostringstream errors;
    CHECK(cli::run_setup(engine, model, {}, false, hardware, backend, input, output, errors) ==
          cli::StartupStatus::Failed);
    CHECK(errors.str().find("Effective available RAM is unknown.") != std::string::npos);
    CHECK(engine.calls == 0);
    CHECK_FALSE(buffer.read);
}

#ifdef _WIN32
TEST_CASE("Windows console detection rejects the NUL character device")
{
    const auto handle = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                                    FILE_ATTRIBUTE_NORMAL, nullptr);
    REQUIRE(handle != INVALID_HANDLE_VALUE);
    const std::unique_ptr<void, decltype(&CloseHandle)> device(handle, CloseHandle);
    CHECK(GetFileType(device.get()) == FILE_TYPE_CHAR);
    CHECK_FALSE(cli::is_console_handle(device.get()));
    CHECK_FALSE(cli::is_console_handle(INVALID_HANDLE_VALUE));
}
#endif
