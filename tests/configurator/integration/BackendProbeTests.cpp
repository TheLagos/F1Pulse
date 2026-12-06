#include "configurator/BackendInspector.hpp"
#include "configurator/ResourceBudget.hpp"
#include "doctest.h"

#include <algorithm>

using namespace f1_pulse::config;

TEST_SUITE("backend")
{
    TEST_CASE("CPU preset exposes a CPU and cannot select an accelerator")
    {
        const auto inventory = inspect_backends();
        CHECK(
            std::ranges::any_of(inventory.devices, [](const auto& device) { return device.kind == DeviceKind::Cpu; }));
        CHECK_FALSE(verified_gpu_index(inventory).has_value());
    }
}
