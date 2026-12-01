#include "ConfigFixture.hpp"
#include "configurator/ConfigAdvisor.hpp"
#include "doctest.h"

using namespace f1_pulse::config;
using namespace f1_pulse::config::test;

TEST_SUITE("advisor")
{
    TEST_CASE("A01 CPU fit with insufficient VRAM reports exact RAM figures")
    {
        ConfigFixture f;
        f.hardware.effective_available_ram = 10 * GiB;
        f.backend.devices.front().free_bytes = 3 * GiB;
        const auto result = recommend(f.model, f.hardware, f.backend);
        REQUIRE(result.has_value());
        CHECK(result->config.gpu_layers == 0);
        CHECK(result->resources.ram.reserve == 2 * GiB);
        CHECK(result->resources.ram.budget == 8 * GiB);
        CHECK(result->resources.required == 7 * GiB);
    }

    TEST_CASE("A02 insufficient RAM reports budget and shortfall")
    {
        ConfigFixture f;
        f.hardware.effective_available_ram = 8 * GiB;
        f.backend.devices.front().free_bytes = 3 * GiB;
        const auto result = recommend(f.model, f.hardware, f.backend);
        REQUIRE_FALSE(result.has_value());
        CHECK(result.error().code == ConfigCode::InsufficientResources);
        REQUIRE(result.error().memory.has_value());
        CHECK(result.error().memory->budget == 6 * GiB);
        CHECK(result.error().shortfall == GiB);
    }

    TEST_CASE("A03 one dedicated GPU fits both exact budgets")
    {
        ConfigFixture f;
        const auto result = recommend(f.model, f.hardware, f.backend);
        REQUIRE(result.has_value());
        CHECK(result->config.gpu_layers == -1);
        CHECK(result->resources.required == 7 * GiB);
        CHECK(result->resources.ram.budget == 14602888806ULL);
        REQUIRE(result->resources.vram.has_value());
        CHECK(result->resources.vram->budget == 10952166604ULL);
    }

    TEST_CASE("A04 CPU build has no exposed accelerator")
    {
        ConfigFixture f;
        f.backend.devices = {{DeviceKind::Cpu, "CPU", {}, {}}};
        const auto result = recommend(f.model, f.hardware, f.backend);
        REQUIRE(result.has_value());
        CHECK(result->config.gpu_layers == 0);
        CHECK(result->resources.gpu_reason == GpuReason::NoAccelerator);
    }

    TEST_CASE("A05 unknown free VRAM yields a distinct reason")
    {
        ConfigFixture f;
        f.backend.devices.front().free_bytes.reset();
        const auto result = recommend(f.model, f.hardware, f.backend);
        REQUIRE(result.has_value());
        CHECK(result->config.gpu_layers == 0);
        CHECK(result->resources.gpu_reason == GpuReason::UnknownVram);
        CHECK_FALSE(result->resources.vram.has_value());
    }

    TEST_CASE("A06 unknown RAM cannot yield a configuration")
    {
        ConfigFixture f;
        f.hardware.effective_available_ram.reset();
        const auto result = recommend(f.model, f.hardware, f.backend);
        REQUIRE_FALSE(result.has_value());
        CHECK(result.error().code == ConfigCode::UnknownResources);
    }

    TEST_CASE("A07 available RAM at or below reserve gives zero budget")
    {
        ConfigFixture f;
        for (const auto available : {2 * GiB, 2 * GiB - 1, uint64_t{0}})
        {
            f.hardware.effective_available_ram = available;
            const auto result = recommend(f.model, f.hardware, f.backend);
            REQUIRE_FALSE(result.has_value());
            CHECK(result.error().code == ConfigCode::InsufficientResources);
            REQUIRE(result.error().memory.has_value());
            CHECK(result.error().memory->budget == 0);
        }
    }

    TEST_CASE("A08 RAM budget is inclusive to the byte")
    {
        ConfigFixture f;
        f.model.file_bytes = 5;
        f.hardware.effective_available_ram = 3 * GiB + 6;
        const auto equal = recommend(f.model, f.hardware, f.backend);
        REQUIRE(equal.has_value());
        CHECK(equal->resources.required == equal->resources.ram.budget);
        f.hardware.effective_available_ram = 3 * GiB + 5;
        const auto over = recommend(f.model, f.hardware, f.backend);
        REQUIRE_FALSE(over.has_value());
        CHECK(over.error().shortfall == 1);
    }

    TEST_CASE("A09 VRAM budget is inclusive to the byte")
    {
        ConfigFixture f;
        f.model.file_bytes = 5;
        f.backend.devices.front().free_bytes = 2 * GiB + 6;
        const auto equal = recommend(f.model, f.hardware, f.backend);
        REQUIRE(equal.has_value());
        REQUIRE(equal->resources.vram.has_value());
        CHECK(equal->resources.required == equal->resources.vram->budget);
        CHECK(equal->config.gpu_layers == -1);
        f.backend.devices.front().free_bytes = 2 * GiB + 5;
        const auto over = recommend(f.model, f.hardware, f.backend);
        REQUIRE(over.has_value());
        CHECK(over->config.gpu_layers == 0);
        CHECK(over->resources.gpu_reason == GpuReason::InsufficientVram);
    }

    TEST_CASE("A10 overflowing byte estimate is refused")
    {
        ConfigFixture f;
        f.hardware.effective_available_ram = UINT64_MAX;
        for (const auto size : {UINT64_MAX, UINT64_MAX / 6 * 5})
        {
            f.model.file_bytes = size;
            const auto result = recommend(f.model, f.hardware, f.backend);
            REQUIRE_FALSE(result.has_value());
            CHECK(result.error().code == ConfigCode::ArithmeticOverflow);
        }
    }

    TEST_CASE("A14 unknown or zero CPU capacity uses one thread with a warning")
    {
        ConfigFixture f;
        for (const bool reported_zero : {false, true})
        {
            f.hardware.effective_logical_cores = reported_zero ? std::optional<uint32_t>{0} : std::nullopt;
            f.hardware.effective_physical_cores = f.hardware.effective_logical_cores;
            const auto result = recommend(f.model, f.hardware, f.backend);
            REQUIRE(result.has_value());
            CHECK(result->config.threads == 1);
            CHECK(result->topology_unknown);
        }
    }

    TEST_CASE("A15 auto prefers effective physical cores")
    {
        const ConfigFixture f;
        const auto result = recommend(f.model, f.hardware, f.backend);
        REQUIRE(result.has_value());
        CHECK(result->config.threads == 6);
    }

    TEST_CASE("A16 auto context is the largest supported preset within training context")
    {
        ConfigFixture f;
        for (const auto& [trained, expected] :
             {std::pair{8192U, 4096U}, std::pair{3000U, 2048U}, std::pair{1024U, 1024U}})
        {
            f.model.training_context = trained;
            const auto result = recommend(f.model, f.hardware, f.backend);
            REQUIRE(result.has_value());
            CHECK(result->config.context_size == expected);
        }
        f.model.training_context = 512;
        const auto result = recommend(f.model, f.hardware, f.backend);
        REQUIRE_FALSE(result.has_value());
        CHECK(result.error().code == ConfigCode::UnsupportedModel);
    }

    TEST_CASE("A17 unknown training context is refused")
    {
        ConfigFixture f;
        f.model.training_context.reset();
        const auto result = recommend(f.model, f.hardware, f.backend);
        REQUIRE_FALSE(result.has_value());
        CHECK(result.error().code == ConfigCode::UnsupportedModel);
    }

    TEST_CASE("A22 separate GPUs never form a combined budget")
    {
        ConfigFixture f;
        f.backend.devices.push_back({DeviceKind::DedicatedGpu, "Second GPU", 12 * GiB, 16 * GiB});
        const auto result = recommend(f.model, f.hardware, f.backend);
        REQUIRE(result.has_value());
        CHECK(result->config.gpu_layers == 0);
        CHECK(result->resources.gpu_reason == GpuReason::MultipleDevices);
    }

    TEST_CASE("A23 shared memory GPU is ineligible")
    {
        ConfigFixture f;
        f.backend.devices.front().kind = DeviceKind::SharedGpu;
        const auto result = recommend(f.model, f.hardware, f.backend);
        REQUIRE(result.has_value());
        CHECK(result->config.gpu_layers == 0);
        CHECK(result->resources.gpu_reason == GpuReason::SharedMemory);
    }

    TEST_CASE("A30 GPU uncertainty cannot bypass insufficient RAM")
    {
        ConfigFixture f;
        f.hardware.effective_available_ram = 8 * GiB;
        f.backend.devices.front().free_bytes.reset();
        const auto result = recommend(f.model, f.hardware, f.backend);
        REQUIRE_FALSE(result.has_value());
        CHECK(result.error().code == ConfigCode::InsufficientResources);
        f.hardware.effective_available_ram.reset();
        const auto unknown = recommend(f.model, f.hardware, f.backend);
        REQUIRE_FALSE(unknown.has_value());
        CHECK(unknown.error().code == ConfigCode::UnknownResources);
    }
}
