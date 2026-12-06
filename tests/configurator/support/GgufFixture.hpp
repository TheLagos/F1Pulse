#pragma once

#include "doctest.h"
#include "gguf.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <random>

#ifdef __linux__
#include "configurator/ModelInspector.hpp"

#include <array>
#include <sstream>
#include <utility>

#include <dirent.h>
#include <sys/stat.h>
#endif

namespace f1_pulse::config::test
{
class TempDirectory
{
  public:
    TempDirectory()
    {
        const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
        std::random_device random;
        const auto name = "f1-config-test-" + std::to_string(now) + "-" + std::to_string(random());
#ifdef __linux__
        std::error_code error;
        const std::array roots{std::filesystem::temp_directory_path(error), std::filesystem::path("/tmp"),
                               std::filesystem::path("/dev/shm")};
        for (const auto& root : roots)
        {
            if (root.empty())
            {
                continue;
            }
            const auto resolved = std::filesystem::canonical(root, error);
            if (error || !supports_gguf_fixtures(resolved))
            {
                continue;
            }
            auto candidate = resolved / name;
            if (mkdir(candidate.c_str(), S_IRWXU) == 0)
            {
                dir = std::move(candidate);
                return;
            }
        }
        FAIL("Cannot create a private GGUF fixture directory on a supported filesystem (temporary directory, /tmp, or "
             "/dev/shm).");
#else
        dir = std::filesystem::temp_directory_path() / name;
        REQUIRE(std::filesystem::create_directory(dir));
#endif
    }

    ~TempDirectory()
    {
        std::error_code ignored;
        std::filesystem::remove_all(dir, ignored);
    }

    TempDirectory(const TempDirectory&) = delete;
    auto operator=(const TempDirectory&) -> TempDirectory& = delete;

    std::filesystem::path dir;

#ifdef __linux__
  private:
    static auto supports_gguf_fixtures(const std::filesystem::path& path) -> bool
    {
        const auto close_directory = [](DIR* directory) { closedir(directory); };
        const std::unique_ptr<DIR, decltype(close_directory)> directory(opendir(path.c_str()));
        if (!directory)
        {
            return false;
        }
        const auto fd = dirfd(directory.get());
        std::ifstream fdinfo("/proc/self/fdinfo/" + std::to_string(fd));
        for (std::string line; std::getline(fdinfo, line);)
        {
            std::istringstream fields(line);
            std::string key, id;
            if (fields >> key >> id && key == "mnt_id:")
            {
                std::ifstream mountinfo("/proc/self/mountinfo");
                return detail::classify_linux_filesystem(mountinfo, id) == detail::LinuxFilesystem::Local;
            }
        }
        return false;
    }
#endif
};

enum class MetadataFixture
{
    Valid,
    MissingContext,
    WrongContextType,
    WrongAlignmentType,
    Split,
    TruncatedPayload,
};

inline void write_gguf(const std::filesystem::path& path, MetadataFixture variant)
{
    const std::unique_ptr<gguf_context, decltype(&gguf_free)> gguf(gguf_init_empty(), gguf_free);
    REQUIRE(gguf);
    gguf_set_val_str(gguf.get(), "general.architecture", "llama");
    gguf_set_val_u32(gguf.get(), "llama.block_count", 32);
    gguf_set_val_u32(gguf.get(), "general.file_type", 15);
    if (variant == MetadataFixture::WrongContextType)
    {
        gguf_set_val_str(gguf.get(), "llama.context_length", "8192");
    }
    else if (variant != MetadataFixture::MissingContext)
    {
        gguf_set_val_u32(gguf.get(), "llama.context_length", 8192);
    }
    if (variant == MetadataFixture::WrongAlignmentType)
    {
        gguf_set_val_str(gguf.get(), "fixture.alignment", "32");
    }
    if (variant == MetadataFixture::Split)
    {
        gguf_set_val_u16(gguf.get(), "split.no", 0);
        gguf_set_val_u16(gguf.get(), "split.count", 2);
    }
    const std::unique_ptr<ggml_context, decltype(&ggml_free)> tensors(
        variant == MetadataFixture::TruncatedPayload ? ggml_init({4096, nullptr, true}) : nullptr, ggml_free);
    if (tensors)
    {
        auto* tensor = ggml_new_tensor_1d(tensors.get(), GGML_TYPE_F32, 8);
        ggml_set_name(tensor, "fixture.weight");
        gguf_add_tensor(gguf.get(), tensor);
    }
    const auto utf8 = path.u8string();
    const std::string filename(utf8.begin(), utf8.end());
    REQUIRE(gguf_write_to_file(gguf.get(), filename.c_str(), true));
    if (variant == MetadataFixture::WrongAlignmentType)
    {
        // The writer enforces the reserved key's type. Rename a same-length test key after serialization.
        std::fstream file(path, std::ios::binary | std::ios::in | std::ios::out);
        const std::string bytes{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
        const auto key = bytes.find("fixture.alignment");
        REQUIRE(key != std::string::npos);
        file.seekp(static_cast<std::streamoff>(key));
        file << "general.alignment";
        REQUIRE(file.good());
    }
}
} // namespace f1_pulse::config::test
