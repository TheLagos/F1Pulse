#include "ConfigFixture.hpp"
#include "configurator/ConfigValidator.hpp"
#include "doctest.h"

using namespace f1_pulse::config;
using namespace f1_pulse::config::test;

TEST_SUITE("validator")
{
    TEST_CASE("A15 nine manual threads are refused")
    {
        const ConfigFixture f;
        const auto result = validate(f.model, f.hardware, f.backend, {f.model.path, 1024, 0, 9});
        REQUIRE_FALSE(result.has_value());
        CHECK(result.error().code == ConfigCode::InvalidOverride);
    }

    TEST_CASE("A18 invalid manual contexts are rejected explicitly")
    {
        ConfigFixture f;
        f.model.training_context = 3000;
        for (const auto context : {0U, 512U, 4097U, 3001U})
        {
            const auto result = validate(f.model, f.hardware, f.backend, {f.model.path, context, 0, 4});
            REQUIRE_FALSE(result.has_value());
            CHECK(result.error().code == ConfigCode::InvalidOverride);
        }
        for (const auto value : {"tokens", "-1", "4294967296", "1024junk"})
        {
            const auto result = parse_preferences(value, {}, {});
            REQUIRE_FALSE(result.has_value());
            CHECK(result.error().code == ConfigCode::InvalidOverride);
        }
    }

    TEST_CASE("A19 valid manual values are preserved")
    {
        ConfigFixture f;
        for (const auto context : {1024U, 3000U, 4096U})
        {
            const auto result = validate(f.model, f.hardware, f.backend, {f.model.path, context, 0, 7});
            REQUIRE(result.has_value());
            CHECK(result->config.context_size == context);
            CHECK(result->config.threads == 7);
        }
        const auto parsed = parse_preferences("3000", "7", "0");
        REQUIRE(parsed.has_value());
        CHECK(parsed->context == 3000);
        CHECK(parsed->threads == 7);
        CHECK(parsed->gpu_mode == GpuMode::Cpu);
        f.hardware.effective_logical_cores = 2;
        const auto above_capacity = validate(f.model, f.hardware, f.backend, {f.model.path, 1024, 0, 3});
        REQUIRE_FALSE(above_capacity.has_value());
        CHECK(above_capacity.error().code == ConfigCode::InvalidOverride);
    }

    TEST_CASE("A20 manual full GPU cannot bypass RAM or GPU checks")
    {
        ConfigFixture f;
        const auto device = f.backend.devices.front();
        const auto candidate = f1_pulse::ai::EngineConfig{f.model.path, 1024, -1, 4};
        f.backend.devices.clear();
        for (const auto free_bytes : {std::optional<uint64_t>{}, std::optional<uint64_t>{3 * GiB}})
        {
            CHECK_FALSE(validate(f.model, f.hardware, f.backend, candidate).has_value());
            f.backend.devices = {device};
            f.backend.devices.front().free_bytes = free_bytes;
        }
        CHECK_FALSE(validate(f.model, f.hardware, f.backend, candidate).has_value());
        f.backend.devices = {device};
        f.hardware.effective_available_ram = 8 * GiB;
        const auto result = validate(f.model, f.hardware, f.backend, candidate);
        REQUIRE_FALSE(result.has_value());
        CHECK(result.error().code == ConfigCode::InsufficientResources);
    }

    TEST_CASE("A21 CPU is accepted and partial or other negative layers are refused")
    {
        const ConfigFixture f;
        const auto cpu = validate(f.model, f.hardware, f.backend, {f.model.path, 1024, 0, 4});
        REQUIRE(cpu.has_value());
        CHECK(cpu->config.gpu_layers == 0);
        for (const auto layers : {1, 99, -2})
        {
            const auto result = validate(f.model, f.hardware, f.backend, {f.model.path, 1024, layers, 4});
            REQUIRE_FALSE(result.has_value());
            CHECK(result.error().code == ConfigCode::InvalidOverride);
        }
    }
}
