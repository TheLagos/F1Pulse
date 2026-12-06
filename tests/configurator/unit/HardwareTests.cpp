#include "ConfigFixture.hpp"
#include "configurator/HardwareInspector.hpp"
#include "configurator/ResourceBudget.hpp"
#include "doctest.h"

#include <array>
#include <sstream>

#ifdef __linux__
#include "GgufFixture.hpp"
#include "configurator/HardwareInspectorDetail.hpp"

#include <dirent.h>
#endif

using namespace f1_pulse::config;
using namespace f1_pulse::config::test;

#ifdef __linux__
namespace
{
namespace fs = std::filesystem;

auto mount_id(const fs::path& path) -> uint64_t
{
    const auto close_directory = [](DIR* directory) { closedir(directory); };
    const std::unique_ptr<DIR, decltype(close_directory)> directory(opendir(path.c_str()));
    REQUIRE(directory);
    std::ifstream fdinfo("/proc/self/fdinfo/" + std::to_string(dirfd(directory.get())));
    for (std::string line; std::getline(fdinfo, line);)
    {
        if (line.starts_with("mnt_id:"))
        {
            return std::stoull(line.substr(7));
        }
    }
    FAIL("Missing mount ID for fixture directory");
    return 0;
}

auto cgroup_probe(const fs::path& mount, const fs::path& member, uint64_t id) -> HardwareInfo
{
    // Encode the mount point the same way procfs encodes paths with whitespace or backslashes.
    std::string mount_field;
    for (const char c : mount.native())
    {
        switch (c)
        {
        case ' ':
            mount_field += "\\040";
            break;
        case '\t':
            mount_field += "\\011";
            break;
        case '\n':
            mount_field += "\\012";
            break;
        case '\\':
            mount_field += "\\134";
            break;
        default:
            mount_field += c;
            break;
        }
    }
    std::istringstream mounts(std::to_string(id) + " 1 0:20 / " + mount_field + " rw - cgroup2 cgroup rw\n");
    ConfigFixture fixture;
    const auto fds = [] { return std::distance(fs::directory_iterator("/proc/self/fd"), fs::directory_iterator{}); };
    const auto before = fds();
    detail::apply_cgroup(fixture.hardware, mounts, member);
    CHECK(fds() == before);
    return fixture.hardware;
}

void write_control(const fs::path& path, std::string_view value)
{
    std::ofstream stream(path);
    stream << value << '\n';
    stream.close();
    REQUIRE(stream.good());
}
} // namespace
#endif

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

    TEST_CASE("cgroup walk rejects an opened mount that disagrees with mountinfo")
    {
        const TempDirectory temp;
        const auto id = mount_id(temp.dir);
        write_control(temp.dir / "memory.max", "max");
        write_control(temp.dir / "cpu.max", "100000 100000");

        const auto hardware = cgroup_probe(temp.dir, "/", id + 1);
        CHECK_FALSE(hardware.effective_available_ram.has_value());
        CHECK(hardware.effective_logical_cores == 12);
    }

    TEST_CASE("cgroup walk rejects mount crossings at the member and its ancestors")
    {
        const auto root_id = mount_id("/");
        REQUIRE(mount_id("/proc") != root_id);
        for (const auto member : {"/proc", "/proc/sys"})
        {
            CAPTURE(member);
            const auto hardware = cgroup_probe("/", member, root_id);
            CHECK_FALSE(hardware.effective_available_ram.has_value());
        }
    }

    TEST_CASE("cgroup walk reads controls on the verified path and permits an absent root limit")
    {
        const TempDirectory temp;
        const auto id = mount_id(temp.dir);
        CHECK(cgroup_probe(temp.dir, "/", id).effective_available_ram == 16 * GiB);
        const auto group = temp.dir / "group";
        REQUIRE(fs::create_directories(group / "leaf"));
        write_control(group / "memory.max", std::to_string(8 * GiB));
        write_control(group / "memory.current", std::to_string(6 * GiB));
        write_control(group / "cpu.max", "300000 100000");
        write_control(group / "leaf" / "memory.max", "max");

        const auto hardware = cgroup_probe(temp.dir, "/group/leaf", id);
        CHECK(hardware.effective_available_ram == 2 * GiB);
        CHECK(hardware.process_memory_limit == 8 * GiB);
        CHECK(hardware.process_memory_usage == 6 * GiB);
        CHECK(hardware.effective_logical_cores == 3);
    }

    TEST_CASE("cgroup walk refuses linked directories and memory controls")
    {
        const TempDirectory temp;
        const auto id = mount_id(temp.dir);
        const auto group = temp.dir / "group";
        REQUIRE(fs::create_directory(group));
        fs::create_directory_symlink(group, temp.dir / "alias");
        write_control(group / "memory.max", std::to_string(8 * GiB));
        write_control(group / "usage", std::to_string(6 * GiB));
        fs::create_symlink("usage", group / "memory.current");

        CHECK_FALSE(cgroup_probe(temp.dir, "/group", id).effective_available_ram.has_value());
        REQUIRE(fs::remove(group / "memory.current"));
        write_control(group / "memory.current", std::to_string(6 * GiB));
        CHECK_FALSE(cgroup_probe(temp.dir, "/alias", id).effective_available_ram.has_value());
        REQUIRE(fs::remove(group / "memory.max"));
        fs::create_symlink("missing", group / "memory.max");
        CHECK_FALSE(cgroup_probe(temp.dir, "/group", id).effective_available_ram.has_value());
    }
#endif
}
