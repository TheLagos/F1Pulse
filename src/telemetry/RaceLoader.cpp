#include "Telemetry.hpp"

#define JSON_DIAGNOSTIC_POSITIONS 1
#include "json.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <limits>
#include <ranges>
#include <set>
#include <utility>

#ifdef _WIN32
#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#elif defined(__linux__)
#include <linux/magic.h>
#include <sys/vfs.h>
#endif

namespace f1_pulse::telemetry
{
#ifdef _WIN32
namespace detail
{
auto windows_namespace_path(std::wstring_view path) -> bool
{
    constexpr std::wstring_view separators = L"\\/";
    return path.size() >= 2 && separators.find(path[0]) != separators.npos &&
           separators.find(path[1]) != separators.npos;
}
} // namespace detail
#endif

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

#ifdef _WIN32
auto local_windows_drive(const fs::path& path) -> bool
{
    const auto drive = path.root_name();
    const auto& name = drive.native();
    if (name.size() != 2 || name[1] != L':' || !path.has_root_directory() ||
        !((name[0] >= L'A' && name[0] <= L'Z') || (name[0] >= L'a' && name[0] <= L'z')))
    {
        return false;
    }
    const auto type = GetDriveTypeW(path.root_path().c_str());
    return type == DRIVE_FIXED || type == DRIVE_REMOVABLE || type == DRIVE_CDROM || type == DRIVE_RAMDISK;
}

auto windows_root_has_plain_directories(const fs::path& absolute) -> bool
{
    auto path = absolute.root_path();
    for (const auto& component : absolute.relative_path())
    {
        if (component.empty())
        {
            continue;
        }
        path /= component;
        const auto attributes = GetFileAttributesW(path.c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0 ||
            (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0)
        {
            return false;
        }
    }
    return true;
}
#endif

auto resolve_root(const fs::path& requested) -> Result<fs::path>
{
    if (requested.empty())
    {
        return failure(ErrorCode::InvalidRoot);
    }
#ifdef _WIN32
    if (detail::windows_namespace_path(requested.native()))
    {
        return failure(ErrorCode::InvalidRoot);
    }
#endif
    std::error_code error;
    const auto absolute = fs::absolute(requested, error);
    if (error)
    {
        return failure(ErrorCode::InvalidRoot);
    }
#ifdef _WIN32
    if (!local_windows_drive(absolute) || !windows_root_has_plain_directories(absolute))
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
    if (!local_windows_drive(root))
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

#ifdef __linux__
auto known_network_filesystem(unsigned long type) -> bool
{
    switch (type)
    {
    case NFS_SUPER_MAGIC:
    case SMB_SUPER_MAGIC:
    case CIFS_SUPER_MAGIC:
    case SMB2_SUPER_MAGIC:
    case CEPH_SUPER_MAGIC:
    case CODA_SUPER_MAGIC:
    case AFS_SUPER_MAGIC:
    case AFS_FS_MAGIC:
        return true;
    default:
        return false;
    }
}
#endif

enum class NumberOverflow
{
    Reject,
    MarkInvalidCell,
};

auto normalize_overflow(std::string_view bytes) -> std::optional<std::string>
{
    // The pinned nlohmann DOM parser stops on overflow. Its lexer still recognizes the entire number token.
    auto input = nlohmann::detail::input_adapter(bytes.begin(), bytes.end());
    using Lexer = nlohmann::detail::lexer<Json, decltype(input)>;
    using Token = Lexer::token_type;
    Lexer lexer(std::move(input));
    auto normalized = std::string(bytes);
    constexpr auto invalid_cell = "[]"sv;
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
        if (number.size() < invalid_cell.size() || end < number.size() || end > bytes.size())
        {
            return std::nullopt;
        }
        const auto start = end - number.size();
        if (bytes.substr(start, number.size()) != number)
        {
            return std::nullopt;
        }
        // An empty array is invalid in scalar cells, distinct from explicit missing values.
        // Keep the original offsets for subsequent validation of the untouched tokens.
        auto* destination = normalized.data() + start;
        std::ranges::copy(invalid_cell, destination);
        std::fill(destination + invalid_cell.size(), destination + number.size(), ' ');
    }
    return normalized;
}

struct DuplicateMember
{
    std::string name;
};

auto parse_unique_members(std::string_view bytes) -> Json
{
    std::vector<std::set<std::string>> objects;
    const auto callback = [&](int, Json::parse_event_t event, Json& value)
    {
        switch (event)
        {
        case Json::parse_event_t::object_start:
            objects.emplace_back();
            break;
        case Json::parse_event_t::object_end:
            objects.pop_back();
            break;
        case Json::parse_event_t::key:
        {
            const auto& key = value.get_ref<const std::string&>();
            if (!objects.back().insert(key).second)
            {
                throw DuplicateMember{key};
            }
            break;
        }
        default:
            break;
        }
        return true;
    };
    return Json::parse(bytes, callback);
}

auto parse_json(std::string_view bytes, NumberOverflow overflow) -> Json
{
    try
    {
        return parse_unique_members(bytes);
    }
    catch (const Json::out_of_range& error)
    {
        constexpr int number_overflow_error = 406;
        if (overflow == NumberOverflow::MarkInvalidCell && error.id == number_overflow_error)
        {
            if (const auto normalized = normalize_overflow(bytes))
            {
                return parse_unique_members(*normalized);
            }
        }
        throw;
    }
}

struct JsonDocument
{
    Json value;
    std::string bytes;
};

auto read_json(const fs::path& root, const fs::path& file, std::uintmax_t limit,
               NumberOverflow overflow = NumberOverflow::Reject) -> Result<JsonDocument>
{
    auto resolved = checked_file(root, file);
    if (!resolved)
    {
        return std::unexpected(std::move(resolved.error()));
    }
#ifdef __linux__
    // Check the selected file's own mount. This does not classify all FUSE/9p mounts
    // or prevent network I/O during path resolution and filesystem metadata queries.
    struct statfs filesystem_info{};
    if (::statfs(resolved->c_str(), &filesystem_info) != 0)
    {
        return failure(ErrorCode::UnreadableFile, file);
    }
    if (known_network_filesystem(static_cast<unsigned long>(filesystem_info.f_type)))
    {
        return failure(ErrorCode::UnsafePath, file);
    }
#endif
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
        auto json = parse_json(bytes, overflow);
        return JsonDocument{std::move(json), std::move(bytes)};
    }
    catch (const DuplicateMember& duplicate)
    {
        return failure(ErrorCode::DuplicateKey, file, {}, duplicate.name);
    }
    catch (const Json::exception&)
    {
        return failure(ErrorCode::InvalidJson, file);
    }
}

auto member(const Json& object, std::string_view key) -> const Json*
{
    const auto iter = object.find(key);
    return iter == object.end() ? nullptr : &*iter;
}

struct AuxiliaryColumn
{
    const Json* values = nullptr; // an array parallel to the table's rows, or nullptr
    bool malformed = false;       // the key is present, but its value is not such an array
};

/// Reads an auxiliary column. An absent key is silent; a present key that is not an array of `rows` cells is malformed.
auto auxiliary_column(const Json& object, std::string_view key, std::size_t rows) -> AuxiliaryColumn
{
    const auto* column = member(object, key);
    if (!column)
    {
        return {};
    }
    if (column->is_array() && column->size() == rows)
    {
        return {column, false};
    }
    return {nullptr, true};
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

auto exact_brake_state(const Json& value, std::string_view bytes) -> std::optional<bool>
{
    const auto rounded = finite_number(value);
    if (!rounded || (*rounded != 0 && *rounded != 1))
    {
        return std::nullopt;
    }
    if (value.is_number_integer())
    {
        return *rounded == 1;
    }

    const auto start = value.start_pos();
    const auto end = value.end_pos();
    if (start >= end || end > bytes.size())
    {
        return std::nullopt;
    }
    // The JSON parser has already validated the syntax. Check the mantissa and
    // the decimal position of its only nonzero digit before accepting the state.
    const auto token = bytes.substr(start, end - start);
    const auto exponent_mark = token.find_first_of("eE");
    const auto mantissa = token.substr(0, exponent_mark);
    constexpr auto nonzero_digits = "123456789"sv;
    const auto nonzero = mantissa.find_first_of(nonzero_digits);
    if (*rounded == 0)
    {
        return nonzero == mantissa.npos ? std::optional{false} : std::nullopt;
    }
    if (nonzero == mantissa.npos || mantissa[nonzero] != '1' ||
        mantissa.find_first_of(nonzero_digits, nonzero + 1) != mantissa.npos)
    {
        return std::nullopt;
    }
    int exponent = 0;
    if (exponent_mark != token.npos)
    {
        auto digits = token.substr(exponent_mark + 1);
        if (digits.starts_with('+'))
        {
            digits.remove_prefix(1);
        }
        const auto last = digits.data() + digits.size();
        const auto [end_digits, error] = std::from_chars(digits.data(), last, exponent);
        if (error != std::errc{} || end_digits != last)
        {
            return std::nullopt;
        }
    }
    const auto decimal = mantissa.find('.');
    const auto whole_digits = decimal == mantissa.npos ? mantissa.size() : decimal;
    const auto significant_index = nonzero > whole_digits ? nonzero - 1 : nonzero;
    const auto required_exponent = static_cast<int>(significant_index) - static_cast<int>(whole_digits) + 1;
    return exponent == required_exponent ? std::optional{true} : std::nullopt;
}

auto explicitly_missing(const Json& value) -> bool
{
    return value.is_null() || (value.is_string() && value == "None");
}

auto valid_session_timestamp(std::string_view date) -> bool
{
    // The supported recording is for this date and stores a zone-free clock time.
    if (!date.starts_with("2024-07-07T") || date.size() < 19 || date[13] != ':' || date[16] != ':')
    {
        return false;
    }
    const auto is_digit = [](char digit) { return digit >= '0' && digit <= '9'; };
    const auto in_range = [&](std::size_t start, int max)
    {
        const auto two_digits = date.substr(start, 2);
        return std::ranges::all_of(two_digits, is_digit) && (two_digits[0] - '0') * 10 + (two_digits[1] - '0') <= max;
    };
    return in_range(11, 23) && in_range(14, 59) && in_range(17, 59) &&
           (date.size() == 19 ||
            (date[19] == '.' && date.size() > 20 && std::ranges::all_of(date.substr(20), is_digit)));
}

auto load_source(fs::path root) -> Result<RaceSource>
{
    const auto json = read_json(root, session_info_file, session_file_limit);
    if (!json)
    {
        return std::unexpected(json.error());
    }
    const auto* date = string_value(member(json->value, "t0_date"));
    const auto* session = member(json->value, "session_info");
    const auto* type = session ? string_value(member(*session, "Type")) : nullptr;
    const auto* name = session ? string_value(member(*session, "Name")) : nullptr;
    const auto* meeting = session ? member(*session, "Meeting") : nullptr;
    const auto* event = meeting ? string_value(member(*meeting, "Name")) : nullptr;
    if (!date || !type || !name || !event)
    {
        return failure(ErrorCode::InvalidSchema, session_info_file);
    }
    if (*event != RaceSource::event || *type != RaceSource::session || *name != RaceSource::session)
    {
        return failure(ErrorCode::UnsupportedSession, session_info_file);
    }
    if (!valid_session_timestamp(*date))
    {
        return failure(ErrorCode::UnsupportedSession, session_info_file, {}, "t0_date");
    }
    std::optional<int> expected_laps;
    if (const auto* count = member(json->value, "total_laps"))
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
    const auto* drivers = member(json->value, "drivers");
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
    const auto columns = checked_columns(json->value, timing_fields, 6, file, ErrorCode::TooManyRows);
    if (!columns)
    {
        return std::unexpected(columns.error());
    }

    const auto rows = columns->front()->size();
    const auto rainfall = auxiliary_column(json->value, "wR", rows);
    std::map<LapKey, TimingRow> timing;
    for (std::size_t i = 0; i < rows; ++i)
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
        row->rainfall_malformed = rainfall.malformed;
        if (rainfall.values)
        {
            const auto& cell = (*rainfall.values)[i];
            if (cell.is_boolean())
            {
                row->timing.rainfall = cell.get<bool>();
            }
            else
            {
                row->rainfall_malformed = !explicitly_missing(cell);
            }
        }
        if (const auto [iter, inserted] = timing.emplace(*key, std::move(*row)); !inserted)
        {
            return failure(ErrorCode::DuplicateKey, file, iter->first);
        }
    }
    return timing;
}

auto load_driver_timing(Lap& lap) -> Result<std::map<LapKey, Result<TimingRow>>>
{
    const auto& file = lap.driver_table;
    const auto json = read_json(lap.source.root, file, lap_file_limit, NumberOverflow::MarkInvalidCell);
    if (!json)
    {
        return std::unexpected(json.error());
    }
    const auto columns = checked_columns(json->value, timing_fields, 6, file, ErrorCode::TooManyRows);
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
            lap.diagnostics.push_back({DiagnosticCode::InvalidDriverRow, std::nullopt, file, "lap", i});
            continue;
        }
        // The table's driver and a valid lap number identify where to report a bad driver cell.
        const LapKey scoped_key{lap.key.driver_code, *lap_number};
        const auto* driver = string_value(&(*(*columns)[0])[i]);
        auto row = driver && *driver == lap.key.driver_code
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
    // Rainfall is read from the shared table only.
    result.rainfall = shared.timing.rainfall;
    return result;
}

auto read_trace(const RaceSource& source, const LapKey& key, const fs::path& file) -> Result<TelemetryTrace>
{
    const auto json = read_json(source.root, file, lap_file_limit, NumberOverflow::MarkInvalidCell);
    if (!json)
    {
        return std::unexpected(json.error());
    }
    const auto* tel = member(json->value, "tel");
    if (!tel)
    {
        return failure(ErrorCode::InvalidSchema, file, key, "tel");
    }
    const auto columns = checked_columns(*tel, trace_fields, trace_fields.size(), file, ErrorCode::TooManySamples);
    if (!columns)
    {
        return std::unexpected(columns.error());
    }
    const auto rows = columns->front()->size();
    const std::array positions{auxiliary_column(*tel, "x", rows), auxiliary_column(*tel, "y", rows)};
    std::array malformed_position{positions[0].malformed, positions[1].malformed};
    TelemetryTrace trace{source, key, file, {}, {}};
    trace.samples.reserve(rows);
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
        sample.brake_active = exact_brake_state((*(*columns)[4])[i], json->bytes);
        invalid[4] |= !sample.brake_active.has_value();
        std::array<std::optional<double>, 2> position;
        for (std::size_t axis = 0; axis < positions.size(); ++axis)
        {
            if (positions[axis].values)
            {
                const auto& cell = (*positions[axis].values)[i];
                position[axis] = finite_number(cell);
                malformed_position[axis] |= !position[axis] && !explicitly_missing(cell);
            }
        }
        // A position needs both coordinates, so a single usable column is not read.
        if (positions[0].values && positions[1].values)
        {
            sample.x = position[0];
            sample.y = position[1];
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
    constexpr std::array position_fields{"x", "y"};
    for (std::size_t axis = 0; axis < positions.size(); ++axis)
    {
        if (malformed_position[axis])
        {
            trace.diagnostics.push_back({DiagnosticCode::MalformedValue, key, file, position_fields[axis]});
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

auto Session::lap_numbers(std::string_view driver_code) const -> std::vector<int>
{
    std::vector<int> laps;
    // LapKey orders by driver code, then lap number: one driver's laps are contiguous and ascending.
    for (auto row = m_timing.lower_bound(LapKey{std::string(driver_code), std::numeric_limits<int>::min()});
         row != m_timing.end() && row->first.driver_code == driver_code; ++row)
    {
        laps.push_back(row->first.lap_number);
    }
    return laps;
}

auto Session::recorded_timing(std::string_view driver_code, int lap_number) const -> std::optional<RecordedTiming>
{
    const auto row = m_timing.find(LapKey{std::string(driver_code), lap_number});
    return row == m_timing.end() ? std::nullopt : std::optional{row->second.timing};
}

auto lap_events(const Session& session, int lap_number) -> std::vector<LapEvent>
{
    std::vector<LapEvent> events;
    if (lap_number == 1)
    {
        events.push_back({LapEventKind::Start, std::nullopt});
    }
    std::vector<LapEvent> pit_in;
    std::vector<LapEvent> pit_out;
    bool rain = false;
    for (const auto& code : session.drivers() | std::views::keys)
    {
        const auto timing = session.recorded_timing(code, lap_number);
        if (!timing)
        {
            continue;
        }
        rain = rain || timing->rainfall == true;
        if (timing->pit_in == FlagState::Present)
        {
            pit_in.push_back({LapEventKind::PitIn, code});
        }
        if (timing->pit_out == FlagState::Present)
        {
            pit_out.push_back({LapEventKind::PitOut, code});
        }
    }
    if (rain)
    {
        events.push_back({LapEventKind::Rain, std::nullopt});
    }
    events.insert(events.end(), pit_in.begin(), pit_in.end());
    events.insert(events.end(), pit_out.begin(), pit_out.end());
    return events;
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
    Lap lap{session.m_source, *key, {}, false, session_table_file, file, {}};
    auto rows = load_driver_timing(lap);
    if (!rows)
    {
        rows.error().lap = *key;
        return std::unexpected(std::move(rows.error()));
    }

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
    // Rainfall comes from the shared table only, so a malformed value is reported for the selected lap alone and
    // does not affect the join.
    if (shared.at(*key).rainfall_malformed)
    {
        lap.diagnostics.push_back({DiagnosticCode::MalformedValue, *key, lap.session_table, "wR"});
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
