#include "GgufFixture.hpp"
#include "configurator/ModelInspector.hpp"

#include <cstring>

using namespace f1_pulse::config;
using namespace f1_pulse::config::test;

namespace
{
constexpr std::string_view TensorName = "preflight.tensor";
constexpr std::string_view MetadataName = "fixture.tokens";
constexpr char OtherMetadataName[] = "fixture.marker";
constexpr std::string_view TestControl = "\x1b[0m";
constexpr std::string_view LongKeyMarker = "fixture.long_key.";

void write_tensor_model(const std::filesystem::path& path, const char* extra_key = nullptr,
                        ggml_type type = GGML_TYPE_F32)
{
    const std::unique_ptr<gguf_context, decltype(&gguf_free)> file(gguf_init_empty(), gguf_free);
    REQUIRE(file);
    gguf_set_val_str(file.get(), "general.architecture", "llama");
    gguf_set_val_u32(file.get(), "llama.context_length", 8192);
    gguf_set_val_u32(file.get(), "general.alignment", 32);
    const char* tokens[]{"example", ""};
    gguf_set_arr_str(file.get(), MetadataName.data(), tokens, 2);
    if (extra_key != nullptr)
    {
        gguf_set_val_u32(file.get(), extra_key, 1);
    }

    const std::unique_ptr<ggml_context, decltype(&ggml_free)> tensors(ggml_init({4096, nullptr, false}), ggml_free);
    REQUIRE(tensors);
    const auto width = type == GGML_TYPE_F32 ? 8 : ggml_blck_size(type);
    auto* tensor = ggml_new_tensor_3d(tensors.get(), type, width, 2, 3);
    ggml_set_name(tensor, TensorName.data());
    std::memset(tensor->data, 0, ggml_nbytes(tensor));
    gguf_add_tensor(file.get(), tensor);
    const auto utf8 = path.u8string();
    const std::string filename(utf8.begin(), utf8.end());
    REQUIRE(gguf_write_to_file(file.get(), filename.c_str(), false));
}

class GgmlLogCapture
{
  public:
    GgmlLogCapture()
    {
        ggml_log_get(&previous_callback, &previous_data);
        ggml_log_set(
            [](ggml_log_level, const char* text, void* data)
            {
                auto& capture = *static_cast<GgmlLogCapture*>(data);
                capture.saw_control |= std::string_view(text).find(TestControl) != std::string_view::npos;
                capture.saw_long_key |= std::string_view(text).find(LongKeyMarker) != std::string_view::npos;
                capture.logged = true;
            },
            this);
    }

    ~GgmlLogCapture()
    {
        ggml_log_set(previous_callback, previous_data);
    }
    GgmlLogCapture(const GgmlLogCapture&) = delete;
    auto operator=(const GgmlLogCapture&) -> GgmlLogCapture& = delete;

    bool saw_control{};
    bool saw_long_key{};
    bool logged{};

  private:
    ggml_log_callback previous_callback{};
    void* previous_data{};
};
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

    TEST_CASE("bounded preflight rejects an unrepresentable quantized row before replay")
    {
        const TempDirectory temporary;
        const auto path = temporary.dir / "quantized.gguf";
        write_tensor_model(path, nullptr, GGML_TYPE_Q4_K);
        REQUIRE(inspect_model(path).has_value());

        {
            std::fstream file(path, std::ios::binary | std::ios::in | std::ios::out);
            const std::string bytes{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
            const auto name = bytes.find(TensorName);
            REQUIRE(name != std::string::npos);
            const auto shape = name + TensorName.size() + sizeof(uint32_t);
            // Keep the element count and block-based extent representable on 64-bit builds.
            constexpr int64_t dimensions[]{int64_t{1} << 60, 1, 1};
            file.seekp(static_cast<std::streamoff>(shape));
            file.write(reinterpret_cast<const char*>(dimensions), sizeof(dimensions));
            REQUIRE(file.good());
        }
        GgmlLogCapture capture;
        const auto result = inspect_model(path);
        CHECK_FALSE(capture.logged);
        REQUIRE_FALSE(result.has_value());
        CHECK(result.error().code == ConfigCode::InvalidModel);
    }

    TEST_CASE("bounded preflight limits individual metadata keys to 4096 bytes")
    {
        const TempDirectory temporary;
        const auto path = temporary.dir / "long-key.gguf";
        std::string key(LongKeyMarker);
        key.resize(4096, 'k');
        write_tensor_model(path, key.c_str());
        REQUIRE(inspect_model(path).has_value());

        key += 'k';
        write_tensor_model(path, key.c_str());
        const auto result = inspect_model(path);
        CHECK_FALSE(result.has_value());

        const auto duplicate_path = temporary.dir / "duplicate-long-key.gguf";
        const std::unique_ptr<gguf_context, decltype(&gguf_free)> file(gguf_init_empty(), gguf_free);
        REQUIRE(file);
        auto second = key;
        second.back() = 'z';
        gguf_set_val_u32(file.get(), key.c_str(), 1);
        gguf_set_val_u32(file.get(), second.c_str(), 1);
        const auto utf8 = duplicate_path.u8string();
        const std::string filename(utf8.begin(), utf8.end());
        REQUIRE(gguf_write_to_file(file.get(), filename.c_str(), true));
        {
            std::fstream duplicate(duplicate_path, std::ios::binary | std::ios::in | std::ios::out);
            const std::string bytes{std::istreambuf_iterator<char>(duplicate), std::istreambuf_iterator<char>()};
            const auto offset = bytes.find(second);
            REQUIRE(offset != std::string::npos);
            duplicate.seekp(static_cast<std::streamoff>(offset + second.size() - 1));
            duplicate.put(key.back());
            REQUIRE(duplicate.good());
        }
        GgmlLogCapture capture;
        const auto duplicate = inspect_model(duplicate_path);
        CHECK_FALSE(capture.saw_long_key);
        CHECK_FALSE(capture.logged);
        REQUIRE_FALSE(duplicate.has_value());
        CHECK(duplicate.error().code == ConfigCode::InvalidModel);
        CHECK(duplicate.error().message.find(LongKeyMarker) == std::string::npos);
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

    TEST_CASE("bounded preflight rejects an empty metadata key before replay")
    {
        const TempDirectory temporary;
        const auto path = temporary.dir / "key-length.gguf";
        const std::unique_ptr<gguf_context, decltype(&gguf_free)> file(gguf_init_empty(), gguf_free);
        REQUIRE(file);
        gguf_set_val_str(file.get(), "general.architecture", "llama");
        gguf_set_val_u32(file.get(), "llama.context_length", 8192);
        gguf_set_val_u32(file.get(), OtherMetadataName, 1);
        const auto utf8 = path.u8string();
        const std::string filename(utf8.begin(), utf8.end());
        REQUIRE(gguf_write_to_file(file.get(), filename.c_str(), true));
        REQUIRE(inspect_model(path).has_value());

        std::string bytes;
        {
            std::ifstream input(path, std::ios::binary);
            bytes.assign(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
        }
        const auto key = bytes.find(OtherMetadataName);
        REQUIRE(key != std::string::npos);
        REQUIRE(key >= sizeof(uint64_t));
        // Replace the length and key, preserving the following scalar type and value.
        bytes.replace(key - sizeof(uint64_t), sizeof(uint64_t) + std::string_view(OtherMetadataName).size(),
                      sizeof(uint64_t), '\0');
        const auto metadata_end = key + 2 * sizeof(uint32_t);
        bytes.resize((metadata_end + GGUF_DEFAULT_ALIGNMENT - 1) / GGUF_DEFAULT_ALIGNMENT * GGUF_DEFAULT_ALIGNMENT,
                     '\0');
        {
            std::ofstream output(path, std::ios::binary);
            output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            REQUIRE(output.good());
        }
        const auto result = inspect_model(path);
        REQUIRE_FALSE(result.has_value());
        CHECK(result.error().code == ConfigCode::InvalidModel);
        CHECK(result.error().message.starts_with("Invalid or truncated GGUF metadata"));
    }

    TEST_CASE("malformed metadata and tensor names cannot reach GGUF diagnostics with terminal controls")
    {
        const TempDirectory temporary;
        const auto path = temporary.dir / "unsafe-name.gguf";
        for (const bool metadata_key : {true, false})
        {
            CAPTURE(metadata_key);
            write_tensor_model(path, metadata_key ? OtherMetadataName : nullptr);
            {
                std::fstream file(path, std::ios::binary | std::ios::in | std::ios::out);
                const std::string bytes{std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
                const auto name = metadata_key ? MetadataName : TensorName;
                const auto offset = bytes.find(name);
                REQUIRE(offset != std::string::npos);
                std::string unsafe(name);
                unsafe.replace(0, TestControl.size(), TestControl);
                file.seekp(static_cast<std::streamoff>(offset));
                file.write(unsafe.data(), static_cast<std::streamsize>(unsafe.size()));
                if (metadata_key)
                {
                    const auto duplicate = bytes.find(OtherMetadataName);
                    REQUIRE(duplicate != std::string::npos);
                    REQUIRE(std::string_view(OtherMetadataName).size() == unsafe.size());
                    file.seekp(static_cast<std::streamoff>(duplicate));
                    file.write(unsafe.data(), static_cast<std::streamsize>(unsafe.size()));
                }
                else
                {
                    const auto tensor_type = offset + name.size() + sizeof(uint32_t) + 3 * sizeof(int64_t);
                    constexpr uint32_t invalid_type = GGML_TYPE_COUNT;
                    file.seekp(static_cast<std::streamoff>(tensor_type));
                    file.write(reinterpret_cast<const char*>(&invalid_type), sizeof(invalid_type));
                }
                REQUIRE(file.good());
            }
            GgmlLogCapture capture;
            const auto result = inspect_model(path);
            CHECK_FALSE(capture.saw_control);
            REQUIRE_FALSE(result.has_value());
            CHECK(result.error().code == ConfigCode::InvalidModel);
        }
    }

    TEST_CASE("bounded preflight accepts printable UTF-8 in optional metadata names")
    {
        const TempDirectory temporary;
        const auto path = temporary.dir / "printable-key.gguf";
        write_tensor_model(path, "fixture.\xc3\xa9");
        CHECK(inspect_model(path).has_value());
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
