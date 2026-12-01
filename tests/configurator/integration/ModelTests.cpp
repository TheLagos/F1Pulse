#include "GgufFixture.hpp"
#include "configurator/ModelInspector.hpp"

using namespace f1_pulse::config;
using namespace f1_pulse::config::test;

TEST_SUITE("model")
{
    TEST_CASE("A24 missing files and directories return a path error")
    {
        const TempDirectory fixture;
        for (const auto& path : {fixture.dir / "missing.gguf", fixture.dir})
        {
            const auto result = inspect_model(path);
            REQUIRE_FALSE(result.has_value());
            CHECK(result.error().code == ConfigCode::InvalidPath);
        }
    }

    TEST_CASE("A24 empty, truncated and bad headers are rejected")
    {
        const TempDirectory fixture;
        const auto path = fixture.dir / "broken.gguf";
        for (const auto content : {"", "GGUF", "BADC000000000000000000000000000"})
        {
            {
                std::ofstream output(path, std::ios::binary);
                output << content;
            }
            const auto result = inspect_model(path);
            REQUIRE_FALSE(result.has_value());
            CHECK(result.error().code == ConfigCode::InvalidModel);
        }
    }

    TEST_CASE("A25 minimal metadata is read from a native path")
    {
        const TempDirectory fixture;
        const auto path = fixture.dir / std::filesystem::path{u8"Rennstrecke \u017D test.gguf"};
        write_gguf(path, MetadataFixture::Valid);
        const auto result = inspect_model(path);
        REQUIRE(result.has_value());
        CHECK(result->path == path);
        CHECK(result->file_bytes == std::filesystem::file_size(path));
        CHECK(result->version == 3);
        CHECK(result->architecture == "llama");
        CHECK(result->training_context == 8192);
        CHECK(result->layer_count == 32);
        CHECK(result->file_type == 15);
    }

    TEST_CASE("A25 missing or incorrectly typed required metadata returns an error")
    {
        const TempDirectory fixture;
        const auto path = fixture.dir / "metadata.gguf";
        for (const auto variant : {MetadataFixture::MissingContext, MetadataFixture::WrongContextType})
        {
            write_gguf(path, variant);
            const auto result = inspect_model(path);
            REQUIRE_FALSE(result.has_value());
            CHECK(result.error().code == ConfigCode::UnsupportedModel);
        }
    }

    TEST_CASE("wrong-type general.alignment returns an error before the pinned reader")
    {
        const TempDirectory fixture;
        const auto path = fixture.dir / "alignment.gguf";
        write_gguf(path, MetadataFixture::WrongAlignmentType);
        const auto result = inspect_model(path);
        REQUIRE_FALSE(result.has_value());
        CHECK(result.error().code == ConfigCode::InvalidModel);
    }

    TEST_CASE("A26 multipart metadata is recognized explicitly")
    {
        const TempDirectory fixture;
        const auto path = fixture.dir / "part.gguf";
        write_gguf(path, MetadataFixture::Split);
        const auto result = inspect_model(path);
        REQUIRE_FALSE(result.has_value());
        CHECK(result.error().code == ConfigCode::UnsupportedModel);
    }

    TEST_CASE("A26 a tensor's declared payload must be in the file")
    {
        const TempDirectory fixture;
        const auto path = fixture.dir / "missing-data.gguf";
        write_gguf(path, MetadataFixture::TruncatedPayload);
        const auto result = inspect_model(path);
        REQUIRE_FALSE(result.has_value());
        CHECK(result.error().code == ConfigCode::InvalidModel);
    }
}
