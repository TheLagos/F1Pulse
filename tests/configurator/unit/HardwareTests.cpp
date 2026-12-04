#include "ConfigFixture.hpp"
#include "configurator/HardwareInspector.hpp"
#include "configurator/ResourceBudget.hpp"
#include "doctest.h"

#include <array>
#include <sstream>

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

#ifdef __linux__
    TEST_CASE("cgroup mount roots with parent components cannot map a namespace member")
    {
        for (const auto root : {"/..", "/\\056\\056", "/a/../b"})
        {
            CAPTURE(root);
            const auto member = std::string_view(root) == "/a/../b" ? "/b" : "/";
            std::istringstream mounts(std::string("20 1 0:20 ") + root + " /ancestor rw - cgroup2 cgroup rw\n");
            CHECK_FALSE(resolve_cgroup(mounts, member).has_value());
        }
    }

    TEST_CASE("cgroup mapping skips unreliable roots and keeps valid escaped paths")
    {
        std::istringstream mounts("20 1 0:20 /.. /ancestor rw - cgroup2 cgroup rw\n"
                                  "21 1 0:21 /job..name /valid\\040mount rw - cgroup2 cgroup rw\n");
        const auto match = resolve_cgroup(mounts, "/job..name/child");
        REQUIRE(match.has_value());
        CHECK(match->root == "/valid mount");
        CHECK(match->directory == "/valid mount/child");
    }
#endif
}
