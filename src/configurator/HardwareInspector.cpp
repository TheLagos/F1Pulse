#include "HardwareInspector.hpp"

#include <algorithm>
#include <charconv>
#include <limits>
#include <thread>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <bit>
#include <cstddef>
#elif defined(__linux__)
#include <sched.h>
#include <fstream>
#include <set>
#include <sstream>
#endif

namespace f1_pulse::config
{
namespace
{
auto trim(std::string_view text) -> std::string_view
{
    constexpr std::string_view space = " \t\r\n";
    const auto first = text.find_first_not_of(space);
    return first == std::string_view::npos ? std::string_view{}
                                           : text.substr(first, text.find_last_not_of(space) - first + 1);
}

auto unsigned_value(std::string_view text) -> std::optional<uint64_t>
{
    text = trim(text);
    if (text.empty())
    {
        return {};
    }
    uint64_t value{};
    const auto end = text.data() + text.size();
    const auto [next, error] = std::from_chars(text.data(), end, value);
    return error == std::errc{} && next == end ? std::optional{value} : std::nullopt;
}

auto cgroup_headroom(const CgroupMemoryReading& reading) -> Result<std::optional<uint64_t>>
{
    if (reading.limit && trim(*reading.limit) == "max")
    {
        return std::nullopt;
    }
    const auto limit = reading.limit.and_then(unsigned_value);
    const auto usage = reading.usage.and_then(unsigned_value);
    if (!limit || !usage)
    {
        return std::unexpected(
            ConfigError{ConfigCode::UnknownResources, "Cannot establish the cgroup memory limit and current usage."});
    }
    return *limit > *usage ? *limit - *usage : 0;
}

#ifdef _WIN32
void inspect_cpu(HardwareInfo& hardware)
{
    char name[256]{};
    DWORD bytes = sizeof(name);
    if (RegGetValueA(HKEY_LOCAL_MACHINE, "HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", "ProcessorNameString",
                     RRF_RT_REG_SZ, nullptr, name, &bytes) == ERROR_SUCCESS)
    {
        hardware.cpu_name = trim(name);
    }

    DWORD_PTR process_mask{}, system_mask{};
    if (GetActiveProcessorGroupCount() != 1 ||
        !GetProcessAffinityMask(GetCurrentProcess(), &process_mask, &system_mask) || process_mask == 0)
    {
        return;
    }
    hardware.effective_logical_cores = static_cast<uint32_t>(std::popcount(process_mask));
    DWORD size{};
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &size);
    if (size == 0)
    {
        return;
    }
    std::vector<std::byte> records(size);
    if (!GetLogicalProcessorInformationEx(
            RelationProcessorCore, reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(records.data()), &size))
    {
        return;
    }
    uint32_t physical{};
    for (DWORD offset = 0; offset < size;)
    {
        const auto* record = reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(records.data() + offset);
        if (record->Size == 0 || record->Size > size - offset)
        {
            return;
        }
        if (record->Processor.GroupCount == 1 && (record->Processor.GroupMask[0].Mask & process_mask) != 0)
        {
            ++physical;
        }
        offset += record->Size;
    }
    if (physical != 0)
    {
        hardware.effective_physical_cores = physical;
    }
}
#elif defined(__linux__)
namespace fs = std::filesystem;

auto read_line(const fs::path& path) -> std::optional<std::string>
{
    std::ifstream file(path);
    std::string line;
    return std::getline(file, line) ? std::optional{std::move(line)} : std::nullopt;
}

auto decode_mount_path(std::string_view field) -> fs::path
{
    std::string path;
    for (std::size_t i = 0; i < field.size(); ++i)
    {
        const auto octal = [](char c) { return c >= '0' && c <= '7'; };
        if (field[i] == '\\' && field.size() - i >= 4 && octal(field[i + 1]) && octal(field[i + 2]) &&
            octal(field[i + 3]))
        {
            path += static_cast<char>((field[i + 1] - '0') * 64 + (field[i + 2] - '0') * 8 + field[i + 3] - '0');
            i += 3;
            continue;
        }
        path += field[i];
    }
    return fs::path(path);
}

auto is_absolute_without_parent(const fs::path& path) -> bool
{
    return path.is_absolute() && std::ranges::find(path, fs::path("..")) == path.end();
}
} // namespace

auto resolve_cgroup(std::istream& mounts, const fs::path& member) -> std::optional<CgroupMount>
{
    if (!is_absolute_without_parent(member))
    {
        return {};
    }
    std::string line;
    std::optional<CgroupMount> best;
    std::size_t best_root_length = std::numeric_limits<std::size_t>::max();
    while (std::getline(mounts, line))
    {
        const auto separator = line.find(" - ");
        if (separator == std::string::npos || !std::string_view(line).substr(separator + 3).starts_with("cgroup2 "))
        {
            continue;
        }
        std::istringstream fields(line.substr(0, separator));
        std::string ignored, root_field, mount_field;
        if (!(fields >> ignored >> ignored >> ignored >> root_field >> mount_field))
        {
            continue;
        }
        const auto decoded_root = decode_mount_path(root_field);
        const auto decoded_mount = decode_mount_path(mount_field);
        // An inherited mount can show a root outside the process's cgroup namespace.
        if (!is_absolute_without_parent(decoded_root) || !is_absolute_without_parent(decoded_mount))
        {
            continue;
        }
        const auto root = decoded_root.lexically_normal();
        const auto mount = decoded_mount.lexically_normal();
        const auto relative = member.lexically_relative(root);
        if (!relative.empty() && *relative.begin() != ".." && root.native().size() < best_root_length)
        {
            best = CgroupMount{mount, relative == "." ? mount : (mount / relative).lexically_normal()};
            best_root_length = root.native().size();
        }
    }
    return best;
}

namespace
{
void apply_cgroup(HardwareInfo& hardware)
{
    std::ifstream memberships("/proc/self/cgroup");
    if (!memberships)
    {
        hardware.effective_available_ram.reset();
        return;
    }
    std::string line;
    while (std::getline(memberships, line) && !line.starts_with("0::"))
    {
    }
    if (!line.starts_with("0::"))
    {
        return; // No unified hierarchy. Only cgroup v2 is supported.
    }
    std::ifstream mounts("/proc/self/mountinfo");
    const auto mount = resolve_cgroup(mounts, fs::path(line.substr(3)));
    std::error_code error;
    if (!mount || !fs::is_directory(mount->directory, error))
    {
        hardware.effective_available_ram.reset();
        return;
    }

    std::optional<uint64_t> tightest;
    for (auto directory = mount->directory;; directory = directory.parent_path())
    {
        const auto limit_path = directory / "memory.max";
        if (const auto limit = read_line(limit_path))
        {
            const auto usage = trim(*limit) == "max" ? std::nullopt : read_line(directory / "memory.current");
            const CgroupMemoryReading reading{*limit, usage ? std::optional<std::string_view>{*usage} : std::nullopt};
            const auto remaining = cgroup_headroom(reading);
            if (!remaining)
            {
                hardware.effective_available_ram.reset();
            }
            else if (*remaining && (!tightest || **remaining < *tightest))
            {
                tightest = **remaining;
                hardware.process_memory_limit = unsigned_value(*limit);
                hardware.process_memory_usage = usage.and_then(unsigned_value);
            }
        }
        else
        {
            const auto status = fs::status(limit_path, error);
            if (status.type() != fs::file_type::not_found || (error && error != std::errc::no_such_file_or_directory))
            {
                hardware.effective_available_ram.reset();
            }
        }

        if (hardware.effective_logical_cores)
        {
            if (const auto cpu = read_line(directory / "cpu.max"))
            {
                std::istringstream fields(*cpu);
                std::string quota_text, period_text;
                fields >> quota_text >> period_text;
                const auto quota = unsigned_value(quota_text);
                const auto period = unsigned_value(period_text);
                if (quota && period && *period != 0)
                {
                    const auto cores = std::max<uint64_t>(1, *quota / *period);
                    hardware.effective_logical_cores =
                        static_cast<uint32_t>(std::min<uint64_t>(*hardware.effective_logical_cores, cores));
                }
            }
        }
        if (directory == mount->root)
        {
            break;
        }
    }
    if (hardware.effective_available_ram && tightest)
    {
        hardware.effective_available_ram = std::min(*hardware.effective_available_ram, *tightest);
    }
}

void inspect_cpu(HardwareInfo& hardware)
{
    std::ifstream cpuinfo("/proc/cpuinfo");
    for (std::string line; std::getline(cpuinfo, line);)
    {
        const auto separator = line.find(':');
        const std::string_view view(line);
        if (separator != std::string::npos && trim(view.substr(0, separator)) == "model name")
        {
            hardware.cpu_name = trim(view.substr(separator + 1));
            break;
        }
    }
    cpu_set_t mask;
    CPU_ZERO(&mask);
    if (sched_getaffinity(0, sizeof(mask), &mask) != 0 || CPU_COUNT(&mask) == 0)
    {
        return;
    }
    hardware.effective_logical_cores = static_cast<uint32_t>(CPU_COUNT(&mask));
    std::set<std::pair<uint64_t, uint64_t>> cores;
    for (int cpu = 0; cpu < CPU_SETSIZE; ++cpu)
    {
        if (!CPU_ISSET(cpu, &mask))
        {
            continue;
        }
        const auto topology = fs::path("/sys/devices/system/cpu") / ("cpu" + std::to_string(cpu)) / "topology";
        const auto package = read_line(topology / "physical_package_id").and_then(unsigned_value);
        const auto core = read_line(topology / "core_id").and_then(unsigned_value);
        if (!package || !core)
        {
            return;
        }
        cores.emplace(*package, *core);
    }
    hardware.effective_physical_cores = static_cast<uint32_t>(cores.size());
}
#endif
} // namespace

auto effective_ram(std::optional<uint64_t> host, std::span<const CgroupMemoryReading> cgroups) -> Result<uint64_t>
{
    if (!host)
    {
        return std::unexpected(ConfigError{ConfigCode::UnknownResources, "Host available RAM is unknown."});
    }
    for (const auto& cgroup : cgroups)
    {
        const auto remaining = cgroup_headroom(cgroup);
        if (!remaining)
        {
            return std::unexpected(remaining.error());
        }
        if (*remaining)
        {
            host = std::min(*host, **remaining);
        }
    }
    return *host;
}

auto inspect_hardware() -> HardwareInfo
{
    HardwareInfo hardware;
    if (const auto cores = std::thread::hardware_concurrency(); cores != 0)
    {
        hardware.logical_cores = cores;
    }
#ifdef _WIN32
    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    if (GlobalMemoryStatusEx(&status))
    {
        hardware.host_total_ram = status.ullTotalPhys;
        hardware.host_available_ram = status.ullAvailPhys;
        hardware.effective_available_ram = hardware.host_available_ram;
    }
    inspect_cpu(hardware);
#elif defined(__linux__)
    std::ifstream meminfo("/proc/meminfo");
    for (std::string line; std::getline(meminfo, line);)
    {
        std::istringstream fields(line);
        std::string key, size, unit;
        fields >> key >> size >> unit;
        if ((key == "MemAvailable:" || key == "MemTotal:") && unit == "kB")
        {
            const auto kib = unsigned_value(size);
            if (kib && *kib <= std::numeric_limits<uint64_t>::max() / 1024)
            {
                auto& value = key == "MemTotal:" ? hardware.host_total_ram : hardware.host_available_ram;
                value = *kib * 1024;
            }
        }
    }
    hardware.effective_available_ram = hardware.host_available_ram;
    inspect_cpu(hardware);
    apply_cgroup(hardware);
    if (hardware.effective_physical_cores && hardware.effective_logical_cores)
    {
        hardware.effective_physical_cores =
            std::min(*hardware.effective_physical_cores, *hardware.effective_logical_cores);
    }
#endif
    return hardware;
}
} // namespace f1_pulse::config
