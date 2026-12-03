#include "GgufFixture.hpp"
#include "configurator/ModelInspector.hpp"

#include <cstring>

using namespace f1_pulse::config;
using namespace f1_pulse::config::test;

namespace
{
constexpr std::string_view TensorName = "preflight.tensor";

void write_tensor_model(const std::filesystem::path& path)
{
    const std::unique_ptr<gguf_context, decltype(&gguf_free)> file(gguf_init_empty(), gguf_free);
    REQUIRE(file);
    gguf_set_val_str(file.get(), "general.architecture", "llama");
    gguf_set_val_u32(file.get(), "llama.context_length", 8192);
    gguf_set_val_u32(file.get(), "general.alignment", 32);
    const char* tokens[]{"example", ""};
    gguf_set_arr_str(file.get(), "fixture.tokens", tokens, 2);

    const std::unique_ptr<ggml_context, decltype(&ggml_free)> tensors(ggml_init({4096, nullptr, false}), ggml_free);
    REQUIRE(tensors);
    auto* tensor = ggml_new_tensor_3d(tensors.get(), GGML_TYPE_F32, 8, 2, 3);
    ggml_set_name(tensor, TensorName.data());
    std::memset(tensor->data, 0, ggml_nbytes(tensor));
    gguf_add_tensor(file.get(), tensor);
    const auto utf8 = path.u8string();
    const std::string filename(utf8.begin(), utf8.end());
    REQUIRE(gguf_write_to_file(file.get(), filename.c_str(), false));
}
} // namespace

TEST_SUITE("model")
{
    TEST_CASE("bounded preflight accepts a complete positive-shape tensor and metadata")
    {
        const TempDirectory temporary;
        const auto path = temporary.dir / "tensor.gguf";
        write_tensor_model(path);
        const auto result = inspect_model(path);
        REQUIRE(result.has_value());
        CHECK(result->training_context == 8192);
        CHECK(result->file_bytes == std::filesystem::file_size(path));
    }

    TEST_CASE("bounded preflight rejects embedded NULs in metadata keys")
    {
        const TempDirectory temporary;
        const auto path = temporary.dir / "nul-key.gguf";
        write_tensor_model(path);
        {
            std::fstream file(path, std::ios::binary | std::ios::in | std::ios::out);
            const std::string bytes{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
            constexpr std::string_view key = "fixture.tokens";
            const auto offset = bytes.find(key);
            REQUIRE(offset != std::string::npos);
            file.seekp(static_cast<std::streamoff>(offset + key.find('.')));
            file.put('\0');
            REQUIRE(file.good());
        }
        const auto result = inspect_model(path);
        REQUIRE_FALSE(result.has_value());
        CHECK(result.error().code == ConfigCode::InvalidModel);
    }

    TEST_CASE("bounded preflight reports malformed metadata for a zero tensor dimension")
    {
        const TempDirectory temporary;
        const auto path = temporary.dir / "zero-dimension.gguf";
        for (const auto axis : {0, 1, 2})
        {
            write_tensor_model(path);
            {
                std::fstream file(path, std::ios::binary | std::ios::in | std::ios::out);
                const std::string bytes{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
                const auto name = bytes.find(TensorName);
                REQUIRE(name != std::string::npos);
                const auto shape = name + TensorName.size() + sizeof(uint32_t);
                const int64_t zero{};
                file.seekp(static_cast<std::streamoff>(shape + axis * sizeof(zero)));
                file.write(reinterpret_cast<const char*>(&zero), sizeof(zero));
                REQUIRE(file.good());
            }
            const auto result = inspect_model(path);
            REQUIRE_FALSE(result.has_value());
            CHECK(result.error().code == ConfigCode::InvalidModel);
        }
    }
}
