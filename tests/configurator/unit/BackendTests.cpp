#include "ConfigFixture.hpp"
#include "configurator/BackendInspector.hpp"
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
}
