#include "Telemetry.hpp"

#include "json.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <limits>
#include <utility>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

namespace f1_pulse::telemetry
{
namespace
{
namespace fs = std::filesystem;
using Json = nlohmann::json;
using namespace std::literals;

constexpr std::uintmax_t session_file_limit = 2 * 1024 * 1024;
constexpr std::uintmax_t lap_file_limit = 512 * 1024;
constexpr std::size_t row_limit = 2048;
constexpr auto session_info_file = "session_info.json";
constexpr auto drivers_file = "drivers.json";
constexpr auto session_table_file = "session_laptimes.json";

constexpr std::array timing_fields{"drv"sv, "lap"sv, "time"sv, "s1"sv, "s2"sv, "s3"sv, "del"sv, "pin"sv, "pout"sv};
constexpr std::array trace_fields{"time"sv, "distance"sv, "speed"sv, "throttle"sv, "brake"sv};
constexpr std::array trace_diagnostics{DiagnosticCode::InvalidTime, DiagnosticCode::InvalidDistance,
                                       DiagnosticCode::InvalidSpeed, DiagnosticCode::InvalidThrottle,
                                       DiagnosticCode::InvalidBrake};

auto failure(ErrorCode code, const fs::path& file = {}, std::optional<LapKey> lap = {}, std::string_view field = {})
    -> std::unexpected<TelemetryError>
{
    return std::unexpected(TelemetryError{code, file, std::move(lap), std::string(field)});
}

auto valid_driver_code(std::string_view code) -> bool
{
    return code.size() == 3 && std::ranges::all_of(code, [](char letter) { return letter >= 'A' && letter <= 'Z'; }) &&
           code != "CON" && code != "PRN" && code != "AUX" && code != "NUL";
}

auto resolve_root(const fs::path& requested) -> Result<fs::path>
{
    if (requested.empty())
    {
        return failure(ErrorCode::InvalidRoot);
    }
    std::error_code error;
    const auto absolute = fs::absolute(requested, error);
    if (error)
    {
        return failure(ErrorCode::InvalidRoot);
    }
#ifdef _WIN32
    if (GetDriveTypeW(absolute.root_path().c_str()) == DRIVE_REMOTE)
    {
        return failure(ErrorCode::InvalidRoot);
    }
#endif
    auto root = fs::canonical(absolute, error);
    if (error || !fs::is_directory(root, error) || error)
    {
        return failure(ErrorCode::InvalidRoot);
    }
#ifdef _WIN32
    if (GetDriveTypeW(root.root_path().c_str()) == DRIVE_REMOTE)
    {
        return failure(ErrorCode::InvalidRoot);
    }
#endif
    return root;
}

auto checked_file(const fs::path& root, const fs::path& file) -> Result<fs::path>
{
    // Relative paths are constructed only from fixed names and validated lap keys.
    auto path = root;
    std::error_code error;
    auto component = file.begin();
    fs::file_status status;
    while (component != file.end())
    {
        path /= *component++;
        status = fs::symlink_status(path, error);
        if (status.type() == fs::file_type::not_found || error == std::errc::no_such_file_or_directory)
        {
            return failure(ErrorCode::MissingFile, file);
        }
        if (error)
        {
            return failure(ErrorCode::UnreadableFile, file);
        }
        if (fs::is_symlink(status))
        {
            return failure(ErrorCode::UnsafePath, file);
        }
#ifdef _WIN32
        const auto attributes = GetFileAttributesW(path.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES)
        {
            return failure(ErrorCode::UnreadableFile, file);
        }
        if ((attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
        {
            return failure(ErrorCode::UnsafePath, file);
        }
#endif
        if (component != file.end() && !fs::is_directory(status))
        {
            return failure(ErrorCode::UnreadableFile, file);
        }
    }

    if (!fs::is_regular_file(status))
    {
        return failure(ErrorCode::UnreadableFile, file);
    }
    auto resolved = fs::canonical(path, error);
    if (error)
    {
        return failure(ErrorCode::UnreadableFile, file);
    }
    const auto [root_end, tail] = std::mismatch(root.begin(), root.end(), resolved.begin(), resolved.end());
    if (root_end != root.end() || tail == resolved.end())
    {
        return failure(ErrorCode::UnsafePath, file);
    }
    return resolved;
}

enum class NumberOverflow
{
    Reject,
    MarkInvalidSample,
};

auto parse_trace_with_overflow(std::string_view bytes) -> std::optional<Json>
{
    // The pinned nlohmann DOM parser stops on overflow. Its lexer still recognizes the entire number token.
    auto input = nlohmann::detail::input_adapter(bytes.begin(), bytes.end());
    using Lexer = nlohmann::detail::lexer<Json, decltype(input)>;
    using Token = Lexer::token_type;
    Lexer lexer(std::move(input));
    auto normalized = std::string(bytes);
    constexpr auto null_token = "null"sv;
    for (auto token = lexer.scan(); token != Token::end_of_input; token = lexer.scan())
    {
        if (token == Token::parse_error)
        {
            return std::nullopt;
        }
        if (token != Token::value_float || std::isfinite(lexer.get_number_float()))
        {
            continue;
        }
        const std::string_view number = lexer.get_string();
        const auto end = lexer.get_position().chars_read_total;
        if (number.size() < null_token.size() || end < number.size() || end > bytes.size())
        {
            return std::nullopt;
        }
        const auto start = end - number.size();
        if (bytes.substr(start, number.size()) != number)
        {
            return std::nullopt;
        }
        // Preserve offsets and token boundaries. Normal channel validation treats null as invalid.
        auto* destination = normalized.data() + start;
        std::ranges::copy(null_token, destination);
        std::fill(destination + null_token.size(), destination + number.size(), ' ');
    }

    auto json = Json::parse(normalized, nullptr, false);
    if (json.is_discarded())
    {
        return std::nullopt;
    }
    return json;
}

auto read_json(const fs::path& root, const fs::path& file, std::uintmax_t limit,
               NumberOverflow overflow = NumberOverflow::Reject) -> Result<Json>
{
    auto resolved = checked_file(root, file);
    if (!resolved)
    {
        return std::unexpected(std::move(resolved.error()));
    }
    std::error_code error;
    const auto size = fs::file_size(*resolved, error);
    if (error)
    {
        return failure(ErrorCode::UnreadableFile, file);
    }
    if (size > limit)
    {
        return failure(ErrorCode::FileTooLarge, file);
    }

    std::ifstream stream(*resolved, std::ios::binary);
    if (!stream)
    {
        return failure(ErrorCode::UnreadableFile, file);
    }
    std::string bytes(static_cast<std::size_t>(size), '\0');
    if (!stream.read(bytes.data(), static_cast<std::streamsize>(bytes.size())))
    {
        return failure(ErrorCode::UnreadableFile, file);
    }
    if (stream.peek() != std::char_traits<char>::eof())
    {
        return failure(size == limit ? ErrorCode::FileTooLarge : ErrorCode::UnreadableFile, file);
    }
    if (stream.bad())
    {
        return failure(ErrorCode::UnreadableFile, file);
    }
    // The JSON lexer treats a literal NUL as end-of-input.
    if (bytes.find('\0') != std::string::npos)
    {
        return failure(ErrorCode::InvalidJson, file);
    }
    try
    {
        return Json::parse(bytes);
    }
    catch (const Json::exception& error)
    {
        constexpr int number_overflow_error = 406;
        if (overflow == NumberOverflow::MarkInvalidSample && error.id == number_overflow_error)
        {
            if (auto json = parse_trace_with_overflow(bytes))
            {
                return std::move(*json);
            }
        }
        return failure(ErrorCode::InvalidJson, file);
    }
}

auto member(const Json& object, std::string_view key) -> const Json*
{
    const auto iter = object.find(key);
    return iter == object.end() ? nullptr : &*iter;
}

auto string_value(const Json* value) -> const std::string*
{
    return value ? value->get_ptr<const std::string*>() : nullptr;
}

auto positive_int(const Json* value) -> std::optional<int>
{
    if (!value || !value->is_number_integer())
    {
        return std::nullopt;
    }
    if (!value->is_number_unsigned() && value->get<std::int64_t>() <= 0)
    {
        return std::nullopt;
    }
    const auto number = value->get<std::uint64_t>();
    if (number == 0 || number > static_cast<std::uint64_t>(std::numeric_limits<int>::max()))
    {
        return std::nullopt;
    }
    return static_cast<int>(number);
}

auto finite_number(const Json& value) -> std::optional<double>
{
    if (!value.is_number())
    {
        return std::nullopt;
    }
    const auto number = value.get<double>();
    return std::isfinite(number) ? std::optional{number} : std::nullopt;
}

auto explicitly_missing(const Json& value) -> bool
{
    return value.is_null() || (value.is_string() && value == "None");
}

auto load_source(fs::path root) -> Result<RaceSource>
{
    const auto json = read_json(root, session_info_file, session_file_limit);
    if (!json)
    {
        return std::unexpected(json.error());
    }
    const auto* date = string_value(member(*json, "t0_date"));
    const auto* session = member(*json, "session_info");
    const auto* type = session ? string_value(member(*session, "Type")) : nullptr;
    const auto* name = session ? string_value(member(*session, "Name")) : nullptr;
    const auto* meeting = session ? member(*session, "Meeting") : nullptr;
    const auto* event = meeting ? string_value(member(*meeting, "Name")) : nullptr;
    if (!date || !type || !name || !event)
    {
        return failure(ErrorCode::InvalidSchema, session_info_file);
    }
    if (*event != RaceSource::event || *type != RaceSource::session || *name != RaceSource::session ||
        !date->starts_with("2024-07-07T"))
    {
        return failure(ErrorCode::UnsupportedSession, session_info_file);
    }
    std::optional<int> expected_laps;
    if (const auto* count = member(*json, "total_laps"))
    {
        expected_laps = positive_int(count);
        if (!expected_laps)
        {
            return failure(ErrorCode::InvalidSchema, session_info_file, {}, "total_laps");
        }
    }
    return RaceSource{std::move(root), *date, expected_laps};
}

using DriverIndex = std::map<std::string, Driver, std::less<>>;

auto load_drivers(const fs::path& root) -> Result<DriverIndex>
{
    const auto json = read_json(root, drivers_file, session_file_limit);
    if (!json)
    {
        return std::unexpected(json.error());
    }
    const auto* drivers = member(*json, "drivers");
    if (!drivers || !drivers->is_array() || drivers->empty())
    {
        return failure(ErrorCode::InvalidSchema, drivers_file, {}, "drivers");
    }

    DriverIndex index;
    for (const auto& value : *drivers)
    {
        const auto* code = string_value(member(value, "driver"));
        if (!code || !valid_driver_code(*code))
        {
            return failure(ErrorCode::InvalidSchema, drivers_file, {}, "driver");
        }
        Driver driver;
        driver.code = *code;
        for (const auto& [field, destination] : {std::pair{"dn", &driver.number},
                                                 {"fn", &driver.first_name},
                                                 {"ln", &driver.last_name},
                                                 {"team", &driver.team}})
        {
            if (const auto* display = member(value, field))
            {
                if (const auto* text = string_value(display))
                {
                    *destination = *text;
                }
                else
                {
                    return failure(ErrorCode::InvalidSchema, drivers_file, {}, field);
                }
            }
        }
        if (!index.emplace(*code, std::move(driver)).second)
        {
            return failure(ErrorCode::DuplicateKey, drivers_file, {}, "driver");
        }
    }
    return index;
}

template <std::size_t N>
auto checked_columns(const Json& obj, const std::array<std::string_view, N>& fields, std::size_t required,
                     const fs::path& file, ErrorCode count_error) -> Result<std::array<const Json*, N>>
{
    std::array<const Json*, N> columns{};
    for (std::size_t i = 0; i < fields.size(); ++i)
    {
        columns[i] = member(obj, fields[i]);
        if (i >= required && !columns[i])
        {
            continue;
        }
        if (!columns[i] || !columns[i]->is_array() || columns[i]->empty())
        {
            return failure(ErrorCode::InvalidSchema, file, {}, fields[i]);
        }
        if (columns[i]->size() > row_limit)
        {
            return failure(count_error, file, {}, fields[i]);
        }
        if (columns[i]->size() != columns.front()->size())
        {
            return failure(ErrorCode::InvalidSchema, file, {}, fields[i]);
        }
    }
    return columns;
}

using TimingColumns = std::array<const Json*, timing_fields.size()>;
using TimingRow = detail::TimingRow;

auto row_key(const TimingColumns& columns, std::size_t index, const fs::path& file) -> Result<LapKey>
{
    const auto* driver = string_value(&(*columns[0])[index]);
    const auto lap = positive_int(&(*columns[1])[index]);
    if (!driver || !valid_driver_code(*driver))
    {
        return failure(ErrorCode::InvalidSchema, file, {}, "drv");
    }
    if (!lap)
    {
        return failure(ErrorCode::InvalidSchema, file, {}, "lap");
    }
    return LapKey{*driver, *lap};
}

auto timing_row(const TimingColumns& columns, std::size_t index, const fs::path& file, const LapKey& key)
    -> Result<TimingRow>
{
    TimingRow row;
    const std::array times{&row.timing.lap_seconds, &row.timing.sector_seconds[0], &row.timing.sector_seconds[1],
                           &row.timing.sector_seconds[2]};
    for (std::size_t i = 0; i < times.size(); ++i)
    {
        const auto& value = (*columns[i + 2])[index];
        *times[i] = finite_number(value);
        if (!*times[i] && !explicitly_missing(value))
        {
            return failure(ErrorCode::InvalidSchema, file, key, timing_fields[i + 2]);
        }
    }
    if (columns[6])
    {
        const auto& value = (*columns[6])[index];
        if (!value.is_boolean())
        {
            return failure(ErrorCode::InvalidSchema, file, key, "del");
        }
        row.timing.deleted = value.get<bool>() ? FlagState::Present : FlagState::Absent;
    }
    const std::array markers{&row.pit_in_marker, &row.pit_out_marker};
    const std::array flags{&row.timing.pit_in, &row.timing.pit_out};
    for (std::size_t i = 0; i < markers.size(); ++i)
    {
        if (const auto* column = columns[i + 7])
        {
            const auto& value = (*column)[index];
            *markers[i] = finite_number(value);
            if (!*markers[i] && !explicitly_missing(value))
            {
                return failure(ErrorCode::InvalidSchema, file, key, timing_fields[i + 7]);
            }
            *flags[i] = *markers[i] ? FlagState::Present : FlagState::Absent;
        }
    }
    return row;
}

auto load_session_timing(const fs::path& root, const DriverIndex& drivers) -> Result<std::map<LapKey, TimingRow>>
{
    constexpr auto file = session_table_file;
    const auto json = read_json(root, file, session_file_limit);
    if (!json)
    {
        return std::unexpected(json.error());
    }
    const auto columns = checked_columns(*json, timing_fields, 6, file, ErrorCode::TooManyRows);
    if (!columns)
    {
        return std::unexpected(columns.error());
    }

    std::map<LapKey, TimingRow> timing;
    for (std::size_t i = 0; i < columns->front()->size(); ++i)
    {
        auto key = row_key(*columns, i, file);
        if (!key)
        {
            return std::unexpected(std::move(key.error()));
        }
        if (!drivers.contains(key->driver_code))
        {
            return failure(ErrorCode::UnknownDriver, file, *key, "drv");
        }
        auto row = timing_row(*columns, i, file, *key);
        if (!row)
        {
            return std::unexpected(std::move(row.error()));
        }
        if (const auto [iter, inserted] = timing.emplace(*key, std::move(*row)); !inserted)
        {
            return failure(ErrorCode::DuplicateKey, file, iter->first);
        }
    }
    return timing;
}

auto load_driver_timing(const RaceSource& source, const fs::path& file, const LapKey& selected)
    -> Result<std::map<LapKey, Result<TimingRow>>>
{
    const auto json = read_json(source.root, file, lap_file_limit);
    if (!json)
    {
        return std::unexpected(json.error());
    }
    const auto columns = checked_columns(*json, timing_fields, 6, file, ErrorCode::TooManyRows);
    if (!columns)
    {
        return std::unexpected(columns.error());
    }

    std::map<LapKey, Result<TimingRow>> rows;
    for (std::size_t i = 0; i < columns->front()->size(); ++i)
    {
        const auto lap_number = positive_int(&(*(*columns)[1])[i]);
        if (!lap_number)
        {
            return failure(ErrorCode::InvalidSchema, file, {}, "lap");
        }
        // The table's driver and a valid lap number identify where to report a bad driver cell.
        const LapKey scoped_key{selected.driver_code, *lap_number};
        const auto* driver = string_value(&(*(*columns)[0])[i]);
        auto row = driver && *driver == selected.driver_code
                       ? timing_row(*columns, i, file, scoped_key)
                       : failure(ErrorCode::InvalidSchema, file, scoped_key, "drv");
        if (const auto [iter, inserted] = rows.try_emplace(scoped_key, std::move(row)); !inserted)
        {
            iter->second = failure(ErrorCode::DuplicateKey, file, scoped_key);
        }
    }
    return rows;
}

auto selection(const DriverIndex& drivers, const std::map<LapKey, TimingRow>& timing, std::string_view driver_code,
               int lap_number) -> Result<LapKey>
{
    if (!valid_driver_code(driver_code) || lap_number <= 0)
    {
        return failure(ErrorCode::InvalidSelection);
    }
    LapKey key{std::string(driver_code), lap_number};
    if (!drivers.contains(driver_code))
    {
        return failure(ErrorCode::UnknownDriver, drivers_file, key);
    }
    if (!timing.contains(key))
    {
        return failure(ErrorCode::UnknownLap, session_table_file, key);
    }
    return key;
}

auto reconcile(const TimingRow& shared, const TimingRow& local, const LapKey& key, Lap& lap) -> RecordedTiming
{
    const auto agree = [&]<typename T>(const T& a, const T& b, std::string_view field)
    {
        if (a == b)
        {
            return a;
        }
        lap.diagnostics.push_back({DiagnosticCode::TimingMismatch, key, lap.driver_table, std::string(field)});
        return T{};
    };

    RecordedTiming result;
    result.lap_seconds = agree(shared.timing.lap_seconds, local.timing.lap_seconds, "time");
    for (std::size_t i = 0; i < result.sector_seconds.size(); ++i)
    {
        result.sector_seconds[i] =
            agree(shared.timing.sector_seconds[i], local.timing.sector_seconds[i], timing_fields[i + 3]);
    }
    result.deleted = agree(shared.timing.deleted, local.timing.deleted, "del");
    result.pit_in = agree(std::pair{shared.timing.pit_in, shared.pit_in_marker},
                          std::pair{local.timing.pit_in, local.pit_in_marker}, "pin")
                        .first;
    result.pit_out = agree(std::pair{shared.timing.pit_out, shared.pit_out_marker},
                           std::pair{local.timing.pit_out, local.pit_out_marker}, "pout")
                         .first;
    return result;
}

auto read_trace(const RaceSource& source, const LapKey& key, const fs::path& file) -> Result<TelemetryTrace>
{
    const auto json = read_json(source.root, file, lap_file_limit, NumberOverflow::MarkInvalidSample);
    if (!json)
    {
        return std::unexpected(json.error());
    }
    const auto* tel = member(*json, "tel");
    if (!tel)
    {
        return failure(ErrorCode::InvalidSchema, file, key, "tel");
    }
    const auto columns = checked_columns(*tel, trace_fields, trace_fields.size(), file, ErrorCode::TooManySamples);
    if (!columns)
    {
        return std::unexpected(columns.error());
    }
    TelemetryTrace trace{source, key, file, {}, {}};
    trace.samples.reserve(columns->front()->size());
    std::array<bool, trace_fields.size()> invalid{};
    for (std::size_t i = 0; i < columns->front()->size(); ++i)
    {
        TelemetrySample sample;
        const std::array numeric{&sample.time_seconds, &sample.distance_metres, &sample.speed_kmh,
                                 &sample.throttle_percent};
        for (std::size_t channel = 0; channel < numeric.size(); ++channel)
        {
            *numeric[channel] = finite_number((*(*columns)[channel])[i]);
        }
        if (sample.speed_kmh && *sample.speed_kmh < 0)
        {
            sample.speed_kmh.reset();
        }
        if (sample.throttle_percent && (*sample.throttle_percent < 0 || *sample.throttle_percent > 100))
        {
            sample.throttle_percent.reset();
        }
        for (std::size_t channel = 0; channel < numeric.size(); ++channel)
        {
            invalid[channel] |= !numeric[channel]->has_value();
        }
        if (const auto brake = finite_number((*(*columns)[4])[i]); brake && (*brake == 0 || *brake == 1))
        {
            sample.brake_active = *brake == 1;
        }
        else
        {
            invalid[4] = true;
        }
        trace.samples.push_back(sample);
    }
    for (std::size_t channel = 0; channel < invalid.size(); ++channel)
    {
        if (invalid[channel])
        {
            trace.diagnostics.push_back({trace_diagnostics[channel], key, file, std::string(trace_fields[channel])});
        }
    }
    return trace;
}
} // namespace

auto Session::source() const -> const RaceSource&
{
    return m_source;
}

auto Session::drivers() const -> const std::map<std::string, Driver, std::less<>>&
{
    return m_drivers;
}

auto load_session(const fs::path& race_root) -> Result<Session>
{
    auto root = resolve_root(race_root);
    if (!root)
    {
        return std::unexpected(std::move(root.error()));
    }
    auto source = load_source(std::move(*root));
    if (!source)
    {
        return std::unexpected(std::move(source.error()));
    }
    auto drivers = load_drivers(source->root);
    if (!drivers)
    {
        return std::unexpected(std::move(drivers.error()));
    }
    auto timing = load_session_timing(source->root, *drivers);
    if (!timing)
    {
        return std::unexpected(std::move(timing.error()));
    }
    Session session;
    session.m_source = std::move(*source);
    session.m_drivers = std::move(*drivers);
    session.m_timing = std::move(*timing);
    return session;
}

auto load_lap(const Session& session, std::string_view driver_code, int lap_number) -> Result<Lap>
{
    const auto key = selection(session.m_drivers, session.m_timing, driver_code, lap_number);
    if (!key)
    {
        return std::unexpected(key.error());
    }
    const auto file = fs::path(key->driver_code) / "laptimes.json";
    auto rows = load_driver_timing(session.m_source, file, *key);
    if (!rows)
    {
        rows.error().lap = *key;
        return std::unexpected(std::move(rows.error()));
    }

    Lap lap{session.m_source, *key, {}, false, session_table_file, file, {}};
    const auto& shared = session.m_timing;
    for (auto row = shared.lower_bound(LapKey{key->driver_code, 1});
         row != shared.end() && row->first.driver_code == key->driver_code; ++row)
    {
        const auto local = rows->find(row->first);
        if (local == rows->end())
        {
            lap.diagnostics.push_back({DiagnosticCode::MissingDriverRow, row->first, file, {}});
        }
        else if (!local->second)
        {
            const auto& error = local->second.error();
            const auto code = error.code == ErrorCode::DuplicateKey ? DiagnosticCode::DuplicateDriverRow
                                                                    : DiagnosticCode::InvalidDriverRow;
            lap.diagnostics.push_back({code, row->first, file, error.field});
        }
        else
        {
            const auto previous_diagnostics = lap.diagnostics.size();
            auto merged = reconcile(row->second, *local->second, row->first, lap);
            if (row->first == *key)
            {
                lap.timing = std::move(merged);
                lap.consistent_join = lap.diagnostics.size() == previous_diagnostics;
            }
        }
    }
    for (const auto& row : *rows)
    {
        if (!shared.contains(row.first))
        {
            lap.diagnostics.push_back({DiagnosticCode::ExtraDriverRow, row.first, file, {}});
        }
    }
    return lap;
}

auto load_trace(const Session& session, std::string_view driver_code, int lap_number) -> Result<TelemetryTrace>
{
    const auto key = selection(session.m_drivers, session.m_timing, driver_code, lap_number);
    if (!key)
    {
        return std::unexpected(key.error());
    }
    const auto file = fs::path(key->driver_code) / (std::to_string(key->lap_number) + "_tel.json");
    auto result = read_trace(session.m_source, *key, file);
    if (!result)
    {
        result.error().lap = *key;
    }
    return result;
}
} // namespace f1_pulse::telemetry
