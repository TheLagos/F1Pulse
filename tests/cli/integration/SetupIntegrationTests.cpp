#include "ConfigFixture.hpp"
#include "GgufFixture.hpp"
#include "SetupFixture.hpp"
#include "cli/Setup.hpp"

#ifdef _WIN32
#include "cli/WindowsConsole.hpp"
#include <memory>
#endif

#include <fstream>
#include <sstream>
#include <string_view>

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

TEST_CASE("setup checks minimum RAM before inspecting malformed metadata")
{
    const fixture::TempDirectory temp;
    const auto model = temp.dir / "malformed.gguf";
    {
        std::ofstream file(model, std::ios::binary);
        file << "not a GGUF";
        REQUIRE(file.good());
    }
    fixture::ConfigFixture f;
    for (const auto available :
         {std::optional<uint64_t>{}, std::optional<uint64_t>{3 * fixture::GiB},
          std::optional<uint64_t>{3 * fixture::GiB + 1}, std::optional<uint64_t>{3 * fixture::GiB + 2}})
    {
        CAPTURE(available.has_value());
        CAPTURE(available.value_or(0));
        f.hardware.effective_available_ram = available;
        FakeEngine engine;
        NoReadBuffer buffer;
        std::istream input(&buffer);
        std::ostringstream output;
        std::ostringstream errors;
        CHECK(cli::run_setup(engine, model, {}, false, f.hardware, f.backend, input, output, errors) ==
              cli::StartupStatus::Failed);
        const auto diagnostic = errors.str();
        if (!available)
        {
            CHECK(diagnostic.find("Effective available RAM is unknown.") != std::string::npos);
        }
        else if (*available < 3 * fixture::GiB + 2)
        {
            CHECK(diagnostic.find("Insufficient available RAM after reserve.") != std::string::npos);
            CHECK(diagnostic.find("Invalid or truncated GGUF metadata") == std::string::npos);
        }
        else
        {
            CHECK(diagnostic.find("Invalid or truncated GGUF metadata") != std::string::npos);
        }
        CHECK(engine.calls == 0);
        CHECK_FALSE(buffer.read);
    }
}

TEST_CASE("reconfiguration uses fresh RAM and backend readings")
{
    const fixture::TempDirectory temp;
    const auto model = temp.dir / "valid.gguf";
    fixture::write_gguf(model, fixture::MetadataFixture::Valid);
    const fixture::ConfigFixture f;
    for (const bool recovers : {true, false})
    {
        CAPTURE(recovers);
        int probes = 0;
        std::optional<uint64_t> available;
        const auto read_resources = [&]
        {
            const bool first = ++probes == 1;
            auto hardware = f.hardware;
            if (first == recovers)
            {
                hardware.effective_available_ram = 3 * fixture::GiB;
            }
            available = hardware.effective_available_ram;
            auto backends = first ? f.backend : f1_pulse::config::BackendInfo{};
            return cli::SetupResources{hardware, std::move(backends)};
        };
        FakeEngine engine;
        std::istringstream input(recovers ? "\nr\n\na\nq\n" : "\na\nr\n\nq\n");
        std::ostringstream output;
        std::ostringstream errors;
        CHECK(cli::run_setup(
                  engine, {}, model, true, read_resources, [&] { return available; }, input, output, errors) ==
              cli::StartupStatus::Failed);
        CHECK(probes == 2);
        CHECK(engine.calls == 1);
        CHECK(engine.received.gpu_layers == (recovers ? 0 : -1));
        CHECK(output.str().find("[A] Accept") != std::string::npos);
        CHECK(errors.str().find("Insufficient available RAM after reserve.") != std::string::npos);
    }
}

TEST_CASE("wizard uses effective RAM sampled after model path input")
{
    const fixture::TempDirectory temp;
    const auto valid = temp.dir / "valid.gguf";
    const auto malformed = temp.dir / "malformed.gguf";
    fixture::write_gguf(valid, fixture::MetadataFixture::Valid);
    {
        std::ofstream file(malformed, std::ios::binary);
        file << "not a GGUF";
        REQUIRE(file.good());
    }

    constexpr auto sufficient = 16 * fixture::GiB;
    constexpr auto insufficient = 3 * fixture::GiB;
    constexpr auto minimum_fit_only = insufficient + 2;
    constexpr std::string_view insufficient_diagnostic = "Insufficient available RAM after reserve.";
    struct Case
    {
        std::string_view name;
        uint64_t initial;
        std::optional<uint64_t> refreshed;
        bool valid_model;
        int init_calls;
        std::string_view diagnostic;
    };
    const Case cases[]{
        {"RAM drops", sufficient, insufficient, false, 0, insufficient_diagnostic},
        {"RAM recovers", insufficient, sufficient, true, 1, "fixture init error"},
        {"RAM unknown", sufficient, std::nullopt, false, 0, "Effective available RAM is unknown."},
        {"RAM unchanged", sufficient, sufficient, true, 1, "fixture init error"},
        {"minimum fits but model does not", sufficient, minimum_fit_only, true, 0, insufficient_diagnostic},
    };
    for (const auto& test : cases)
    {
        CAPTURE(test.name);
        fixture::ConfigFixture f;
        f.hardware.effective_available_ram = test.initial;
        FakeEngine engine;
        std::istringstream input(test.init_calls != 0 ? "\na\nq\n" : "\nq\n");
        std::ostringstream output;
        std::ostringstream errors;
        int refreshes = 0;
        const auto read_resources = [&]
        {
            CHECK(input.tellg() == std::streampos{0});
            return cli::SetupResources{f.hardware, f.backend};
        };
        const auto read_ram = [&]
        {
            ++refreshes;
            CHECK(input.tellg() == std::streampos{refreshes == 1 ? 1 : 3});
            return test.refreshed;
        };
        const auto& model = test.valid_model ? valid : malformed;
        CHECK(cli::run_setup(engine, {}, model, true, read_resources, read_ram, input, output, errors) ==
              cli::StartupStatus::Failed);
        CHECK(refreshes == (test.init_calls != 0 ? 2 : 1));
        CHECK(engine.calls == test.init_calls);
        CHECK(errors.str().find(test.diagnostic) != std::string::npos);
        CHECK(errors.str().find("Invalid or truncated GGUF metadata") == std::string::npos);
        CHECK((output.str().find("[A] Accept") != std::string::npos) == (test.init_calls != 0));
        CHECK(output.str().find(test.initial == sufficient ? "Effective available RAM: 16.00 GiB"
                                                           : "Effective available RAM: 3.00 GiB") != std::string::npos);
    }
}

TEST_CASE("wizard validates refreshed effective RAM after Accept and before init")
{
    const fixture::TempDirectory temp;
    const auto model = temp.dir / "valid.gguf";
    fixture::write_gguf(model, fixture::MetadataFixture::Valid);
    const fixture::ConfigFixture f;
    for (const auto at_accept : {std::optional<uint64_t>{3 * fixture::GiB}, std::optional<uint64_t>{}})
    {
        CAPTURE(at_accept.has_value());
        FakeEngine engine;
        std::istringstream input("\na\nq\n");
        std::ostringstream output;
        std::ostringstream errors;
        int refreshes = 0;
        const auto read_ram = [&]() -> std::optional<uint64_t>
        {
            ++refreshes;
            CHECK(engine.calls == 0);
            if (input.tellg() == std::streampos{3})
            {
                CHECK(output.str().find("[A] Accept") != std::string::npos);
                CHECK(output.str().find("Loading model:") == std::string::npos);
                return at_accept;
            }
            CHECK(input.tellg() == std::streampos{1});
            return f.hardware.effective_available_ram;
        };
        CHECK(cli::run_setup(
                  engine, {}, model, true, [&] { return cli::SetupResources{f.hardware, f.backend}; }, read_ram, input,
                  output, errors) == cli::StartupStatus::Failed);
        CHECK(refreshes == 2);
        CHECK(engine.calls == 0);
        CHECK(output.str().find("[R] Reconfigure") != std::string::npos);
        const auto diagnostic =
            at_accept ? "Insufficient available RAM after reserve." : "Effective available RAM is unknown.";
        CHECK(errors.str().find(diagnostic) != std::string::npos);
        CHECK(errors.str().find("fixture init error") == std::string::npos);
    }
}

TEST_CASE("positional startup validates refreshed effective RAM before init without prompting")
{
    const fixture::TempDirectory temp;
    const auto model = temp.dir / "valid.gguf";
    fixture::write_gguf(model, fixture::MetadataFixture::Valid);
    const fixture::ConfigFixture f;
    std::optional<uint64_t> refreshed;
    SUBCASE("effective RAM becomes insufficient")
    {
        refreshed = 3 * fixture::GiB;
    }
    SUBCASE("effective RAM becomes unknown")
    {
    }

    FakeEngine engine;
    NoReadBuffer buffer;
    std::istream input(&buffer);
    std::ostringstream output;
    std::ostringstream errors;
    int refreshes = 0;
    const auto read_ram = [&]
    {
        ++refreshes;
        CHECK(engine.calls == 0);
        CHECK((output.str().find("Mode: ") != std::string::npos) == (refreshes == 2));
        return refreshes == 1 ? f.hardware.effective_available_ram : refreshed;
    };

    CHECK(cli::run_setup(
              engine, model, {}, true, [&] { return cli::SetupResources{f.hardware, f.backend}; }, read_ram, input,
              output, errors) == cli::StartupStatus::Failed);
    CHECK(refreshes == 2);
    CHECK(engine.calls == 0);
    CHECK_FALSE(buffer.read);
    CHECK(output.str().find("GGUF path (") == std::string::npos);
    CHECK(output.str().find("[A] Accept") == std::string::npos);
    CHECK(output.str().find("[R] Reconfigure") == std::string::npos);
    CHECK(output.str().find("Loading model:") == std::string::npos);
    const auto diagnostic =
        refreshed ? "Insufficient available RAM after reserve." : "Effective available RAM is unknown.";
    CHECK(errors.str().find(diagnostic) != std::string::npos);
}

TEST_CASE("unattended startup uses refreshed RAM before inspecting GGUF metadata")
{
    const fixture::TempDirectory temp;
    const auto valid = temp.dir / "valid.gguf";
    const auto malformed = temp.dir / "malformed.gguf";
    fixture::write_gguf(valid, fixture::MetadataFixture::Valid);
    {
        std::ofstream file(malformed, std::ios::binary);
        file << "not a GGUF";
        REQUIRE(file.good());
    }

    constexpr auto sufficient = 16 * fixture::GiB;
    constexpr auto insufficient = 3 * fixture::GiB;
    struct Case
    {
        uint64_t initial;
        std::optional<uint64_t> refreshed;
        std::string_view diagnostic;
        int init_calls;
    };
    const Case cases[]{
        {sufficient, insufficient, "Insufficient available RAM after reserve.", 0},
        {sufficient, std::nullopt, "Effective available RAM is unknown.", 0},
        {insufficient, sufficient, "fixture init error", 1},
    };
    for (const bool positional : {true, false})
    {
        for (const auto& test : cases)
        {
            CAPTURE(positional);
            CAPTURE(test.diagnostic);
            fixture::ConfigFixture f;
            f.hardware.effective_available_ram = test.initial;
            FakeEngine engine;
            NoReadBuffer buffer;
            std::istream input(&buffer);
            std::ostringstream output, errors;
            int refreshes = 0;
            const auto read_ram = [&]
            {
                ++refreshes;
                return test.refreshed;
            };
            const auto& model = test.init_calls != 0 ? valid : malformed;
            CHECK(cli::run_setup(
                      engine, positional ? std::optional{model} : std::nullopt, model, positional,
                      [&] { return cli::SetupResources{f.hardware, f.backend}; }, read_ram, input, output,
                      errors) == cli::StartupStatus::Failed);
            CHECK(refreshes == (test.init_calls != 0 ? 2 : 1));
            CHECK(engine.calls == test.init_calls);
            CHECK_FALSE(buffer.read);
            CHECK(errors.str().find(test.diagnostic) != std::string::npos);
            CHECK(errors.str().find("Invalid or truncated GGUF metadata") == std::string::npos);
            CHECK((output.str().find("GGUF ") != std::string::npos) == (test.init_calls != 0));
        }
    }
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
