#include "ConfigFixture.hpp"
#include "configurator/HardwareInspector.hpp"
#include "configurator/ResourceBudget.hpp"
#include "doctest.h"

#include <array>

using namespace f1_pulse::config;
using namespace f1_pulse::config::test;

TEST_SUITE("hardware")
{
    TEST_CASE("A11 a finite cgroup caps available host RAM by its remaining headroom")
    {
        const std::array limits{CgroupMemoryReading{"max", {}}, CgroupMemoryReading{"8589934592", "6442450944"}};
        const auto result = effective_ram(16 * GiB, limits);
        REQUIRE(result.has_value());
        CHECK(*result == 2 * GiB);
        ConfigFixture f;
        f.hardware.effective_available_ram = *result;
        const auto assessed = assess_resources(f.model, f.hardware, f.backend);
        REQUIRE_FALSE(assessed.has_value());
        CHECK(assessed.error().code == ConfigCode::InsufficientResources);
    }

    TEST_CASE("A12 unlimited cgroup respects host availability")
    {
        const std::array limits{CgroupMemoryReading{"max\n", {}}};
        const auto result = effective_ram(16 * GiB, limits);
        REQUIRE(result.has_value());
        CHECK(*result == 16 * GiB);
    }

    TEST_CASE("A13 finite cap with unreadable or invalid usage is unknown")
    {
        for (const auto usage : {std::optional<std::string_view>{}, std::optional<std::string_view>{"-1"},
                                 std::optional<std::string_view>{"18446744073709551616"}})
        {
            const std::array limits{CgroupMemoryReading{"8589934592", usage}};
            const auto result = effective_ram(16 * GiB, limits);
            REQUIRE_FALSE(result.has_value());
            CHECK(result.error().code == ConfigCode::UnknownResources);
        }
    }

    TEST_CASE("visible ancestor caps are applied and over-limit usage saturates")
    {
        const std::array limits{CgroupMemoryReading{"8589934592", "1"},
                                CgroupMemoryReading{"5368709120", "5368709121"}};
        const auto result = effective_ram(16 * GiB, limits);
        REQUIRE(result.has_value());
        CHECK(*result == 0);
    }
}
