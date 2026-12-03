#include "ConfigFixture.hpp"
#include "configurator/BackendInspector.hpp"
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
