#include "ModelInspector.hpp"

#include "gguf.h"

#include <algorithm>
#include <array>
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

namespace f1_pulse::config
{
namespace
{
using File = std::unique_ptr<std::FILE, decltype(&std::fclose)>;

struct LocalFile
{
    File stream;
    uint64_t size;
};

auto open_local_file(const std::filesystem::path& path) -> Result<LocalFile>
{
    const ConfigError invalid_path{ConfigCode::InvalidPath, "Select a readable regular GGUF file that is not a link."};
    std::error_code error;
    if (path.native().find(std::filesystem::path::value_type{}) != std::filesystem::path::string_type::npos ||
        !std::filesystem::is_regular_file(std::filesystem::symlink_status(path, error)))
    {
        return std::unexpected(invalid_path);
    }
#ifdef _WIN32
    const auto handle = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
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
    const auto fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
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
    return LocalFile{File(stream, std::fclose), size};
}

// This cursor traverses only the metadata prefix needed to check the two unsafe reader inputs.
// Replaying the same bytes prevents a second read from replacing an inspected type or dimension.
constexpr uint64_t MaxMetadataBytes = uint64_t{64} << 20;
constexpr uint64_t MaxKeys = 4096;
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

    auto string() -> std::optional<std::string_view>
    {
        uint64_t length{};
        return read(length) ? take(length) : std::nullopt;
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

auto scan_metadata(MetadataPrefix& prefix) -> bool
{
    const bool magic = prefix.take(4) == GGUF_MAGIC;
    uint32_t version{};
    uint64_t tensors{}, keys{};
    if (!magic || !prefix.read(version) || version < 2 || version > GGUF_VERSION || !prefix.read(tensors) ||
        tensors > MaxTensors || !prefix.read(keys) || keys > MaxKeys)
    {
        return false;
    }
    for (uint64_t i = 0; i < keys; ++i)
    {
        const auto key = prefix.string();
        // The pinned reader uses C-string comparisons for key lookup.
        if (!key || key->find('\0') != std::string_view::npos)
        {
            return false;
        }
        const bool alignment = *key == GGUF_KEY_GENERAL_ALIGNMENT;
        uint32_t type{};
        uint64_t count = 1;
        if (!prefix.read(type) || (alignment && type != GGUF_TYPE_UINT32))
        {
            return false;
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

    for (uint64_t i = 0; i < tensors; ++i)
    {
        uint32_t rank{};
        if (!prefix.string() || !prefix.read(rank) || rank > GGML_MAX_DIMS)
        {
            return false;
        }
        for (uint32_t axis = 0; axis < rank; ++axis)
        {
            int64_t dimension{};
            if (!prefix.read(dimension) || dimension <= 0)
            {
                return false;
            }
        }
        if (!prefix.take(sizeof(uint32_t) + sizeof(uint64_t))) // Tensor type and relative data offset.
        {
            return false;
        }
    }
    return true;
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

auto has_complete_payload(const gguf_context* model, uint64_t file_size) -> bool
{
    const auto data_offset = gguf_get_data_offset(model);
    if (data_offset > file_size)
    {
        return false;
    }
    const auto available = file_size - data_offset;
    for (int64_t i = 0; i < gguf_get_n_tensors(model); ++i)
    {
        const auto offset = gguf_get_tensor_offset(model, i);
        if (offset > available || gguf_get_tensor_size(model, i) > available - offset)
        {
            return false;
        }
    }
    return true;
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
        if (!scan_metadata(prefix))
        {
            return std::unexpected(ConfigError{ConfigCode::InvalidModel,
                                               "Invalid or truncated GGUF metadata, or inspection bounds exceeded."});
        }
        const std::unique_ptr<gguf_context, decltype(&gguf_free)> metadata(
            gguf_init_from_callback(read_prefix, &prefix, 0, prefix.limit, {.no_alloc = true, .ctx = nullptr}),
            gguf_free);
        if (!metadata || !has_complete_payload(metadata.get(), local->size))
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
