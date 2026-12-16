#include "ModelInspector.hpp"

#include "gguf.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#ifdef __linux__
#include <fstream>
#include <linux/magic.h>
#include <linux/openat2.h>
#include <sstream>
#include <sys/syscall.h>
#include <sys/vfs.h>
#endif

namespace f1_pulse::config
{
#ifdef _WIN32
namespace detail
{
namespace
{
auto is_unsafe_windows_component(const std::filesystem::path& component) -> bool
{
    const std::wstring_view name = component.native();
    // Win32 can trim the end of a probed prefix differently from the complete path.
    if (name.empty() || name.back() == L'.' || name.back() == L' ')
    {
        return true;
    }

    auto stem = name.substr(0, name.find(L'.'));
    const auto end = stem.find_last_not_of(L' ');
    if (end == stem.npos)
    {
        return false;
    }
    stem = stem.substr(0, end + 1);
    const auto equals = [](std::wstring_view candidate, std::wstring_view device)
    {
        return candidate.size() == device.size() &&
               CompareStringOrdinal(candidate.data(), static_cast<int>(candidate.size()), device.data(),
                                    static_cast<int>(device.size()), TRUE) == CSTR_EQUAL;
    };
    constexpr std::wstring_view devices[]{L"CON", L"PRN", L"AUX", L"NUL", L"CONIN$", L"CONOUT$"};
    return std::ranges::any_of(devices, [&](std::wstring_view device) { return equals(stem, device); }) ||
           (stem.size() == 4 && (equals(stem.substr(0, 3), L"COM") || equals(stem.substr(0, 3), L"LPT")) &&
            std::wstring_view(L"0123456789\u00B9\u00B2\u00B3").find(stem.back()) != std::wstring_view::npos);
}
} // namespace

auto is_direct_local_volume(std::wstring_view device_target) -> bool
{
    constexpr std::wstring_view local_devices[]{LR"(\Device\HarddiskVolume)", LR"(\Device\CdRom)",
                                                LR"(\Device\Floppy)"};
    return std::ranges::any_of(local_devices,
                               [&](std::wstring_view prefix)
                               {
                                   if (!device_target.starts_with(prefix))
                                   {
                                       return false;
                                   }
                                   const auto suffix = device_target.substr(prefix.size());
                                   return !suffix.empty() && suffix.find_first_not_of(L"0123456789") == suffix.npos;
                               });
}

auto is_local_windows_model_path(const std::filesystem::path& absolute_path, WindowsPathCheck is_local_drive,
                                 WindowsPathCheck is_plain_directory) -> bool
{
    const auto& name = absolute_path.native();
    const auto drive_letter = [](wchar_t ch) { return (ch >= L'A' && ch <= L'Z') || (ch >= L'a' && ch <= L'z'); };
    if (name.size() < 4 || !drive_letter(name[0]) || name[1] != L':' || (name[2] != L'\\' && name[2] != L'/') ||
        name.find(L':', 2) != name.npos)
    {
        return false;
    }
    const auto relative = absolute_path.relative_path();
    if (std::ranges::any_of(relative, is_unsafe_windows_component) || !is_local_drive(absolute_path.root_name()))
    {
        return false;
    }

    auto directory = absolute_path.root_path();
    for (const auto& component : relative.parent_path())
    {
        directory /= component;
        if (!is_plain_directory(directory))
        {
            return false;
        }
    }
    return true;
}
} // namespace detail
#elif defined(__linux__)
namespace detail
{
auto classify_linux_filesystem(std::istream& mountinfo, std::string_view mount_id) -> LinuxFilesystem
{
    if (mount_id.empty())
    {
        return LinuxFilesystem::Unknown;
    }
    for (std::string line; std::getline(mountinfo, line);)
    {
        const std::string_view record(line);
        const auto id_end = record.find(' ');
        if (record.substr(0, id_end) != mount_id)
        {
            continue;
        }
        const auto separator = record.find(" - ", id_end);
        if (separator == std::string_view::npos)
        {
            break;
        }
        const auto trailing_fields = record.substr(separator + 3);
        const auto type_end = trailing_fields.find(' ');
        if (type_end == std::string_view::npos)
        {
            break;
        }
        const auto type = trailing_fields.substr(0, type_end);
        if (type == "ext2" || type == "ext3" || type == "ext4" || type == "xfs" || type == "btrfs" || type == "tmpfs")
        {
            return LinuxFilesystem::Local;
        }
        if (type == "nfs" || type == "nfs4" || type == "smbfs" || type == "cifs" || type == "smb3" || type == "9p")
        {
            return LinuxFilesystem::Network;
        }
        break;
    }
    return LinuxFilesystem::Unknown;
}
} // namespace detail
#endif

namespace
{
// A function object, not decltype(&std::fclose): GCC drops the attributes of the libc declaration from a template
// argument and warns (-Wignored-attributes).
struct CloseFile
{
    void operator()(std::FILE* stream) const noexcept
    {
        std::fclose(stream);
    }
};
using File = std::unique_ptr<std::FILE, CloseFile>;

struct LocalFile
{
    File stream;
    uint64_t size;
};

#ifdef _WIN32
auto absolute_windows_path(const std::filesystem::path& path) -> std::optional<std::filesystem::path>
{
    const auto& name = path.native();
    const auto is_separator = [](wchar_t c) { return c == L'\\' || c == L'/'; };
    if (name.size() >= 2 && is_separator(name[0]) && is_separator(name[1]))
    {
        return std::nullopt; // UNC and device namespace paths.
    }

    const auto size = GetFullPathNameW(path.c_str(), 0, nullptr, nullptr);
    if (size == 0)
    {
        return std::nullopt;
    }
    std::wstring absolute(size, L'\0');
    const auto written = GetFullPathNameW(path.c_str(), size, absolute.data(), nullptr);
    if (written == 0 || written >= size)
    {
        return std::nullopt;
    }
    absolute.resize(written);
    return std::filesystem::path(std::move(absolute));
}

auto is_local_drive(const std::filesystem::path& drive) -> bool
{
    // Inspect the DOS-device mapping before opening any path on the volume.
    std::array<wchar_t, 512> target{};
    return QueryDosDeviceW(drive.c_str(), target.data(), static_cast<DWORD>(target.size())) != 0 &&
           detail::is_direct_local_volume(target.data());
}

auto is_plain_directory(const std::filesystem::path& path) -> bool
{
    const auto attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES &&
           (attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) == FILE_ATTRIBUTE_DIRECTORY;
}
#elif defined(__linux__)
class FileDescriptor
{
  public:
    explicit FileDescriptor(int fd) : fd_(fd)
    {
    }

    ~FileDescriptor()
    {
        if (fd_ != -1)
        {
            close(fd_);
        }
    }

    FileDescriptor(const FileDescriptor&) = delete;
    auto operator=(const FileDescriptor&) -> FileDescriptor& = delete;

    auto get() const -> int
    {
        return fd_;
    }
    void release()
    {
        fd_ = -1;
    }

  private:
    int fd_;
};

auto read_mount_id(std::istream& fdinfo) -> std::string
{
    for (std::string line; std::getline(fdinfo, line);)
    {
        std::istringstream fields(line);
        std::string key, id;
        if (fields >> key >> id && key == "mnt_id:")
        {
            return id;
        }
    }
    return {};
}

auto open_linux_model_file(const std::filesystem::path& path, const ConfigError& invalid_path) -> Result<LocalFile>
{
    // Pin the file without opening it for reading or following links in the user path.
    const struct open_how how{.flags = O_PATH | O_CLOEXEC, .mode = 0, .resolve = RESOLVE_NO_SYMLINKS};
    const FileDescriptor candidate(static_cast<int>(syscall(SYS_openat2, AT_FDCWD, path.c_str(), &how, sizeof(how))));
    struct stat original{};
    if (candidate.get() == -1 || fstat(candidate.get(), &original) != 0 || !S_ISREG(original.st_mode))
    {
        return std::unexpected(invalid_path);
    }

    const ConfigError unverified_file{ConfigCode::InvalidPath, "Could not verify the opened local GGUF file."};
    const FileDescriptor proc_fds(open("/proc/self/fd", O_PATH | O_CLOEXEC | O_DIRECTORY));
    struct statfs proc_info{};
    if (proc_fds.get() == -1 || fstatfs(proc_fds.get(), &proc_info) != 0 || proc_info.f_type != PROC_SUPER_MAGIC)
    {
        return std::unexpected(unverified_file);
    }

    // 9P can report the server's filesystem magic. Use the kernel's mount type for this descriptor.
    const auto entry = std::to_string(candidate.get());
    std::ifstream fdinfo("/proc/self/fdinfo/" + entry);
    std::ifstream mountinfo("/proc/self/mountinfo");
    switch (detail::classify_linux_filesystem(mountinfo, read_mount_id(fdinfo)))
    {
    case detail::LinuxFilesystem::Network:
        return std::unexpected(ConfigError{ConfigCode::InvalidPath, "Network and 9P filesystems are unsupported."});
    case detail::LinuxFilesystem::Unknown:
        return std::unexpected(
            ConfigError{ConfigCode::InvalidPath, "The GGUF filesystem could not be verified as local."});
    case detail::LinuxFilesystem::Local:
        break;
    }

    // Reopen the held descriptor through procfs. The user path is not resolved again.
    FileDescriptor readable(openat(proc_fds.get(), entry.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK | O_NOCTTY));
    struct stat reopened{};
    if (readable.get() == -1 || fstat(readable.get(), &reopened) != 0 || !S_ISREG(reopened.st_mode) ||
        reopened.st_dev != original.st_dev || reopened.st_ino != original.st_ino ||
        !std::in_range<uint64_t>(reopened.st_size))
    {
        return std::unexpected(unverified_file);
    }
    auto* stream = fdopen(readable.get(), "rb");
    if (stream == nullptr)
    {
        return std::unexpected(invalid_path);
    }
    readable.release(); // The stream now owns the descriptor.
    return LocalFile{File(stream), static_cast<uint64_t>(reopened.st_size)};
}
#endif

auto open_local_file(const std::filesystem::path& path) -> Result<LocalFile>
{
    const ConfigError invalid_path{ConfigCode::InvalidPath, "Select a readable regular GGUF file that is not a link."};
    if (path.empty() ||
        path.native().find(std::filesystem::path::value_type{}) != std::filesystem::path::string_type::npos)
    {
        return std::unexpected(invalid_path);
    }
#ifdef __linux__
    return open_linux_model_file(path, invalid_path);
#else
#ifdef _WIN32
    const auto absolute = absolute_windows_path(path);
    if (!absolute || !detail::is_local_windows_model_path(*absolute, is_local_drive, is_plain_directory))
    {
        return std::unexpected(ConfigError{ConfigCode::InvalidPath,
                                           "Select a GGUF file on a verified local drive without directory links."});
    }
    const auto& inspected_path = *absolute;
#else
    const auto& inspected_path = path;
#endif
    std::error_code error;
    if (!std::filesystem::is_regular_file(std::filesystem::symlink_status(inspected_path, error)))
    {
        return std::unexpected(invalid_path);
    }
#ifdef _WIN32
    const auto handle = CreateFileW(inspected_path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                    FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
    {
        return std::unexpected(invalid_path);
    }
    BY_HANDLE_FILE_INFORMATION info{};
    if (GetFileType(handle) != FILE_TYPE_DISK || !GetFileInformationByHandle(handle, &info) ||
        (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0)
    {
        CloseHandle(handle);
        return std::unexpected(invalid_path);
    }
    const auto size = (uint64_t{info.nFileSizeHigh} << 32) | info.nFileSizeLow;
    const auto fd = _open_osfhandle(reinterpret_cast<intptr_t>(handle), _O_RDONLY | _O_BINARY);
    if (fd == -1)
    {
        CloseHandle(handle);
        return std::unexpected(invalid_path);
    }
    auto* stream = _fdopen(fd, "rb");
    if (stream == nullptr)
    {
        _close(fd);
        return std::unexpected(invalid_path);
    }
#else
    const auto fd = open(inspected_path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd == -1)
    {
        return std::unexpected(invalid_path);
    }
    struct stat info{};
    if (fstat(fd, &info) != 0 || !S_ISREG(info.st_mode) || !std::in_range<uint64_t>(info.st_size))
    {
        close(fd);
        return std::unexpected(invalid_path);
    }
    const auto size = static_cast<uint64_t>(info.st_size);
    auto* stream = fdopen(fd, "rb");
    if (stream == nullptr)
    {
        close(fd);
        return std::unexpected(invalid_path);
    }
#endif
    return LocalFile{File(stream), size};
#endif
}

// This cursor validates the bounded metadata prefix before passing it to the reader.
// Replaying the same bytes prevents a second read from replacing an inspected type or dimension.
constexpr uint64_t MaxMetadataBytes = uint64_t{64} << 20;
constexpr uint64_t MaxKeys = 4096;
constexpr uint64_t MaxKeyBytes = 4096;
constexpr uint64_t MaxTensors = 16384;
constexpr uint64_t MaxArrayItems = uint64_t{1} << 20;

struct MetadataPrefix
{
    std::FILE* stream;
    uint64_t limit;
    std::vector<char> bytes;

    auto remaining() const -> uint64_t
    {
        return limit - bytes.size();
    }

    auto take(uint64_t count) -> std::optional<std::string_view>
    {
        if (count > remaining())
        {
            return {};
        }
        if (count == 0)
        {
            return std::string_view{};
        }
        const auto start = bytes.size();
        const auto size = static_cast<std::size_t>(count);
        bytes.resize(start + size);
        if (std::fread(bytes.data() + start, 1, size, stream) != size)
        {
            return {};
        }
        return std::string_view(bytes.data() + start, size);
    }

    template <typename T> auto read(T& value) -> bool
    {
        const auto field = take(sizeof(T));
        if (!field)
        {
            return false;
        }
        std::memcpy(&value, field->data(), sizeof(T));
        return true;
    }

    auto string(uint64_t max_length = MaxMetadataBytes) -> std::optional<std::string_view>
    {
        uint64_t length{};
        return read(length) && length <= max_length ? take(length) : std::nullopt;
    }
};

auto skip_values(MetadataPrefix& prefix, uint32_t type, uint64_t count) -> bool
{
    if (type == GGUF_TYPE_STRING)
    {
        if (count > prefix.remaining() / sizeof(uint64_t))
        {
            return false;
        }
        for (uint64_t i = 0; i < count; ++i)
        {
            if (!prefix.string())
            {
                return false;
            }
        }
        return true;
    }

    // Scalar widths in the pinned gguf_type order. Strings and array headers are handled above.
    constexpr std::array<uint64_t, GGUF_TYPE_COUNT> widths{1, 1, 2, 2, 4, 4, 4, 1, 0, 0, 8, 8, 8};
    const auto width = type < widths.size() ? widths[type] : 0;
    return width != 0 && count <= prefix.remaining() / width && prefix.take(count * width).has_value();
}

auto is_safe_diagnostic_name(std::string_view name) -> bool
{
    // The pinned reader can log these names verbatim. Validate UTF-8 and exclude display controls.
    constexpr uint32_t min_codepoint[]{0x80, 0x800, 0x10000};
    while (!name.empty())
    {
        const auto lead = static_cast<unsigned char>(name.front());
        name.remove_prefix(1);
        uint32_t codepoint = lead;
        if (lead >= 0x80)
        {
            const auto width = std::countl_one(lead);
            if (width < 2 || width > 4 || name.size() < static_cast<std::size_t>(width - 1))
            {
                return false;
            }
            codepoint = lead & (0x7Fu >> width);
            for (int i = 1; i < width; ++i)
            {
                const auto byte = static_cast<unsigned char>(name.front());
                if ((byte & 0xC0) != 0x80)
                {
                    return false;
                }
                codepoint = (codepoint << 6) | (byte & 0x3F);
                name.remove_prefix(1);
            }
            if (codepoint < min_codepoint[width - 2] || codepoint > 0x10FFFF ||
                (codepoint >= 0xD800 && codepoint <= 0xDFFF))
            {
                return false;
            }
        }
        if (codepoint < 0x20 || (codepoint >= 0x7F && codepoint <= 0x9F) || codepoint == 0x061C ||
            codepoint == 0x200E || codepoint == 0x200F || (codepoint >= 0x2028 && codepoint <= 0x202E) ||
            (codepoint >= 0x2066 && codepoint <= 0x2069))
        {
            return false;
        }
    }
    return true;
}

auto read_tensor_extent(MetadataPrefix& prefix) -> std::optional<uint64_t>
{
    const auto name = prefix.string(GGML_MAX_NAME - 1);
    uint32_t rank{};
    if (!name || !is_safe_diagnostic_name(*name) || !prefix.read(rank) || rank > GGML_MAX_DIMS)
    {
        return std::nullopt;
    }

    constexpr uint64_t max_elements = std::numeric_limits<int64_t>::max() - 1;
    uint64_t row = 1;
    uint64_t elements = 1;
    for (uint32_t axis = 0; axis < rank; ++axis)
    {
        uint64_t dimension{};
        if (!prefix.read(dimension) || dimension == 0 || dimension > max_elements / elements)
        {
            return std::nullopt;
        }
        if (axis == 0)
        {
            row = dimension;
        }
        elements *= dimension;
    }

    uint32_t raw_type{};
    if (!prefix.read(raw_type) || raw_type >= GGML_TYPE_COUNT)
    {
        return std::nullopt;
    }
    const auto type = static_cast<ggml_type>(raw_type);
    const auto block_size = ggml_blck_size(type);
    const auto block_bytes = ggml_type_size(type);
    if (block_size <= 0 || block_bytes == 0)
    {
        return std::nullopt;
    }
    const auto block = static_cast<uint64_t>(block_size);
    const auto blocks = elements / block;
    const auto max_blocks = std::numeric_limits<std::size_t>::max() / block_bytes;
    // The pinned ggml_nbytes and ggml_row_size multiply the row width before dividing by block size.
    if (row % block != 0 || blocks > max_blocks || row > max_blocks)
    {
        return std::nullopt;
    }
    return blocks * block_bytes;
}

auto scan_metadata(MetadataPrefix& prefix, uint64_t file_size) -> bool
{
    const bool magic = prefix.take(4) == GGUF_MAGIC;
    uint32_t version{};
    uint64_t tensors{}, keys{};
    if (!magic || !prefix.read(version) || version < 2 || version > GGUF_VERSION || !prefix.read(tensors) ||
        tensors > MaxTensors || !prefix.read(keys) || keys > MaxKeys)
    {
        return false;
    }
    uint32_t alignment = GGUF_DEFAULT_ALIGNMENT;
    for (uint64_t i = 0; i < keys; ++i)
    {
        const auto key = prefix.string(MaxKeyBytes);
        if (!key || key->empty() || !is_safe_diagnostic_name(*key))
        {
            return false;
        }
        const bool is_alignment = *key == GGUF_KEY_GENERAL_ALIGNMENT;
        uint32_t type{};
        uint64_t count = 1;
        if (!prefix.read(type))
        {
            return false;
        }
        if (is_alignment)
        {
            if (type != GGUF_TYPE_UINT32 || !prefix.read(alignment) || !std::has_single_bit(alignment))
            {
                return false;
            }
            continue;
        }
        if (type == GGUF_TYPE_ARRAY && (!prefix.read(type) || !prefix.read(count) || count > MaxArrayItems))
        {
            return false;
        }
        if (!skip_values(prefix, type, count))
        {
            return false;
        }
    }

    constexpr auto max_size = std::numeric_limits<std::size_t>::max();
    const uint64_t mask = alignment - 1;
    uint64_t next_offset = 0;
    uint64_t payload_end = 0;
    for (uint64_t i = 0; i < tensors; ++i)
    {
        const auto extent = read_tensor_extent(prefix);
        uint64_t offset{};
        // GGML_PAD evaluates extent + alignment before subtracting one.
        if (!extent || !prefix.read(offset) || offset != next_offset || *extent > max_size - alignment)
        {
            return false;
        }
        const auto padded = (*extent + mask) & ~mask;
        if (padded > max_size - offset)
        {
            return false;
        }
        payload_end = offset + *extent;
        next_offset = offset + padded;
    }
    if (tensors == 0)
    {
        return true;
    }
    const auto data_offset = (prefix.bytes.size() + mask) & ~mask;
    return data_offset <= prefix.limit && payload_end <= file_size - data_offset;
}

auto read_prefix(void* user_data, void* output, uint64_t offset, std::size_t count) -> std::size_t
{
    const auto& bytes = static_cast<const MetadataPrefix*>(user_data)->bytes;
    if (offset > bytes.size() || count > bytes.size() - offset)
    {
        return 0;
    }
    if (count != 0)
    {
        std::memcpy(output, bytes.data() + static_cast<std::size_t>(offset), count);
    }
    return count;
}

auto metadata_u32(const gguf_context* metadata, const char* key) -> Result<std::optional<uint32_t>>
{
    const auto index = gguf_find_key(metadata, key);
    if (index < 0)
    {
        return std::nullopt;
    }
    if (gguf_get_kv_type(metadata, index) != GGUF_TYPE_UINT32)
    {
        return std::unexpected(ConfigError{ConfigCode::UnsupportedModel, std::string(key) + " must be a GGUF UINT32."});
    }
    return gguf_get_val_u32(metadata, index);
}

auto extract_model(const gguf_context* metadata, const std::filesystem::path& path, uint64_t size) -> Result<ModelInfo>
{
    for (const auto* key : {"split.no", "split.count", "split.tensors.count"})
    {
        if (gguf_find_key(metadata, key) >= 0)
        {
            return std::unexpected(ConfigError{ConfigCode::UnsupportedModel, "Split GGUF models are unsupported."});
        }
    }
    const auto architecture_id = gguf_find_key(metadata, "general.architecture");
    if (architecture_id < 0 || gguf_get_kv_type(metadata, architecture_id) != GGUF_TYPE_STRING)
    {
        return std::unexpected(
            ConfigError{ConfigCode::UnsupportedModel, "GGUF architecture metadata is missing or invalid."});
    }
    const std::string architecture = gguf_get_val_str(metadata, architecture_id);
    if (architecture.empty() || architecture.size() > 64 ||
        architecture.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789_-") != std::string::npos)
    {
        return std::unexpected(ConfigError{ConfigCode::UnsupportedModel, "Invalid GGUF architecture name."});
    }
    const auto context = metadata_u32(metadata, (architecture + ".context_length").c_str());
    if (!context)
    {
        return std::unexpected(context.error());
    }
    if (!*context || **context == 0 || !std::in_range<int32_t>(**context))
    {
        return std::unexpected(
            ConfigError{ConfigCode::UnsupportedModel, "GGUF training context is missing or invalid."});
    }
    const auto layers = metadata_u32(metadata, (architecture + ".block_count").c_str());
    if (!layers)
    {
        return std::unexpected(layers.error());
    }
    const auto file_type = metadata_u32(metadata, "general.file_type");
    if (!file_type)
    {
        return std::unexpected(file_type.error());
    }
    return ModelInfo{path, size, gguf_get_version(metadata), architecture, *context, *layers, *file_type};
}
} // namespace

auto inspect_model(const std::filesystem::path& path) -> Result<ModelInfo>
{
    const auto local = open_local_file(path);
    if (!local)
    {
        return std::unexpected(local.error());
    }
    try
    {
        MetadataPrefix prefix{local->stream.get(), std::min(local->size, MaxMetadataBytes), {}};
        if (!scan_metadata(prefix, local->size))
        {
            return std::unexpected(ConfigError{ConfigCode::InvalidModel,
                                               "Invalid or truncated GGUF metadata, or inspection bounds exceeded."});
        }
        const std::unique_ptr<gguf_context, decltype(&gguf_free)> metadata(
            gguf_init_from_callback(read_prefix, &prefix, 0, prefix.limit, {.no_alloc = true, .ctx = nullptr}),
            gguf_free);
        if (!metadata)
        {
            return std::unexpected(
                ConfigError{ConfigCode::InvalidModel, "Invalid GGUF layout or truncated tensor data."});
        }
        return extract_model(metadata.get(), path, local->size);
    }
    catch (const std::bad_alloc&)
    {
        return std::unexpected(
            ConfigError{ConfigCode::InvalidModel, "GGUF metadata exceeds available inspection memory."});
    }
    catch (const std::length_error&)
    {
        return std::unexpected(ConfigError{ConfigCode::InvalidModel, "GGUF metadata length is invalid."});
    }
}
} // namespace f1_pulse::config
