#include "ConfigFixture.hpp"
#include "configurator/BackendInspector.hpp"
#include "configurator/BackendInspectorDetail.hpp"
#include "configurator/ConfigAdvisor.hpp"
#include "configurator/ConfigValidator.hpp"
#include "configurator/ResourceBudget.hpp"
#include "doctest.h"

using namespace f1_pulse::config;
using namespace f1_pulse::config::test;

TEST_SUITE("backend")
{
    TEST_CASE("trustworthy VRAM preserves known zero")
    {
        const auto device = normalize_device({DeviceKind::DedicatedGpu, "GPU", 0, 8 * GiB, true});
        CHECK(device.kind == DeviceKind::DedicatedGpu);
        CHECK(device.free_bytes == 0);
        CHECK(device.total_bytes == 8 * GiB);
    }

    TEST_CASE("ambiguous or implausible free VRAM is unknown")
    {
        for (const auto& raw : {RawDeviceReading{DeviceKind::DedicatedGpu, "GPU", 8 * GiB, 8 * GiB, false},
                                RawDeviceReading{DeviceKind::DedicatedGpu, "GPU", 9 * GiB, 8 * GiB, true},
                                RawDeviceReading{DeviceKind::DedicatedGpu, "GPU", 0, 0, true},
                                RawDeviceReading{DeviceKind::SharedGpu, "iGPU", 4 * GiB, 8 * GiB, true}})
        {
            CHECK_FALSE(normalize_device(raw).free_bytes.has_value());
        }
    }

    TEST_CASE("Vulkan host-buffer owner is eligible at a nonzero inventory index")
    {
        ConfigFixture fixture;
        const int host_buffer_device{};
        const auto kind = detail::classify_dedicated_vulkan_device(&host_buffer_device, &host_buffer_device);
        fixture.backend.devices = {{DeviceKind::Cpu, "CPU"},
                                   normalize_device({kind, "Vulkan0", 12 * GiB, 16 * GiB, true})};

        const auto recommended = recommend(fixture.model, fixture.hardware, fixture.backend);
        REQUIRE(recommended.has_value());
        CHECK(recommended->config.gpu_layers == -1);

        const f1_pulse::ai::EngineConfig full_gpu{fixture.model.path, 4096, -1, 4};
        const auto validated = validate(fixture.model, fixture.hardware, fixture.backend, full_gpu);
        REQUIRE(validated.has_value());
        CHECK(validated->config.gpu_layers == -1);

        const auto final_gpu = assess_gpu_budget(fixture.backend, recommended->resources.required);
        REQUIRE(final_gpu.device_index.has_value());
        CHECK(*final_gpu.device_index == 1);
    }

    TEST_CASE("Vulkan GPU offload requires a matching host-buffer owner")
    {
        ConfigFixture fixture;
        const int selected_device{};
        const int other_device{};
        const int* host_buffer_device = nullptr;
        SUBCASE("host buffers belong to another Vulkan device")
        {
            host_buffer_device = &other_device;
        }
        SUBCASE("the host-buffer device is missing")
        {
        }

        const auto kind = detail::classify_dedicated_vulkan_device(&selected_device, host_buffer_device);
        fixture.backend.devices = {{DeviceKind::Cpu, "CPU"},
                                   {DeviceKind::SharedGpu, "Vulkan0"},
                                   normalize_device({kind, "Vulkan1", 12 * GiB, 16 * GiB, true})};

        const auto recommended = recommend(fixture.model, fixture.hardware, fixture.backend);
        REQUIRE(recommended.has_value());
        CHECK(recommended->config.gpu_layers == 0);
        CHECK(recommended->resources.gpu_reason == GpuReason::UnverifiedAccelerator);

        const auto final_gpu = assess_gpu_budget(fixture.backend, recommended->resources.required);
        CHECK(final_gpu.device_index == std::unexpected(GpuReason::UnverifiedAccelerator));

        const f1_pulse::ai::EngineConfig full_gpu{fixture.model.path, 4096, -1, 4};
        const auto validated = validate(fixture.model, fixture.hardware, fixture.backend, full_gpu);
        REQUIRE_FALSE(validated.has_value());
        CHECK(validated.error().code == ConfigCode::InvalidOverride);
    }

    TEST_CASE("fresh VRAM must fit the same estimate after reserve")
    {
        ConfigFixture fixture;
        const auto approved = assess_resources(fixture.model, fixture.hardware, fixture.backend);
        REQUIRE(approved.has_value());
        REQUIRE(approved->gpu_reason == GpuReason::Fits);
        const auto required = estimate_model_bytes(fixture.model.file_bytes);
        REQUIRE(required.has_value());
        REQUIRE(*required == approved->required);

        auto& available = fixture.backend.devices.front().free_bytes;
        constexpr uint64_t exact_fit = 8'842'579'728; // 7 GiB required after the rounded-up 15% reserve.
        available = exact_fit;
        const auto exact = assess_gpu_budget(fixture.backend, *required);
        REQUIRE(exact.device_index.has_value());
        CHECK(*exact.device_index == 0);
        REQUIRE(exact.vram.has_value());
        CHECK(exact.vram->budget == *required);

        for (const auto free_bytes : {exact_fit - 1, uint64_t{0}})
        {
            available = free_bytes;
            const auto insufficient = assess_gpu_budget(fixture.backend, *required);
            REQUIRE_FALSE(insufficient.device_index.has_value());
            CHECK(insufficient.device_index.error() == GpuReason::InsufficientVram);
        }

        available.reset();
        const auto unknown = assess_gpu_budget(fixture.backend, *required);
        REQUIRE_FALSE(unknown.device_index.has_value());
        CHECK(unknown.device_index.error() == GpuReason::UnknownVram);
        CHECK_FALSE(unknown.vram.has_value());
    }
}
