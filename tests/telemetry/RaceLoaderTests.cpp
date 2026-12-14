#include "telemetry/Telemetry.hpp"

#include "doctest.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <random>

#ifdef __linux__
#include <linux/magic.h>
#include <sys/syscall.h>
#include <sys/vfs.h>
#include <unistd.h>

namespace
{
struct FilesystemOverride
{
    std::filesystem::path path;
    unsigned long type;
};

thread_local const FilesystemOverride* filesystem_override = nullptr;
} // namespace

// Substitute the kernel's filesystem type for one fixture file in this test executable.
extern "C" auto statfs(const char* path, struct statfs* info) noexcept -> int
{
    if (filesystem_override && filesystem_override->path.native() == path)
    {
        *info = {};
        info->f_type = static_cast<decltype(info->f_type)>(filesystem_override->type);
        return 0;
    }
    return static_cast<int>(::syscall(SYS_statfs, path, info));
}
#endif

#ifdef _WIN32
namespace f1_pulse::telemetry::detail
{
auto windows_namespace_path(std::wstring_view path) -> bool;
}
#endif

namespace f1_pulse::telemetry::test
{
namespace
{
namespace fs = std::filesystem;
using namespace std::literals;

constexpr std::string_view session_info = R"({
    "t0_date":"2024-07-07T13:04:57.029000","total_laps":52,
    "session_info":{"Meeting":{"Name":"British Grand Prix"},"Type":"Race","Name":"Race"}
})";

constexpr std::string_view drivers = R"({"drivers":[{"driver":"HAM","dn":"044","fn":"Lewis"},{"driver":"VER"}]})";

constexpr std::string_view session_timing = R"({
    "drv":["HAM","HAM","VER"],"lap":[3,4,3],"time":[90,91,92],
    "s1":[29,30,31],"s2":[36,36,36],"s3":[25,25,25],
    "del":[false,false,false],"pin":["None","None","None"],"pout":[null,null,null]
})";

constexpr std::string_view ham_timing = R"({
    "drv":["HAM","HAM"],"lap":[4,3],"time":[91,90],
    "s1":[30,29],"s2":[36,36],"s3":[25,25],
    "del":[false,false],"pin":["None","None"],"pout":[null,null]
})";

constexpr std::string_view ver_timing = R"({
    "drv":["VER"],"lap":[3],"time":[92],"s1":[31],"s2":[36],"s3":[25],
    "del":[false],"pin":["None"],"pout":[null]
})";

auto trace_json(std::string_view brake = "0", std::string_view speed = "310") -> std::string
{
    return R"({"tel":{"time":[0],"distance":[0],"speed":[)" + std::string(speed) + R"(],"throttle":[70],"brake":[)" +
           std::string(brake) + "]}}";
}

auto malformed_fields(const std::vector<Diagnostic>& diagnostics) -> std::vector<std::string>
{
    std::vector<std::string> fields;
    for (const auto& diagnostic : diagnostics)
    {
        if (diagnostic.code == DiagnosticCode::MalformedValue)
        {
            fields.push_back(diagnostic.field);
        }
    }
    return fields;
}

class RaceFixture
{
  public:
    RaceFixture()
    {
        std::random_device random;
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        root = fs::temp_directory_path() / ("f1-telemetry-" + std::to_string(stamp) + "-" + std::to_string(random()));
        REQUIRE(fs::create_directory(root));
        REQUIRE(fs::create_directory(root / "HAM"));
        REQUIRE(fs::create_directory(root / "VER"));
        write("session_info.json", session_info);
        write("drivers.json", drivers);
        write("session_laptimes.json", session_timing);
        write("HAM/laptimes.json", ham_timing);
        write("VER/laptimes.json", ver_timing);
        write("HAM/3_tel.json", trace_json());
    }

    ~RaceFixture()
    {
        std::error_code ignored;
        fs::remove_all(root, ignored);
    }

    RaceFixture(const RaceFixture&) = delete;
    auto operator=(const RaceFixture&) -> RaceFixture& = delete;

    void write(const fs::path& path, std::string_view text) const
    {
        std::ofstream out(root / path, std::ios::binary);
        out.write(text.data(), static_cast<std::streamsize>(text.size()));
        out.close();
        REQUIRE(out);
    }

    auto session() const -> Session
    {
        auto result = load_session(root);
        REQUIRE(result.has_value());
        return std::move(*result);
    }

    fs::path root;
};

template <typename T> void check_error(const Result<T>& result, ErrorCode code)
{
    REQUIRE_FALSE(result.has_value());
    CHECK(result.error().code == code);
}

auto has_diagnostic(const std::vector<Diagnostic>& diagnostics, DiagnosticCode code, int lap) -> bool
{
    return std::ranges::any_of(
        diagnostics, [=](const Diagnostic& diagnostic)
        { return diagnostic.code == code && diagnostic.lap && diagnostic.lap->lap_number == lap; });
}

auto repeat_array(std::string_view token, int n) -> std::string
{
    std::string result = "[";
    for (int i = 0; i < n; ++i)
    {
        if (i > 0)
        {
            result += ',';
        }
        result += token;
    }
    return result + ']';
}

auto timing_rows(int n) -> std::string
{
    std::string laps = "[1";
    for (int lap = 2; lap <= n; ++lap)
    {
        laps += ',' + std::to_string(lap);
    }
    const auto times = repeat_array("1", n);
    return R"({"drv":)" + repeat_array(R"("HAM")", n) + R"(,"lap":)" + laps + R"(],"time":)" + times + R"(,"s1":)" +
           times + R"(,"s2":)" + times + R"(,"s3":)" + times + '}';
}

auto samples(int n) -> std::string
{
    const auto array = repeat_array("0", n);
    return R"({"tel":{"time":)" + array + R"(,"distance":)" + array + R"(,"speed":)" + array + R"(,"throttle":)" +
           array + R"(,"brake":)" + array + "}}";
}
} // namespace

TEST_SUITE("loader")
{
    TEST_CASE("shared metadata loads once and per-driver and trace reads are selective")
    {
        RaceFixture fixture;
        fixture.write("VER/laptimes.json", "{");
        const auto session = fixture.session();
        REQUIRE(session.drivers().size() == 2);
        CHECK(session.drivers().at("HAM").number == std::optional<std::string>{"044"});
        CHECK(session.source().date_text == "2024-07-07T13:04:57.029000");
        CHECK(session.source().expected_laps == std::optional{52});
        REQUIRE(fs::remove(fixture.root / "session_laptimes.json"));

        const auto ham = load_lap(session, "HAM", 3);
        REQUIRE(ham.has_value());
        CHECK(ham->consistent_join);
        CHECK(ham->timing.lap_seconds == std::optional{90.0});
        CHECK(ham->timing.sector_seconds[0] == std::optional{29.0});
        CHECK(ham->driver_table == fs::path("HAM/laptimes.json"));
        check_error(load_lap(session, "VER", 3), ErrorCode::InvalidJson);
        const auto trace = load_trace(session, "HAM", 3);
        REQUIRE(trace.has_value());
        REQUIRE(trace->samples.size() == 1);
        CHECK(trace->samples.front().speed_kmh == std::optional{310.0});
        CHECK(trace->file == fs::path("HAM/3_tel.json"));
        check_error(load_trace(session, "HAM", 4), ErrorCode::MissingFile);
    }

    TEST_CASE("session supports a single driver and twenty drivers and rejects repeated identifiers")
    {
        RaceFixture fixture;
        const auto timing = timing_rows(3);
        fixture.write("session_laptimes.json", timing);
        fixture.write("drivers.json", R"({"drivers":[{"driver":"HAM"}]})");
        CHECK(fixture.session().drivers().size() == 1);
        std::string twenty = R"({"drivers":[{"driver":"HAM"})";
        for (char last = 'A'; last <= 'S'; ++last)
        {
            twenty += R"(,{"driver":"AA)" + std::string(1, last) + R"("})";
        }
        fixture.write("drivers.json", twenty + "]}");
        CHECK(fixture.session().drivers().size() == 20);
        fixture.write("drivers.json", R"({"drivers":[{"driver":"HAM"},{"driver":"HAM"}]})");
        check_error(load_session(fixture.root), ErrorCode::DuplicateKey);
    }

    TEST_CASE("selected timing distinguishes zero, explicit missing values, and independent flags")
    {
        RaceFixture fixture;
        constexpr auto row = R"({"drv":["HAM"],"lap":[3],"time":[0],"s1":[null],"s2":["None"],"s3":[25],
                             "del":[true],"pin":[1.5]})";
        fixture.write("session_laptimes.json", row);
        fixture.write("HAM/laptimes.json", row);
        const auto lap = load_lap(fixture.session(), "HAM", 3);
        REQUIRE(lap.has_value());
        CHECK(lap->consistent_join);
        CHECK(lap->timing.lap_seconds == std::optional{0.0});
        CHECK_FALSE(lap->timing.sector_seconds[0].has_value());
        CHECK_FALSE(lap->timing.sector_seconds[1].has_value());
        CHECK(lap->timing.sector_seconds[2] == std::optional{25.0});
        CHECK(lap->timing.deleted == FlagState::Present);
        CHECK(lap->timing.pit_in == FlagState::Present);
        CHECK(lap->timing.pit_out == FlagState::Unknown);
    }

    TEST_CASE("keyed join diagnostics preserve valid sibling laps")
    {
        RaceFixture fixture;
        const auto session = fixture.session();
        SUBCASE("conflict omits only the disputed recorded field")
        {
            fixture.write("HAM/laptimes.json",
                          R"({"drv":["HAM","HAM"],"lap":[3,4],"time":[93,91],"s1":[29,30],"s2":[36,36],"s3":[25,25],
                "del":[false,false],"pin":["None","None"],"pout":[null,null]})");
            const auto lap = load_lap(session, "HAM", 3);
            REQUIRE(lap.has_value());
            CHECK_FALSE(lap->consistent_join);
            CHECK_FALSE(lap->timing.lap_seconds.has_value());
            CHECK(lap->timing.sector_seconds[0] == std::optional{29.0});
            CHECK(has_diagnostic(lap->diagnostics, DiagnosticCode::TimingMismatch, 3));
        }
        SUBCASE("missing and extra keys are reported on their own laps")
        {
            fixture.write("HAM/laptimes.json",
                          R"({"drv":["HAM","HAM"],"lap":[5,4],"time":[90,91],"s1":[29,30],"s2":[36,36],"s3":[25,25],
                "del":[false,false],"pin":["None","None"],"pout":[null,null]})");
            const auto lap = load_lap(session, "HAM", 3);
            REQUIRE(lap.has_value());
            CHECK_FALSE(lap->consistent_join);
            CHECK(has_diagnostic(lap->diagnostics, DiagnosticCode::MissingDriverRow, 3));
            CHECK(has_diagnostic(lap->diagnostics, DiagnosticCode::ExtraDriverRow, 5));
        }
        SUBCASE("duplicate driver-table rows only invalidate the duplicate key")
        {
            fixture.write("HAM/laptimes.json",
                          R"({"drv":["HAM","HAM","HAM"],"lap":[3,3,4],"time":[90,90,91],"s1":[29,29,30],"s2":[36,36,36],
                "s3":[25,25,25],"del":[false,false,false],"pin":["None","None","None"],"pout":[null,null,null]})");
            const auto lap = load_lap(session, "HAM", 3);
            REQUIRE(lap.has_value());
            CHECK_FALSE(lap->consistent_join);
            CHECK(has_diagnostic(lap->diagnostics, DiagnosticCode::DuplicateDriverRow, 3));
        }
        SUBCASE("a row for another driver violates directory consistency")
        {
            fixture.write("HAM/laptimes.json",
                          R"({"drv":["VER","HAM"],"lap":[3,4],"time":[90,91],"s1":[29,30],"s2":[36,36],"s3":[25,25],
                "del":[false,false],"pin":["None","None"],"pout":[null,null]})");
            const auto lap = load_lap(session, "HAM", 3);
            REQUIRE(lap.has_value());
            CHECK_FALSE(lap->consistent_join);
            CHECK(has_diagnostic(lap->diagnostics, DiagnosticCode::InvalidDriverRow, 3));
        }
        const auto sibling = load_lap(session, "HAM", 4);
        REQUIRE(sibling.has_value());
        CHECK(sibling->consistent_join);
    }

    TEST_CASE("a malformed driver cell invalidates only the lap identified by its row")
    {
        RaceFixture fixture;
        const auto session = fixture.session();
        fixture.write("HAM/laptimes.json",
                      R"({"drv":[false,"HAM"],"lap":[3,4],"time":[90,91],"s1":[29,30],"s2":[36,36],"s3":[25,25],
                          "del":[false,false],"pin":["None","None"],"pout":[null,null]})");
        const auto is_bad_row = [](const Diagnostic& diagnostic)
        {
            return diagnostic.code == DiagnosticCode::InvalidDriverRow && diagnostic.lap == LapKey{"HAM", 3} &&
                   diagnostic.file == fs::path("HAM/laptimes.json") && diagnostic.field == "drv";
        };

        const auto sibling = load_lap(session, "HAM", 4);
        REQUIRE(sibling.has_value());
        CHECK(sibling->consistent_join);
        CHECK(sibling->timing.lap_seconds == std::optional{91.0});
        CHECK(std::ranges::any_of(sibling->diagnostics, is_bad_row));

        const auto malformed = load_lap(session, "HAM", 3);
        REQUIRE(malformed.has_value());
        CHECK_FALSE(malformed->consistent_join);
        CHECK_FALSE(malformed->timing.lap_seconds.has_value());
        CHECK(std::ranges::any_of(malformed->diagnostics, is_bad_row));
    }

    TEST_CASE("F05 unkeyable lap rows leave a valid sibling available")
    {
        RaceFixture fixture;
        const auto session = fixture.session();
        for (const auto token : {"null"sv, R"("3")"sv, "3.0"sv, "0"sv, "2147483648"sv, "1e309"sv})
        {
            CAPTURE(token);
            auto rows = std::string(ham_timing);
            rows.replace(rows.find("[4,3]") + 3, 1, token);
            fixture.write("HAM/laptimes.json", rows);
            const auto sibling = load_lap(session, "HAM", 4);
            REQUIRE(sibling.has_value());
            CHECK(sibling->consistent_join);
            CHECK(sibling->timing.lap_seconds == std::optional{91.0});
            CHECK(std::ranges::any_of(sibling->diagnostics,
                                      [](const Diagnostic& diagnostic)
                                      {
                                          return diagnostic.code == DiagnosticCode::InvalidDriverRow &&
                                                 !diagnostic.lap && diagnostic.file == fs::path("HAM/laptimes.json") &&
                                                 diagnostic.field == "lap" && diagnostic.source_row_index == 1;
                                      }));
            const auto unpaired = load_lap(session, "HAM", 3);
            REQUIRE(unpaired.has_value());
            CHECK_FALSE(unpaired->consistent_join);
            CHECK_FALSE(unpaired->timing.lap_seconds.has_value());
            CHECK(has_diagnostic(unpaired->diagnostics, DiagnosticCode::MissingDriverRow, 3));
        }
    }

    TEST_CASE("F06 overflow in a driver timing cell is a row-scoped invalid value")
    {
        RaceFixture fixture;
        auto shared = std::string(session_timing);
        shared.replace(shared.find("[29,30,31]"), 10, "[null,30,31]");
        fixture.write("session_laptimes.json", shared);
        const auto session = fixture.session();
        const auto write_sector = [&](std::string_view token)
        {
            auto rows = std::string(ham_timing);
            rows.replace(rows.find("[30,29]") + 4, 2, token);
            fixture.write("HAM/laptimes.json", rows);
        };
        write_sector("1e309");
        const auto sibling = load_lap(session, "HAM", 4);
        REQUIRE(sibling.has_value());
        CHECK(sibling->consistent_join);
        CHECK(sibling->timing.sector_seconds[0] == std::optional{30.0});
        CHECK(std::ranges::any_of(sibling->diagnostics,
                                  [](const Diagnostic& diagnostic)
                                  {
                                      return diagnostic.code == DiagnosticCode::InvalidDriverRow &&
                                             diagnostic.lap == LapKey{"HAM", 3} && diagnostic.field == "s1";
                                  }));
        const auto overflowed = load_lap(session, "HAM", 3);
        REQUIRE(overflowed.has_value());
        CHECK_FALSE(overflowed->consistent_join);
        CHECK_FALSE(overflowed->timing.lap_seconds.has_value());
        for (const auto missing : {"null", R"("None")"})
        {
            write_sector(missing);
            const auto lap = load_lap(session, "HAM", 3);
            REQUIRE(lap.has_value());
            CHECK(lap->consistent_join);
            CHECK_FALSE(lap->timing.sector_seconds[0].has_value());
        }
        for (const auto malformed : {"1e309.1", "1e309 29", "1e+"})
        {
            write_sector(malformed);
            check_error(load_lap(session, "HAM", 4), ErrorCode::InvalidJson);
        }
    }

    TEST_CASE("F07 the supported timestamp has a complete valid clock time")
    {
        RaceFixture fixture;
        constexpr auto pinned = "2024-07-07T13:04:57.029000"sv;
        auto write_date = [&](std::string_view date)
        {
            auto info = std::string(session_info);
            info.replace(info.find(pinned), pinned.size(), date);
            fixture.write("session_info.json", info);
        };
        for (const auto date : {"2024-07-07T"sv, "2024-07-07Ttext"sv, "2024-07-07T24:00:00"sv, "2024-07-07T13:60:00"sv,
                                "2024-07-07T13:04:60"sv, "2024-07-07T13:04:57."sv, "2024-07-07T13:04:57.029junk"sv,
                                "2024-07-32T13:04:57"sv, "2024-07-07T13:04:57Z"sv})
        {
            CAPTURE(date);
            write_date(date);
            check_error(load_session(fixture.root), ErrorCode::UnsupportedSession);
        }
        for (const auto date : {pinned, "2024-07-07T00:00:00"sv, "2024-07-07T23:59:59.0001"sv})
        {
            write_date(date);
            CHECK(fixture.session().source().date_text == date);
        }
    }

    TEST_CASE("F10 duplicate JSON members fail in both parse paths")
    {
        RaceFixture fixture;
        const auto session = fixture.session();
        fixture.write("drivers.json", R"({"drivers":[],"drivers":[{"driver":"HAM"},{"driver":"VER"}]})");
        check_error(load_session(fixture.root), ErrorCode::DuplicateKey);
        fixture.write("drivers.json", R"({"drivers":[{"driver":"VER","\u0064river":"HAM"},{"driver":"VER"}]})");
        check_error(load_session(fixture.root), ErrorCode::DuplicateKey);

        fixture.write("HAM/3_tel.json", R"({"tel":{"time":[0],"distance":[0],"speed":[1e309],"speed":[310],
                                            "throttle":[70],"brake":[1]}})");
        check_error(load_trace(session, "HAM", 3), ErrorCode::DuplicateKey);
        fixture.write("HAM/laptimes.json",
                      R"({"drv":["HAM"],"lap":[3],"s1":[1e309],"time":[91],"time":[90],"s2":[36],"s3":[25]})");
        check_error(load_lap(session, "HAM", 3), ErrorCode::DuplicateKey);
        fixture.write("HAM/3_tel.json", R"({"tel":{"time":[0],"distance":[0],"speed":[310],"throttle":[70],"brake":[1]},
                                           "notes":[{"speed":1},{"speed":2}]})");
        CHECK(load_trace(session, "HAM", 3).has_value());
    }

#ifdef _WIN32
    TEST_CASE("F11 Windows rejects UNC and device namespaces before path resolution")
    {
        // Exercise the lexical guard without asking Windows to resolve a remote name.
        for (const auto path : {LR"(\\server\share\Race)", LR"(\\?\UNC\server\share\Race)", LR"(\\.\C:\Race)",
                                L"//server/share/Race", LR"(\/server\share\Race)"})
        {
            CHECK(detail::windows_namespace_path(path));
        }
        CHECK_FALSE(detail::windows_namespace_path(LR"(C:\Race)"));
        CHECK_FALSE(detail::windows_namespace_path(LR"(\Race)"));
        RaceFixture fixture;
        auto local = fixture.root;
        local.make_preferred();
        check_error(load_session(std::wstring(LR"(\\?\)") + local.native()), ErrorCode::InvalidRoot);
    }
#endif

#ifdef __linux__
    TEST_CASE("F12 known network filesystems are refused even on a selected descendant file")
    {
        RaceFixture fixture;
        const auto session = fixture.session();
        FilesystemOverride selected{fs::canonical(fixture.root / "HAM/3_tel.json"), 0};
        struct ScopedOverride
        {
            explicit ScopedOverride(const FilesystemOverride& filesystem)
            {
                filesystem_override = &filesystem;
            }
            ~ScopedOverride()
            {
                filesystem_override = nullptr;
            }
        } scoped_override(selected);

        constexpr std::array<unsigned long, 5> remote_types{NFS_SUPER_MAGIC, SMB_SUPER_MAGIC, CIFS_SUPER_MAGIC,
                                                            SMB2_SUPER_MAGIC, CEPH_SUPER_MAGIC};
        for (const auto type : remote_types)
        {
            CAPTURE(type);
            selected.type = type;
            CHECK(load_session(fixture.root).has_value());
            CHECK(load_lap(session, "HAM", 3).has_value());
            check_error(load_trace(session, "HAM", 3), ErrorCode::UnsafePath);
        }
        for (const auto type : {V9FS_MAGIC, FUSE_SUPER_MAGIC, 0x12345678})
        {
            CAPTURE(type);
            selected.type = type;
            CHECK(load_trace(session, "HAM", 3).has_value());
        }
    }
#endif

    TEST_CASE("unknown and malformed selection never forms a valid file request")
    {
        RaceFixture fixture;
        const auto session = fixture.session();
        for (const auto code : {"../HAM", "HA/", "HA\\", "C:H", "ham", "NUL"})
        {
            check_error(load_trace(session, code, 3), ErrorCode::InvalidSelection);
        }
        check_error(load_lap(session, "NOR", 3), ErrorCode::UnknownDriver);
        check_error(load_lap(session, "HAM", 0), ErrorCode::InvalidSelection);
        check_error(load_trace(session, "HAM", -1), ErrorCode::InvalidSelection);
        check_error(load_trace(session, "HAM", 5), ErrorCode::UnknownLap);
    }

    TEST_CASE("a linked driver directory cannot redirect reads outside the Race")
    {
        RaceFixture fixture;
        RaceFixture outside;
        const auto session = fixture.session();
        fs::rename(fixture.root / "HAM", fixture.root / "original-HAM");
        std::error_code error;
        fs::create_directory_symlink(outside.root / "HAM", fixture.root / "HAM", error);
#ifdef _WIN32
        if (error == std::errc::permission_denied || error.value() == 1314)
        {
            MESSAGE("Directory symlink creation needs Windows Developer Mode or permission");
            return;
        }
#endif
        REQUIRE_FALSE(error);
        check_error(load_lap(session, "HAM", 3), ErrorCode::UnsafePath);
        check_error(load_trace(session, "HAM", 3), ErrorCode::UnsafePath);
    }

    TEST_CASE("unusable shared metadata reports a structural error")
    {
        RaceFixture fixture;
        SUBCASE("duplicate shared lap key")
        {
            fixture.write("session_laptimes.json",
                          R"({"drv":["HAM","HAM"],"lap":[3,3],"time":[1,1],"s1":[1,1],"s2":[1,1],"s3":[1,1]})");
            check_error(load_session(fixture.root), ErrorCode::DuplicateKey);
        }
        SUBCASE("wrong schema and missing fields")
        {
            for (const auto json :
                 {R"([])", R"({"drv":"HAM"})", R"({"drv":[],"lap":[],"time":[],"s1":[],"s2":[],"s3":[]})",
                  R"({"drv":["HAM"],"lap":[3.0],"time":[1],"s1":[1],"s2":[1],"s3":[1]})",
                  R"({"drv":["HAM"],"lap":[3],"time":[true],"s1":[1],"s2":[1],"s3":[1]})",
                  R"({"drv":["HAM"],"lap":[3],"time":[1],"s1":[],"s2":[1],"s3":[1]})"})
            {
                fixture.write("session_laptimes.json", json);
                check_error(load_session(fixture.root), ErrorCode::InvalidSchema);
            }
        }
        SUBCASE("wrong race")
        {
            auto wrong_race = std::string(session_info);
            wrong_race.replace(wrong_race.find("British Grand Prix"), 18, "Belgian Grand Prix");
            fixture.write("session_info.json", wrong_race);
            check_error(load_session(fixture.root), ErrorCode::UnsupportedSession);
        }
        SUBCASE("missing and unreadable file paths")
        {
            REQUIRE(fs::remove(fixture.root / "session_info.json"));
            check_error(load_session(fixture.root), ErrorCode::MissingFile);
            REQUIRE(fs::create_directory(fixture.root / "session_info.json"));
            check_error(load_session(fixture.root), ErrorCode::UnreadableFile);
        }
    }

    TEST_CASE("file sizes accept equality and reject one byte beyond each independent limit")
    {
        RaceFixture fixture;
        const auto check_size = [&](const fs::path& file, std::string_view json, std::size_t limit, auto&& read)
        {
            auto padded = std::string(json);
            padded.resize(limit, ' ');
            fixture.write(file, padded);
            CHECK(read().has_value());
            padded.push_back(' ');
            fixture.write(file, padded);
            check_error(read(), ErrorCode::FileTooLarge);
            fixture.write(file, json);
        };
        const auto load = [&] { return load_session(fixture.root); };
        check_size("session_info.json", session_info, 2097152, load);
        check_size("drivers.json", drivers, 2097152, load);
        check_size("session_laptimes.json", session_timing, 2097152, load);

        const auto session = fixture.session();
        check_size("HAM/laptimes.json", ham_timing, 524288, [&] { return load_lap(session, "HAM", 3); });
        check_size("HAM/3_tel.json", trace_json(), 524288, [&] { return load_trace(session, "HAM", 3); });
    }

    TEST_CASE("timing and trace columns cap their lengths before materialization")
    {
        RaceFixture fixture;
        fixture.write("session_laptimes.json", timing_rows(2048));
        auto session = fixture.session();
        fixture.write("HAM/laptimes.json", timing_rows(2048));
        const auto lap = load_lap(session, "HAM", 2048);
        REQUIRE(lap.has_value());
        CHECK(lap->consistent_join);
        fixture.write("HAM/laptimes.json", timing_rows(2049));
        check_error(load_lap(session, "HAM", 3), ErrorCode::TooManyRows);
        fixture.write("session_laptimes.json", timing_rows(2049));
        check_error(load_session(fixture.root), ErrorCode::TooManyRows);

        fixture.write("HAM/3_tel.json", samples(2048));
        const auto trace = load_trace(session, "HAM", 3);
        REQUIRE(trace.has_value());
        CHECK(trace->samples.size() == 2048);
        fixture.write("HAM/3_tel.json", samples(2049));
        check_error(load_trace(session, "HAM", 3), ErrorCode::TooManySamples);
    }

    TEST_CASE("trace structure is distinct from invalid channel cells")
    {
        RaceFixture fixture;
        const auto session = fixture.session();
        for (const auto json : {R"({)", R"([])", R"({"tel":[]})", R"({"tel":{"time":0}})",
                                R"({"tel":{"time":[],"distance":[],"speed":[],"throttle":[],"brake":[]}})",
                                R"({"tel":{"time":[0],"distance":[0,1],"speed":[1],"throttle":[0],"brake":[0]}})"})
        {
            fixture.write("HAM/3_tel.json", json);
            check_error(load_trace(session, "HAM", 3),
                        std::string_view(json) == "{" ? ErrorCode::InvalidJson : ErrorCode::InvalidSchema);
        }
        fixture.write("HAM/3_tel.json", trace_json("1", "null"));
        const auto trace = load_trace(session, "HAM", 3);
        REQUIRE(trace.has_value());
        CHECK_FALSE(trace->samples.front().speed_kmh.has_value());
        CHECK(trace->samples.front().brake_active == std::optional{true});
        CHECK(has_diagnostic(trace->diagnostics, DiagnosticCode::InvalidSpeed, 3));
    }

    TEST_CASE("out of range speed literals leave throttle and brake metrics available")
    {
        RaceFixture fixture;
        const auto session = fixture.session();
        fixture.write("HAM/3_tel.json", R"({
            "tel":{"time":[0,0.25,0.5],"distance":[0,1,2],"speed":[1e309,-1E+309,250],
                   "throttle":[80,60,20],"brake":[1.0,0.0,1e0]},
            "note":"An escaped quote: \" then 1e309"
        })");
        const auto measured = load_trace(session, "HAM", 3);
        REQUIRE(measured.has_value());
        REQUIRE(measured->samples.size() == 3);
        CHECK_FALSE(measured->samples[0].speed_kmh.has_value());
        CHECK_FALSE(measured->samples[1].speed_kmh.has_value());
        CHECK(measured->samples[2].speed_kmh == std::optional{250.0});
        CHECK(has_diagnostic(measured->diagnostics, DiagnosticCode::InvalidSpeed, 3));

        const auto metrics = analyze_lap(nullptr, &*measured);
        REQUIRE(metrics.has_value());
        CHECK_FALSE(metrics->peak_speed_kmh.has_value());
        CHECK(metrics->weighted_throttle_percent == std::optional{70.0});
        CHECK(metrics->brake_active_fraction == std::optional{0.5});
        CHECK(metrics->coverage.fraction == std::optional{1.0});

        for (const auto malformed : {"1e309.1", "1e309 250"})
        {
            fixture.write("HAM/3_tel.json", trace_json("1", malformed));
            check_error(load_trace(session, "HAM", 3), ErrorCode::InvalidJson);
        }
    }

    TEST_CASE("literal NUL cannot terminate a JSON document before malformed trailing bytes")
    {
        RaceFixture fixture;
        const auto session = fixture.session();
        auto bytes = trace_json();
        bytes.push_back('\0');
        bytes += "{";
        fixture.write("HAM/3_tel.json", bytes);
        check_error(load_trace(session, "HAM", 3), ErrorCode::InvalidJson);
    }

    TEST_CASE("brake accepts only numeric binary states")
    {
        RaceFixture fixture;
        const auto session = fixture.session();
        for (const auto token : {"0", "1", "0.0", "1.0"})
        {
            fixture.write("HAM/3_tel.json", trace_json(token));
            const auto trace = load_trace(session, "HAM", 3);
            REQUIRE(trace.has_value());
            CHECK(trace->samples.front().brake_active == std::optional{token[0] == '1'});
        }
        for (const auto token : {"true", "false", "2", "-1", "0.5", R"("1")", "null"})
        {
            fixture.write("HAM/3_tel.json", trace_json(token));
            const auto trace = load_trace(session, "HAM", 3);
            REQUIRE(trace.has_value());
            CHECK_FALSE(trace->samples.front().brake_active.has_value());
            CHECK(trace->samples.front().speed_kmh == std::optional{310.0});
            CHECK(has_diagnostic(trace->diagnostics, DiagnosticCode::InvalidBrake, 3));
        }
    }

    TEST_CASE("F08 brake validates the exact decimal state and preserves independent metrics")
    {
        RaceFixture fixture;
        const auto session = fixture.session();
        for (const auto& [token, expected] : {std::pair{"1.0000000000000001", std::optional<bool>{}},
                                              {"0.99999999999999999", {}},
                                              {"-1e-999", {}},
                                              {"1e-999", {}},
                                              {"100.000e-2", true},
                                              {"0.01E+2", true},
                                              {"1e-000", true},
                                              {"-0.000e999", false}})
        {
            CAPTURE(std::string_view(token));
            fixture.write("HAM/3_tel.json",
                          R"({"tel":{"time":[0,0.25],"distance":[0,1],"speed":[300,310],"throttle":[70,80],"brake":[)" +
                              std::string(token) + ",0]}}");
            const auto measured = load_trace(session, "HAM", 3);
            REQUIRE(measured.has_value());
            CHECK(measured->samples.front().brake_active == expected);
            CHECK(has_diagnostic(measured->diagnostics, DiagnosticCode::InvalidBrake, 3) == !expected.has_value());
            const auto metrics = analyze_lap(nullptr, &*measured);
            REQUIRE(metrics.has_value());
            CHECK(metrics->peak_speed_kmh == std::optional{310.0});
            CHECK(metrics->weighted_throttle_percent == std::optional{70.0});
            CHECK(metrics->brake_active_fraction == expected.transform([](bool brake) { return brake ? 1.0 : 0.0; }));
        }
    }
}

TEST_SUITE("series")
{
    TEST_CASE("lap_numbers lists a driver's laps from the shared timing table in ascending order")
    {
        RaceFixture fixture;
        fixture.write("session_laptimes.json", R"({
            "drv":["HAM","VER","HAM","HAM"],"lap":[5,3,3,4],"time":[93,92,90,91],
            "s1":[29,31,29,30],"s2":[36,36,36,36],"s3":[25,25,25,25],
            "del":[false,false,false,false],"pin":["None","None","None","None"],"pout":[null,null,null,null]
        })");
        const auto session = fixture.session();
        CHECK(session.lap_numbers("HAM") == std::vector<int>{3, 4, 5});
        CHECK(session.lap_numbers("VER") == std::vector<int>{3});
    }

    TEST_CASE("lap_numbers is empty for an unknown driver")
    {
        RaceFixture fixture;
        const auto session = fixture.session();
        CHECK(session.lap_numbers("XXX").empty());
        CHECK(session.lap_numbers("").empty());
        CHECK(session.lap_numbers("HA").empty());
    }

    TEST_CASE("recorded_timing reads the shared table without loading driver files")
    {
        RaceFixture fixture;
        fixture.write("session_laptimes.json", R"({
            "drv":["HAM","HAM","VER"],"lap":[3,4,3],"time":[90,91,92],
            "s1":[29,30,31],"s2":[36,36,36],"s3":[25,25,25],
            "del":[false,false,false],"pin":[1.5,"None","None"],"pout":[null,null,null],"wR":[true,false,true]
        })");
        fixture.write("HAM/laptimes.json", "{ broken");
        const auto session = fixture.session();

        const auto ham = session.recorded_timing("HAM", 3);
        REQUIRE(ham.has_value());
        CHECK(ham->lap_seconds == std::optional{90.0});
        CHECK(ham->pit_in == FlagState::Present);
        CHECK(ham->rainfall == std::optional{true});
        CHECK(session.recorded_timing("HAM", 4)->rainfall == std::optional{false});
        CHECK_FALSE(session.recorded_timing("HAM", 9).has_value());
        CHECK_FALSE(session.recorded_timing("XXX", 3).has_value());
    }

    TEST_CASE("lap_events lists the start, rain and every driver's pit stops on a lap")
    {
        RaceFixture fixture;
        fixture.write("session_laptimes.json", R"({
            "drv":["HAM","HAM","VER","VER"],"lap":[1,2,1,2],"time":[90,91,92,93],
            "s1":[29,30,31,31],"s2":[36,36,36,36],"s3":[25,25,25,25],
            "del":[false,false,false,false],"pin":["None",12.5,"None","None"],
            "pout":[null,null,3.0,null],"wR":[false,false,false,true]
        })");
        const auto session = fixture.session();

        CHECK(lap_events(session, 1) ==
              std::vector<LapEvent>{{LapEventKind::Start, std::nullopt}, {LapEventKind::PitOut, "VER"}});
        // Rain is reported when any driver's row reports rainfall on that lap.
        CHECK(lap_events(session, 2) ==
              std::vector<LapEvent>{{LapEventKind::Rain, std::nullopt}, {LapEventKind::PitIn, "HAM"}});
        CHECK(lap_events(session, 7).empty());
    }
}

TEST_SUITE("loader")
{
    TEST_CASE("positions and rainfall are read when present; a malformed cell is unknown and warned")
    {
        RaceFixture fixture;
        fixture.write("session_laptimes.json", R"({
            "drv":["HAM","HAM","VER"],"lap":[3,4,3],"time":[90,91,92],
            "s1":[29,30,31],"s2":[36,36,36],"s3":[25,25,25],
            "del":[false,false,false],"pin":["None","None","None"],"pout":[null,null,null],"wR":[true,"wet",null]
        })");
        fixture.write("HAM/3_tel.json", R"({"tel":{"time":[0,1,2],"distance":[0,10,20],"speed":[300,301,302],
            "throttle":[90,91,92],"brake":[0,0,0],"x":[-1094.5,"bad",null],"y":[2081.25,2082,2083]}})");
        const auto session = fixture.session();

        const auto lap = load_lap(session, "HAM", 3);
        REQUIRE(lap.has_value());
        CHECK(lap->consistent_join);
        CHECK(lap->timing.rainfall == std::optional{true});
        CHECK(malformed_fields(lap->diagnostics).empty());

        // "wet" is not a boolean: unknown, and the selected lap carries one warning for it.
        CHECK_FALSE(session.recorded_timing("HAM", 4)->rainfall.has_value());
        const auto wet = load_lap(session, "HAM", 4);
        REQUIRE(wet.has_value());
        CHECK(malformed_fields(wet->diagnostics) == std::vector<std::string>{"wR"});
        const auto warning = std::ranges::find(wet->diagnostics, DiagnosticCode::MalformedValue, &Diagnostic::code);
        REQUIRE(warning != wet->diagnostics.end());
        CHECK(warning->lap == LapKey{"HAM", 4});
        CHECK(warning->file == fs::path("session_laptimes.json"));

        // An explicit null is absent, not malformed.
        CHECK_FALSE(session.recorded_timing("VER", 3)->rainfall.has_value());
        const auto ver = load_lap(session, "VER", 3);
        REQUIRE(ver.has_value());
        CHECK(malformed_fields(ver->diagnostics).empty());

        const auto trace = load_trace(session, "HAM", 3);
        REQUIRE(trace.has_value());
        REQUIRE(trace->samples.size() == 3);
        CHECK(trace->samples[0].x == std::optional{-1094.5});
        CHECK(trace->samples[0].y == std::optional{2081.25});
        CHECK_FALSE(trace->samples[1].x.has_value());
        CHECK(trace->samples[1].y == std::optional{2082.0});
        CHECK_FALSE(trace->samples[2].x.has_value());
        // "bad" is malformed; the null cell is absent. One warning per field, whatever the cell count.
        CHECK(malformed_fields(trace->diagnostics) == std::vector<std::string>{"x"});
        CHECK(trace->diagnostics.size() == 1);
        CHECK(trace->diagnostics.front().lap == LapKey{"HAM", 3});
        CHECK(trace->diagnostics.front().file == fs::path("HAM/3_tel.json"));
    }

    TEST_CASE("absent position and rainfall columns are silent; mismatched columns are unknown and warned")
    {
        RaceFixture fixture;
        fixture.write("session_laptimes.json", R"({
            "drv":["HAM","HAM","VER"],"lap":[3,4,3],"time":[90,91,92],
            "s1":[29,30,31],"s2":[36,36,36],"s3":[25,25,25],
            "del":[false,false,false],"pin":["None","None","None"],"pout":[null,null,null],"wR":[true]
        })");
        fixture.write("HAM/3_tel.json", R"({"tel":{"time":[0,1],"distance":[0,10],"speed":[300,301],
            "throttle":[90,91],"brake":[0,0],"x":[1]}})");
        const auto session = fixture.session();
        CHECK_FALSE(session.recorded_timing("HAM", 3)->rainfall.has_value());
        const auto mismatched_lap = load_lap(session, "HAM", 3);
        REQUIRE(mismatched_lap.has_value());
        CHECK(mismatched_lap->consistent_join);
        CHECK(malformed_fields(mismatched_lap->diagnostics) == std::vector<std::string>{"wR"});

        // x has the wrong length and y is absent: no positions, one warning for x only.
        const auto trace = load_trace(session, "HAM", 3);
        REQUIRE(trace.has_value());
        CHECK(std::ranges::none_of(trace->samples, [](const TelemetrySample& s) { return s.x || s.y; }));
        CHECK(malformed_fields(trace->diagnostics) == std::vector<std::string>{"x"});

        const RaceFixture without_column; // the default shared table has no wR column and the trace no x or y
        const auto lap = load_lap(without_column.session(), "HAM", 3);
        REQUIRE(lap.has_value());
        CHECK(lap->consistent_join);
        CHECK_FALSE(lap->timing.rainfall.has_value());
        CHECK(lap->diagnostics.empty());
        const auto plain_trace = load_trace(without_column.session(), "HAM", 3);
        REQUIRE(plain_trace.has_value());
        CHECK(plain_trace->diagnostics.empty());
    }

    TEST_CASE("an unreadable driver timing file fails only that driver's laps")
    {
        RaceFixture fixture;
        fixture.write("HAM/laptimes.json", "{ broken");
        const auto session = load_session(fixture.root);
        REQUIRE(session.has_value());
        CHECK(session->drivers().size() == 2);

        const auto ham = load_lap(*session, "HAM", 3);
        check_error(ham, ErrorCode::InvalidJson);
        CHECK(ham.error().lap == LapKey{"HAM", 3});

        const auto ver = load_lap(*session, "VER", 3);
        REQUIRE(ver.has_value());
        CHECK(ver->consistent_join);
        CHECK(load_trace(*session, "HAM", 3).has_value());
    }
}
} // namespace f1_pulse::telemetry::test
