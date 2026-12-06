#pragma once

#include "ConfigTypes.hpp"

#include <iosfwd>
#include <string_view>

namespace f1_pulse::config
{
auto inspect_model(const std::filesystem::path& path) -> Result<ModelInfo>;

#ifdef _WIN32
namespace detail
{
using WindowsPathCheck = bool (*)(const std::filesystem::path&);

auto is_direct_local_volume(std::wstring_view device_target) -> bool;
auto is_local_windows_model_path(const std::filesystem::path& absolute_path, WindowsPathCheck is_local_drive,
                                 WindowsPathCheck is_plain_directory) -> bool;
} // namespace detail
#elif defined(__linux__)
namespace detail
{
enum class LinuxFilesystem
{
    Local,
    Network,
    Unknown,
};

auto classify_linux_filesystem(std::istream& mountinfo, std::string_view mount_id) -> LinuxFilesystem;
} // namespace detail
#endif
} // namespace f1_pulse::config
