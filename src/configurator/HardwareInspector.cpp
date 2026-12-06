#include "HardwareInspectorDetail.hpp"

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
#include <fcntl.h>
#include <sched.h>
#include <array>
#include <cerrno>
#include <fstream>
#include <set>
#include <sstream>
#include <linux/magic.h>
#include <linux/openat2.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/syscall.h>
#include <unistd.h>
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

struct CgroupMountInfo
{
    CgroupMount paths;
    uint64_t id;
};

auto resolve_cgroup_mount(std::istream& mounts, const fs::path& member) -> std::optional<CgroupMountInfo>
{
    if (!is_absolute_without_parent(member))
    {
        return {};
    }
    std::string line;
    std::optional<CgroupMountInfo> best;
    std::size_t best_root_length = std::numeric_limits<std::size_t>::max();
    while (std::getline(mounts, line))
    {
        const auto separator = line.find(" - ");
        if (separator == std::string::npos || !std::string_view(line).substr(separator + 3).starts_with("cgroup2 "))
        {
            continue;
        }
        std::istringstream fields(line.substr(0, separator));
        std::string id_field, ignored, root_field, mount_field;
        if (!(fields >> id_field >> ignored >> ignored >> root_field >> mount_field))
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
            const auto id = unsigned_value(id_field);
            if (!id || *id == 0)
            {
                return {};
            }
            best = CgroupMountInfo{{mount, relative == "." ? mount : (mount / relative).lexically_normal()}, *id};
            best_root_length = root.native().size();
        }
    }
    return mounts.eof() && !mounts.bad() ? best : std::nullopt;
}

class FileDescriptor
{
  public:
    explicit FileDescriptor(int fd) : fd_(fd)
    {
    }

    ~FileDescriptor()
    {
        reset(-1);
    }

    FileDescriptor(const FileDescriptor&) = delete;
    auto operator=(const FileDescriptor&) -> FileDescriptor& = delete;

    auto get() const -> int
    {
        return fd_;
    }

    void reset(int fd)
    {
        if (fd_ != -1)
        {
            close(fd_);
        }
        fd_ = fd;
    }

  private:
    int fd_;
};

auto read_relative_file(int directory, const char* name) -> std::expected<std::string, int>
{
    // Keep controls on the verified mount, including when an individual file is overmounted.
    const struct open_how how{
        .flags = O_RDONLY | O_CLOEXEC | O_NONBLOCK, .mode = 0, .resolve = RESOLVE_NO_SYMLINKS | RESOLVE_NO_XDEV};
    const FileDescriptor file(static_cast<int>(syscall(SYS_openat2, directory, name, &how, sizeof(how))));
    if (file.get() == -1)
    {
        return std::unexpected(errno);
    }
    struct stat status{};
    if (fstat(file.get(), &status) != 0 || !S_ISREG(status.st_mode))
    {
        return std::unexpected(EIO);
    }

    // The scalar controls and directory fdinfo records are short text files.
    std::array<char, 256> buffer;
    std::size_t size = 0;
    while (size < buffer.size())
    {
        const auto count = read(file.get(), buffer.data() + size, buffer.size() - size);
        if (count == 0)
        {
            return std::string(buffer.data(), size);
        }
        if (count > 0)
        {
            size += static_cast<std::size_t>(count);
        }
        else if (errno != EINTR)
        {
            return std::unexpected(errno);
        }
    }
    return std::unexpected(EOVERFLOW);
}

auto descriptor_mount_id(int fdinfo, int directory) -> std::optional<uint64_t>
{
    const auto text = read_relative_file(fdinfo, std::to_string(directory).c_str());
    if (!text)
    {
        return {};
    }
    std::istringstream fields(*text);
    for (std::string line; std::getline(fields, line);)
    {
        constexpr std::string_view key = "mnt_id:";
        if (line.starts_with(key))
        {
            return unsigned_value(std::string_view(line).substr(key.size()));
        }
    }
    return {};
}

void apply_memory_controls(int directory, HardwareInfo& hardware, std::optional<uint64_t>& tightest)
{
    const auto limit = read_relative_file(directory, "memory.max");
    if (!limit)
    {
        // The memory controller may be absent, including at the hierarchy root.
        if (limit.error() != ENOENT)
        {
            hardware.effective_available_ram.reset();
        }
        return;
    }
    if (trim(*limit) == "max")
    {
        return;
    }
    const auto usage = read_relative_file(directory, "memory.current");
    const CgroupMemoryReading reading{*limit, usage ? std::optional<std::string_view>{*usage} : std::nullopt};
    const auto remaining = cgroup_headroom(reading);
    if (!remaining)
    {
        hardware.effective_available_ram.reset();
    }
    else if (*remaining && (!tightest || **remaining <= *tightest))
    {
        tightest = **remaining;
        hardware.process_memory_limit = unsigned_value(*limit);
        hardware.process_memory_usage = unsigned_value(*usage);
    }
}

void apply_cpu_control(int directory, HardwareInfo& hardware)
{
    if (!hardware.effective_logical_cores)
    {
        return;
    }
    if (const auto cpu = read_relative_file(directory, "cpu.max"))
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
} // namespace

auto resolve_cgroup(std::istream& mounts, const fs::path& member) -> std::optional<CgroupMount>
{
    return resolve_cgroup_mount(mounts, member).transform([](CgroupMountInfo mount) { return std::move(mount.paths); });
}

void detail::apply_cgroup(HardwareInfo& hardware, std::istream& mounts, const fs::path& member)
{
    const auto mount = resolve_cgroup_mount(mounts, member);
    if (!mount)
    {
        hardware.effective_available_ram.reset();
        return;
    }
    constexpr int directory_flags = O_PATH | O_CLOEXEC | O_DIRECTORY;
    const FileDescriptor fdinfo(open("/proc/self/fdinfo", directory_flags));
    struct statfs proc_info{};
    if (fdinfo.get() == -1 || fstatfs(fdinfo.get(), &proc_info) != 0 || proc_info.f_type != PROC_SUPER_MAGIC)
    {
        hardware.effective_available_ram.reset();
        return;
    }
    const struct open_how how{.flags = directory_flags, .mode = 0, .resolve = RESOLVE_NO_SYMLINKS};
    FileDescriptor directory(
        static_cast<int>(syscall(SYS_openat2, AT_FDCWD, mount->paths.root.c_str(), &how, sizeof(how))));

    // Anchor the walk at the selected mount and check every directory before using its controls.
    const auto relative = mount->paths.directory.lexically_relative(mount->paths.root);
    auto component = relative.begin();
    auto verified = hardware;
    std::optional<uint64_t> tightest;
    for (;;)
    {
        if (directory.get() == -1 || descriptor_mount_id(fdinfo.get(), directory.get()) != mount->id)
        {
            hardware.effective_available_ram.reset();
            return;
        }
        apply_memory_controls(directory.get(), verified, tightest);
        apply_cpu_control(directory.get(), verified);

        if (component == relative.end() || component->empty() || *component == ".")
        {
            break;
        }
        directory.reset(openat(directory.get(), component->c_str(), directory_flags | O_NOFOLLOW));
        ++component;
    }
    if (verified.effective_available_ram && tightest)
    {
        verified.effective_available_ram = std::min(*verified.effective_available_ram, *tightest);
    }
    hardware = std::move(verified);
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
    for (std::string line; std::getline(memberships, line);)
    {
        if (line.starts_with("0::"))
        {
            std::ifstream mounts("/proc/self/mountinfo");
            detail::apply_cgroup(hardware, mounts, fs::path(line.substr(3)));
            return;
        }
    }
    if (memberships.bad())
    {
        hardware.effective_available_ram.reset();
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
