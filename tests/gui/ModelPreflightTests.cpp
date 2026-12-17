#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "ConfigFixture.hpp"
#include "GgufFixture.hpp"
#include "SetupFixture.hpp"
#include "cli/Setup.hpp"
#include "doctest.h"
#include "gui/ModelPreflight.hpp"

#include <filesystem>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace
{
namespace cli = f1_pulse::cli;
namespace config = f1_pulse::config;
namespace fixture = f1_pulse::config::test;
namespace gui = f1_pulse::gui;
using cli::test::FakeEngine;
using fixture::GiB;

auto probe_for(const fixture::ConfigFixture& f) -> gui::HostProbe
{
    return {[&f] { return f.hardware; }, [&f] { return f.backend; },
            [&f] { return f.hardware.effective_available_ram; }};
}

/// A minimal GGUF with the given architecture and its context and block metadata.
void write_architecture_gguf(const std::filesystem::path& path, const std::string& architecture,
                             std::uint32_t context = 8192)
{
    const std::unique_ptr<gguf_context, decltype(&gguf_free)> gguf(gguf_init_empty(), gguf_free);
    REQUIRE(gguf);
    gguf_set_val_str(gguf.get(), "general.architecture", architecture.c_str());
    gguf_set_val_u32(gguf.get(), (architecture + ".context_length").c_str(), context);
    gguf_set_val_u32(gguf.get(), (architecture + ".block_count").c_str(), 32);
    gguf_set_val_u32(gguf.get(), "general.file_type", 15);
    const auto utf8 = path.u8string();
    REQUIRE(gguf_write_to_file(gguf.get(), std::string(utf8.begin(), utf8.end()).c_str(), true));
}

/// The configuration cli::run_setup hands to the engine for the same inputs, without prompts or overrides.
auto cli_configuration(const std::filesystem::path& model, const fixture::ConfigFixture& f)
    -> f1_pulse::ai::EngineConfig
{
    FakeEngine engine;
    std::istringstream input;
    std::ostringstream output;
    std::ostringstream errors;
    // FakeEngine refuses init, so the setup ends Failed after recording the validated configuration.
    CHECK(cli::run_setup(engine, model, {}, false, f.hardware, f.backend, input, output, errors) ==
          cli::StartupStatus::Failed);
    REQUIRE(engine.calls == 1);
    return engine.received;
}
} // namespace

TEST_SUITE("preflight")
{
    TEST_CASE("without overrides the GUI loader validates the same profile as cli::run_setup")
    {
        const fixture::TempDirectory temp;
        const auto model = temp.dir / "valid.gguf";
        fixture::write_gguf(model, fixture::MetadataFixture::Valid);

        fixture::ConfigFixture with_gpu;
        fixture::ConfigFixture cpu_only;
        cpu_only.backend.devices.clear();
        fixture::ConfigFixture unknown_cores;
        unknown_cores.backend.devices.clear();
        unknown_cores.hardware.effective_logical_cores.reset();
        unknown_cores.hardware.effective_physical_cores.reset();
        fixture::ConfigFixture tight_ram;
        tight_ram.backend.devices.clear();
        tight_ram.hardware.effective_available_ram = 4 * GiB;
        tight_ram.hardware.effective_logical_cores = 4;
        tight_ram.hardware.effective_physical_cores = 2;

        for (const auto* f : {&with_gpu, &cpu_only, &unknown_cores, &tight_ram})
        {
            const auto expected = cli_configuration(model, *f);

            FakeEngine engine;
            const auto loaded = gui::load_model(engine, gui::ModelRequest{model, 0, 0}, probe_for(*f));
            REQUIRE(engine.calls == 1);
            REQUIRE_FALSE(loaded.has_value()); // FakeEngine refuses init after receiving the configuration
            CHECK(loaded.error().kind == gui::LoadErrorKind::LoadFailed);
            CHECK(engine.received.model_path == expected.model_path);
            CHECK(engine.received.context_size == expected.context_size);
            CHECK(engine.received.gpu_layers == expected.gpu_layers);
            CHECK(engine.received.threads == expected.threads);
            CHECK(engine.received.enable_embeddings == expected.enable_embeddings);

            const auto configured = gui::configure_model(gui::ModelRequest{model, 0, 0}, probe_for(*f));
            REQUIRE(configured.has_value());
            CHECK(configured->config.context_size == expected.context_size);
            CHECK(configured->config.threads == expected.threads);
        }
    }

    TEST_CASE("the request's context and threads replace the recommendation")
    {
        const fixture::TempDirectory temp;
        const auto model = temp.dir / "valid.gguf";
        fixture::write_gguf(model, fixture::MetadataFixture::Valid);
        fixture::ConfigFixture f;
        f.backend.devices.clear();

        const auto configured = gui::configure_model(gui::ModelRequest{model, 4096, 2}, probe_for(f));
        REQUIRE(configured.has_value());
        CHECK(configured->config.context_size == 4096);
        CHECK(configured->config.threads == 2);
        CHECK(gui::describe_configuration(*configured).find("Context: 4096 tokens | Threads: 2") != std::string::npos);
    }

    TEST_CASE("an override the configurator rejects is LoadFailed with its reason")
    {
        const fixture::TempDirectory temp;
        const auto model = temp.dir / "small-context.gguf";
        write_architecture_gguf(model, "llama", 2048);
        fixture::ConfigFixture f;
        f.backend.devices.clear();

        FakeEngine engine;
        const auto loaded = gui::load_model(engine, gui::ModelRequest{model, 4096, 0}, probe_for(f));
        REQUIRE_FALSE(loaded.has_value());
        CHECK(loaded.error().kind == gui::LoadErrorKind::LoadFailed);
        CHECK(loaded.error().detail.find("Context") != std::string::npos);
        CHECK(engine.calls == 0);

        const auto threads = gui::configure_model(gui::ModelRequest{model, 0, 99}, probe_for(f));
        REQUIRE_FALSE(threads.has_value());
        CHECK(threads.error().kind == gui::LoadErrorKind::LoadFailed);
    }

    TEST_CASE("a model that is not llama is UnsupportedModel and never reaches the engine")
    {
        const fixture::TempDirectory temp;
        const auto model = temp.dir / "qwen.gguf";
        write_architecture_gguf(model, "qwen2");
        const fixture::ConfigFixture f;

        FakeEngine engine;
        const auto loaded = gui::load_model(engine, gui::ModelRequest{model, 0, 0}, probe_for(f));
        REQUIRE_FALSE(loaded.has_value());
        CHECK(loaded.error().kind == gui::LoadErrorKind::UnsupportedModel);
        CHECK(loaded.error().detail.find("qwen2") != std::string::npos);
        CHECK_FALSE(loaded.error().required.has_value());
        CHECK(engine.calls == 0);
    }

    TEST_CASE("a RAM refusal is NotEnoughMemory with the required and available bytes")
    {
        const fixture::TempDirectory temp;
        const auto model = temp.dir / "valid.gguf";
        fixture::write_gguf(model, fixture::MetadataFixture::Valid);
        fixture::ConfigFixture f;
        f.backend.devices.clear();
        f.hardware.effective_available_ram = 2 * GiB + GiB / 2; // below the 2 GiB reserve plus 1 GiB overhead

        FakeEngine engine;
        const auto loaded = gui::load_model(engine, gui::ModelRequest{model, 0, 0}, probe_for(f));
        REQUIRE_FALSE(loaded.has_value());
        CHECK(loaded.error().kind == gui::LoadErrorKind::NotEnoughMemory);
        REQUIRE(loaded.error().available.has_value());
        CHECK(*loaded.error().available == 2 * GiB + GiB / 2);
        REQUIRE(loaded.error().required.has_value());
        // The figure the check compares with the free RAM: the estimate for this file (1.2 x its size plus 1 GiB, not
        // a one-byte minimum) plus the reserve, which is its 2 GiB floor at 2.5 GiB free.
        const auto file_bytes = std::filesystem::file_size(model);
        const auto estimate = file_bytes / 5 * 6 + ((file_bytes % 5) * 6 + 4) / 5 + GiB;
        CHECK(*loaded.error().required == estimate + 2 * GiB);
        CHECK(*loaded.error().required > *loaded.error().available);
        CHECK_FALSE(loaded.error().detail.empty());
        CHECK(engine.calls == 0);
    }

    // Item 11: a missing file says so and names the full path the app looked at.
    TEST_CASE("a missing file is ModelNotFound and its detail is the full path")
    {
        const fixture::TempDirectory temp;
        fixture::ConfigFixture f;
        f.backend.devices.clear();

        FakeEngine engine;
        const auto path = temp.dir / "missing.gguf";
        const auto missing = gui::load_model(engine, gui::ModelRequest{path, 0, 0}, probe_for(f));
        REQUIRE_FALSE(missing.has_value());
        CHECK(missing.error().kind == gui::LoadErrorKind::ModelNotFound);
        const auto utf8 = path.u8string();
        CHECK(missing.error().detail == std::string(utf8.begin(), utf8.end()));
        CHECK(engine.calls == 0);
    }

    TEST_CASE("a relative model path resolves from the executable folder, then the repository root")
    {
        const fixture::TempDirectory temp;
        const auto exe_dir = temp.dir / "bin";
        const auto repo_root = temp.dir / "repo";
        std::filesystem::create_directories(exe_dir / "model");
        std::filesystem::create_directories(repo_root / "model");
        const std::vector<std::filesystem::path> dirs{exe_dir, repo_root};
        const auto relative = std::filesystem::path("model") / "a.gguf";

        SUBCASE("absolute paths stay as they are")
        {
            CHECK(gui::resolve_model_path(temp.dir / "x.gguf", dirs) == temp.dir / "x.gguf");
        }
        SUBCASE("found next to the executable")
        {
            fixture::write_gguf(exe_dir / relative, fixture::MetadataFixture::Valid);
            fixture::write_gguf(repo_root / relative, fixture::MetadataFixture::Valid);
            CHECK(gui::resolve_model_path(relative, dirs) == exe_dir / relative);
        }
        SUBCASE("found under the repository root only")
        {
            fixture::write_gguf(repo_root / relative, fixture::MetadataFixture::Valid);
            CHECK(gui::resolve_model_path(relative, dirs) == repo_root / relative);
        }
        SUBCASE("found nowhere: the executable folder's path, so the error names a full path")
        {
            CHECK(gui::resolve_model_path(relative, dirs) == exe_dir / relative);
        }
        SUBCASE("no folders to search: unchanged")
        {
            CHECK(gui::resolve_model_path(relative, {}) == relative);
        }
    }

    TEST_CASE("unknown RAM and an engine failure are LoadFailed with the reason")
    {
        const fixture::TempDirectory temp;
        const auto model = temp.dir / "valid.gguf";
        fixture::write_gguf(model, fixture::MetadataFixture::Valid);
        fixture::ConfigFixture f;
        f.backend.devices.clear();

        FakeEngine engine;
        const auto failed = gui::load_model(engine, gui::ModelRequest{model, 0, 0}, probe_for(f));
        REQUIRE_FALSE(failed.has_value());
        CHECK(failed.error().kind == gui::LoadErrorKind::LoadFailed);
        CHECK(failed.error().detail.find("fixture init error") != std::string::npos);
        CHECK(engine.calls == 1);

        f.hardware.effective_available_ram.reset();
        const auto unknown = gui::configure_model(gui::ModelRequest{model, 0, 0}, probe_for(f));
        REQUIRE_FALSE(unknown.has_value());
        CHECK(unknown.error().kind == gui::LoadErrorKind::LoadFailed);
    }
}
