#include "gui/AppSettings.hpp"

#include "assistant/PromptFormat.hpp"
#include "configurator/ConfigTypes.hpp"
#include "gui/ModelPreflight.hpp"

#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QVariant>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <utility>
#include <vector>

namespace f1_pulse::gui
{
namespace
{
constexpr auto key_language = "answer/language";
constexpr auto key_detail = "answer/detail";
constexpr auto key_max_tokens = "answer/maxTokens";
constexpr auto key_temperature = "answer/temperature";
constexpr auto key_top_p = "answer/topP";
constexpr auto key_history_turns = "answer/historyTurns";
constexpr auto key_model_path = "model/path";
constexpr auto key_context_tokens = "model/contextTokens";
constexpr auto key_cpu_threads = "model/cpuThreads";

// Enumerators are stored by name, in declaration order, so a reordered enum cannot reinterpret a stored value.
constexpr std::array language_names{"Auto", "Ukrainian", "English"};
constexpr std::array detail_names{"Brief", "Balanced", "Detailed"};

constexpr auto default_language = AppSettings::AnswerLanguage::Auto;
constexpr auto default_detail = AppSettings::Detail::Balanced;
constexpr int default_max_answer_tokens = 512;
constexpr double default_temperature = 0.2;
constexpr double default_top_p = 0.9;
constexpr int default_history_turns = AppSettings::max_history_turns;
constexpr int automatic = 0;
// config::validate caps the context at 4096 tokens, so that is the largest explicit choice.
constexpr int max_context_option = 4096;

auto valid_answer_tokens(int tokens) -> bool
{
    return tokens >= AppSettings::min_answer_tokens && tokens <= AppSettings::max_answer_tokens;
}

auto valid_temperature(double value) -> bool
{
    return std::isfinite(value) && value >= 0.0 && value <= 1.0;
}

auto valid_top_p(double value) -> bool
{
    return std::isfinite(value) && value >= 0.5 && value <= 1.0;
}

auto valid_history_turns(int turns) -> bool
{
    return turns >= 0 && turns <= AppSettings::max_history_turns;
}

auto valid_context_tokens(int tokens) -> bool
{
    return tokens == automatic || tokens == max_context_option;
}

auto max_cpu_threads(int detected_cores) -> int
{
    return std::clamp(detected_cores, 0, static_cast<int>(config::MaxThreads));
}

auto valid_cpu_threads(int threads, int detected_cores) -> bool
{
    return threads == automatic || (threads >= 1 && threads <= max_cpu_threads(detected_cores));
}

template <typename Enum, std::size_t N> auto valid_enum(Enum value, const std::array<const char*, N>&) -> bool
{
    const auto index = static_cast<int>(value);
    return index >= 0 && index < static_cast<int>(N);
}

// QSettings returns what an INI file holds as text, and in-process values as their own type: read both as text.
auto to_int(const QVariant& value) -> std::optional<int>
{
    bool ok = false;
    const auto number = value.toString().trimmed().toInt(&ok);
    return ok ? std::optional{number} : std::nullopt;
}

auto to_double(const QVariant& value) -> std::optional<double>
{
    bool ok = false;
    const auto number = value.toString().trimmed().toDouble(&ok);
    return ok && std::isfinite(number) ? std::optional{number} : std::nullopt;
}

template <typename Enum, std::size_t N>
auto to_enum(const QVariant& value, const std::array<const char*, N>& names) -> std::optional<Enum>
{
    const auto text = value.toString();
    for (std::size_t i = 0; i < N; ++i)
    {
        if (text == QLatin1StringView(names[i]))
        {
            return static_cast<Enum>(i);
        }
    }
    return std::nullopt;
}

template <typename Enum, std::size_t N> auto name_of(Enum value, const std::array<const char*, N>& names) -> QString
{
    return QString::fromLatin1(names[static_cast<std::size_t>(value)]);
}

auto to_answer_language(AppSettings::AnswerLanguage language) -> assistant::AnswerLanguage
{
    switch (language)
    {
    case AppSettings::AnswerLanguage::Ukrainian:
        return assistant::AnswerLanguage::Ukrainian;
    case AppSettings::AnswerLanguage::English:
        return assistant::AnswerLanguage::English;
    case AppSettings::AnswerLanguage::Auto:
        break;
    }
    return assistant::AnswerLanguage::Auto;
}

auto to_detail(AppSettings::Detail detail) -> assistant::Detail
{
    switch (detail)
    {
    case AppSettings::Detail::Brief:
        return assistant::Detail::Brief;
    case AppSettings::Detail::Detailed:
        return assistant::Detail::Detailed;
    case AppSettings::Detail::Balanced:
        break;
    }
    return assistant::Detail::Balanced;
}

auto file_check(bool ok, const QString& error = {}) -> QVariantMap
{
    return {{QStringLiteral("ok"), ok}, {QStringLiteral("error"), error}};
}
} // namespace

AppSettings::AppSettings(QSettings& store, Environment environment, QObject* parent)
    : QObject(parent), m_store(store), m_environment(std::move(environment)),
      m_model_path(m_environment.default_model_path)
{
    load();
    m_applied = modelSettings();
}

void AppSettings::load()
{
    // An unreadable store counts as one where every value is bad: start from the defaults and rewrite it.
    bool reset = m_store.status() != QSettings::NoError;
    if (reset)
    {
        m_store.clear();
    }

    // Absent: keep the default silently. Present but unusable: keep the default and report a reset.
    const auto read = [this, &reset]<typename T>(const char* key, T& target, auto parse)
    {
        if (!m_store.contains(QLatin1StringView(key)))
        {
            return;
        }
        if (const std::optional<T> value = parse(m_store.value(QLatin1StringView(key))))
        {
            target = *value;
        }
        else
        {
            reset = true;
        }
    };
    const auto ranged_int = [](auto valid)
    {
        return [valid](const QVariant& value) -> std::optional<int>
        {
            const auto number = to_int(value);
            return number && valid(*number) ? number : std::nullopt;
        };
    };
    const auto ranged_double = [](auto valid)
    {
        return [valid](const QVariant& value) -> std::optional<double>
        {
            const auto number = to_double(value);
            return number && valid(*number) ? number : std::nullopt;
        };
    };

    read(key_language, m_language,
         [](const QVariant& value) { return to_enum<AnswerLanguage>(value, language_names); });
    read(key_detail, m_detail, [](const QVariant& value) { return to_enum<Detail>(value, detail_names); });
    read(key_max_tokens, m_max_answer_tokens, ranged_int(valid_answer_tokens));
    read(key_temperature, m_temperature, ranged_double(valid_temperature));
    read(key_top_p, m_top_p, ranged_double(valid_top_p));
    read(key_history_turns, m_history_turns, ranged_int(valid_history_turns));
    read(key_model_path, m_model_path,
         [](const QVariant& value)
         {
             const auto path = value.toString();
             return path.isEmpty() ? std::nullopt : std::optional{path};
         });
    read(key_context_tokens, m_context_tokens, ranged_int(valid_context_tokens));
    const auto cores = m_environment.detected_cores;
    read(key_cpu_threads, m_cpu_threads,
         ranged_int([cores](int threads) { return valid_cpu_threads(threads, cores); }));

    if (!reset)
    {
        return;
    }
    m_store.setValue(QLatin1StringView(key_language), name_of(m_language, language_names));
    m_store.setValue(QLatin1StringView(key_detail), name_of(m_detail, detail_names));
    m_store.setValue(QLatin1StringView(key_max_tokens), m_max_answer_tokens);
    m_store.setValue(QLatin1StringView(key_temperature), m_temperature);
    m_store.setValue(QLatin1StringView(key_top_p), m_top_p);
    m_store.setValue(QLatin1StringView(key_history_turns), m_history_turns);
    m_store.setValue(QLatin1StringView(key_model_path), m_model_path);
    m_store.setValue(QLatin1StringView(key_context_tokens), m_context_tokens);
    m_store.setValue(QLatin1StringView(key_cpu_threads), m_cpu_threads);
    // Queued: nobody can be connected yet while the constructor runs.
    QMetaObject::invokeMethod(this, &AppSettings::settingsReset, Qt::QueuedConnection);
}

auto AppSettings::answerLanguage() const -> AnswerLanguage
{
    return m_language;
}

auto AppSettings::detail() const -> Detail
{
    return m_detail;
}

auto AppSettings::maxAnswerTokens() const -> int
{
    return m_max_answer_tokens;
}

auto AppSettings::temperature() const -> double
{
    return m_temperature;
}

auto AppSettings::topP() const -> double
{
    return m_top_p;
}

auto AppSettings::historyTurns() const -> int
{
    return m_history_turns;
}

auto AppSettings::modelPath() const -> QString
{
    return m_model_path;
}

auto AppSettings::contextTokens() const -> int
{
    return m_context_tokens;
}

auto AppSettings::contextTokenOptions() -> QList<int>
{
    return {automatic, max_context_option};
}

auto AppSettings::cpuThreads() const -> int
{
    return m_cpu_threads;
}

auto AppSettings::detectedCores() const -> int
{
    return m_environment.detected_cores;
}

auto AppSettings::maxCpuThreads() const -> int
{
    return max_cpu_threads(m_environment.detected_cores);
}

auto AppSettings::pendingModelChange() const -> bool
{
    return m_pending;
}

void AppSettings::setAnswerLanguage(AnswerLanguage language)
{
    if (!valid_enum(language, language_names) || language == m_language)
    {
        return;
    }
    m_language = language;
    m_store.setValue(QLatin1StringView(key_language), name_of(language, language_names));
    emit answerLanguageChanged();
}

void AppSettings::setDetail(Detail detail)
{
    if (!valid_enum(detail, detail_names) || detail == m_detail)
    {
        return;
    }
    m_detail = detail;
    m_store.setValue(QLatin1StringView(key_detail), name_of(detail, detail_names));
    emit detailChanged();
}

void AppSettings::setMaxAnswerTokens(int tokens)
{
    if (!valid_answer_tokens(tokens) || tokens == m_max_answer_tokens)
    {
        return;
    }
    m_max_answer_tokens = tokens;
    m_store.setValue(QLatin1StringView(key_max_tokens), tokens);
    emit maxAnswerTokensChanged();
}

void AppSettings::setTemperature(double temperature)
{
    if (!valid_temperature(temperature) || temperature == m_temperature)
    {
        return;
    }
    m_temperature = temperature;
    m_store.setValue(QLatin1StringView(key_temperature), temperature);
    emit temperatureChanged();
}

void AppSettings::setTopP(double top_p)
{
    if (!valid_top_p(top_p) || top_p == m_top_p)
    {
        return;
    }
    m_top_p = top_p;
    m_store.setValue(QLatin1StringView(key_top_p), top_p);
    emit topPChanged();
}

void AppSettings::setHistoryTurns(int turns)
{
    if (!valid_history_turns(turns) || turns == m_history_turns)
    {
        return;
    }
    m_history_turns = turns;
    m_store.setValue(QLatin1StringView(key_history_turns), turns);
    emit historyTurnsChanged();
}

void AppSettings::setModelPath(const QString& path)
{
    if (path.isEmpty() || path == m_model_path)
    {
        return;
    }
    m_model_path = path;
    m_store.setValue(QLatin1StringView(key_model_path), path);
    emit modelPathChanged();
    updatePending();
}

void AppSettings::setContextTokens(int tokens)
{
    if (!valid_context_tokens(tokens) || tokens == m_context_tokens)
    {
        return;
    }
    m_context_tokens = tokens;
    m_store.setValue(QLatin1StringView(key_context_tokens), tokens);
    emit contextTokensChanged();
    updatePending();
}

void AppSettings::setCpuThreads(int threads)
{
    if (!valid_cpu_threads(threads, m_environment.detected_cores) || threads == m_cpu_threads)
    {
        return;
    }
    m_cpu_threads = threads;
    m_store.setValue(QLatin1StringView(key_cpu_threads), threads);
    emit cpuThreadsChanged();
    updatePending();
}

void AppSettings::resetToDefaults()
{
    setAnswerLanguage(default_language);
    setDetail(default_detail);
    setMaxAnswerTokens(default_max_answer_tokens);
    setTemperature(default_temperature);
    setTopP(default_top_p);
    setHistoryTurns(default_history_turns);
    setModelPath(m_environment.default_model_path);
    setContextTokens(automatic);
    setCpuThreads(automatic);
}

QString AppSettings::localPath(const QUrl& url) const
{
    return url.isLocalFile() ? url.toLocalFile() : QString();
}

QVariantMap AppSettings::validateModelFile(const QString& path) const
{
    if (path.isEmpty())
    {
        return file_check(false, QStringLiteral("Choose a model file"));
    }
    // A UNC path (//server/share/m.gguf or \\server\share\m.gguf). The model loader refuses it, so it is refused
    // here, before the share is touched.
    const auto is_separator = [](QChar c) { return c == u'/' || c == u'\\'; };
    if (path.size() >= 2 && is_separator(path[0]) && is_separator(path[1]))
    {
        return file_check(false, QStringLiteral("Network paths are not supported. Copy the model to a local drive."));
    }
    const QFileInfo info(path);
    if (!info.exists())
    {
        return file_check(false, QStringLiteral("File not found"));
    }
    if (!info.isFile())
    {
        return file_check(false, QStringLiteral("Not a file"));
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
    {
        return file_check(false, QStringLiteral("File cannot be read"));
    }
    // Every GGUF file starts with these four bytes.
    if (file.read(4) != QByteArrayLiteral("GGUF"))
    {
        return file_check(false, QStringLiteral("Not a .gguf file"));
    }
    return file_check(true);
}

auto AppSettings::answerSettings() const -> AnswerSettings
{
    AnswerSettings settings;
    settings.style = {to_answer_language(m_language), to_detail(m_detail)};
    settings.sampling.stop_sequences = assistant::llama3_stop_sequences();
    settings.sampling.temperature = static_cast<float>(m_temperature);
    settings.sampling.top_p = static_cast<float>(m_top_p);
    settings.sampling.max_tokens = static_cast<std::uint32_t>(m_max_answer_tokens);
    settings.history_turns = static_cast<std::size_t>(m_history_turns);
    return settings;
}

auto AppSettings::appVersion() const -> QString
{
    return m_environment.app_version;
}

auto AppSettings::backend() const -> QString
{
    return m_environment.backend;
}

auto AppSettings::modelSettings() const -> ModelSettings
{
    const auto to_path = [](const QString& text) { return std::filesystem::path(text.toStdU16String()); };
    std::vector<std::filesystem::path> dirs;
    for (const auto& dir : m_environment.model_search_dirs)
    {
        dirs.push_back(to_path(dir));
    }
    const auto stored = to_path(m_model_path);
    if (stored.empty() || stored.is_absolute())
    {
        return {m_model_path, m_context_tokens, m_cpu_threads};
    }
    // One separator style in the resolved path: it is shown in full when the file is missing.
    const auto resolved = resolve_model_path(stored, dirs).make_preferred().u16string();
    return {QString::fromStdU16String(resolved), m_context_tokens, m_cpu_threads};
}

auto AppSettings::markModelApplied() -> ModelSettings
{
    m_applied = modelSettings();
    updatePending();
    return m_applied;
}

void AppSettings::updatePending()
{
    const auto pending = modelSettings() != m_applied;
    if (pending == m_pending)
    {
        return;
    }
    m_pending = pending;
    emit pendingModelChangeChanged();
}
} // namespace f1_pulse::gui
