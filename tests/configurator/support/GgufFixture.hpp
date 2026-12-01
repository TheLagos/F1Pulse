#pragma once

#include "doctest.h"
#include "gguf.h"

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <memory>
#include <random>

namespace f1_pulse::config::test
{
class TempDirectory
{
  public:
    TempDirectory()
    {
        const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
        std::random_device random;
        dir = std::filesystem::temp_directory_path() /
              ("f1-config-test-" + std::to_string(now) + "-" + std::to_string(random()));
        REQUIRE(std::filesystem::create_directory(dir));
    }

    ~TempDirectory()
    {
        std::error_code ignored;
        std::filesystem::remove_all(dir, ignored);
    }

    TempDirectory(const TempDirectory&) = delete;
    auto operator=(const TempDirectory&) -> TempDirectory& = delete;

    std::filesystem::path dir;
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
