#pragma once

#include "ai/IAIEngine.hpp"
#include "assistant/TelemetryContext.hpp"

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVariantMap>

#include <cstddef>

class QSettings;

namespace f1_pulse::gui
{
/// The settings one request uses: the answer style for the system text, sampling, and the history depth.
struct AnswerSettings
{
    assistant::AnswerStyle style;
    ai::SamplingParams sampling;
    std::size_t history_turns{};
};

/// The settings a model load uses. They take effect only through a reload.
struct ModelSettings
{
    QString path;         // resolved for loading: never relative to the working directory
    int context_tokens{}; // 0 = automatic
    int cpu_threads{};    // 0 = automatic

    friend auto operator==(const ModelSettings&, const ModelSettings&) -> bool = default;
};

/// Persistent user settings (TASK-008 K4) over an injected QSettings, which must outlive this object.
///
/// Lives on the GUI thread. A stored value that is unreadable or out of range falls back to its default and the
/// store is repaired; when any value fell back while loading, settingsReset() is emitted once, queued, so that
/// QML connected before the event loop starts still receives it (E13). An absent value is a silent default.
/// Setters ignore invalid values and persist valid ones at once.
class AppSettings final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(AnswerLanguage answerLanguage READ answerLanguage WRITE setAnswerLanguage NOTIFY answerLanguageChanged)
    Q_PROPERTY(Detail detail READ detail WRITE setDetail NOTIFY detailChanged)
    Q_PROPERTY(int maxAnswerTokens READ maxAnswerTokens WRITE setMaxAnswerTokens NOTIFY maxAnswerTokensChanged)
    Q_PROPERTY(double temperature READ temperature WRITE setTemperature NOTIFY temperatureChanged)
    Q_PROPERTY(double topP READ topP WRITE setTopP NOTIFY topPChanged)
    Q_PROPERTY(int historyTurns READ historyTurns WRITE setHistoryTurns NOTIFY historyTurnsChanged)
    Q_PROPERTY(QString modelPath READ modelPath WRITE setModelPath NOTIFY modelPathChanged)
    /// 0 (automatic) or one of contextTokenOptions().
    Q_PROPERTY(int contextTokens READ contextTokens WRITE setContextTokens NOTIFY contextTokensChanged)
    Q_PROPERTY(QList<int> contextTokenOptions READ contextTokenOptions CONSTANT)
    /// 0 (automatic) or 1..maxCpuThreads.
    Q_PROPERTY(int cpuThreads READ cpuThreads WRITE setCpuThreads NOTIFY cpuThreadsChanged)
    /// Logical cores the host reports; 0 when unknown.
    Q_PROPERTY(int detectedCores READ detectedCores CONSTANT)
    /// The largest explicit thread count: the detected cores, at most the configurator's limit; 0 when unknown.
    Q_PROPERTY(int maxCpuThreads READ maxCpuThreads CONSTANT)
    /// True while the model settings differ from the ones the last load used.
    Q_PROPERTY(bool pendingModelChange READ pendingModelChange NOTIFY pendingModelChangeChanged)
    /// The settings footer (S14): the build's version and llama.cpp backend.
    Q_PROPERTY(QString appVersion READ appVersion CONSTANT)
    Q_PROPERTY(QString backend READ backend CONSTANT)

  public:
    enum class AnswerLanguage
    {
        Auto,
        Ukrainian,
        English,
    };
    Q_ENUM(AnswerLanguage)

    enum class Detail
    {
        Brief,
        Balanced,
        Detailed,
    };
    Q_ENUM(Detail)

    struct Environment
    {
        int detected_cores{};       // 0 when unknown: only automatic threads are valid then
        QString default_model_path; // used when no model path is stored
        QStringList model_search_dirs{}; // where a relative model path resolves, in order (resolve_model_path)
        QString app_version{};           // the settings footer (S14), e.g. "v0.2"
        QString backend{};               // the llama.cpp backend this build uses, e.g. "CPU"
    };

    static constexpr int min_answer_tokens = 128;
    static constexpr int max_answer_tokens = 1024;
    static constexpr int max_history_turns = 4;

    AppSettings(QSettings& store, Environment environment, QObject* parent = nullptr);

    auto answerLanguage() const -> AnswerLanguage;
    auto detail() const -> Detail;
    auto maxAnswerTokens() const -> int;
    auto temperature() const -> double;
    auto topP() const -> double;
    auto historyTurns() const -> int;
    auto modelPath() const -> QString;
    auto contextTokens() const -> int;
    static auto contextTokenOptions() -> QList<int>;
    auto cpuThreads() const -> int;
    auto detectedCores() const -> int;
    auto maxCpuThreads() const -> int;
    auto pendingModelChange() const -> bool;
    auto appVersion() const -> QString;
    auto backend() const -> QString;

    void setAnswerLanguage(AnswerLanguage language);
    void setDetail(Detail detail);
    void setMaxAnswerTokens(int tokens);
    void setTemperature(double temperature);
    void setTopP(double top_p);
    void setHistoryTurns(int turns);
    void setModelPath(const QString& path);
    void setContextTokens(int tokens);
    void setCpuThreads(int threads);

    /// Restores and persists every default. Does not emit settingsReset(), which reports an unreadable store.
    Q_INVOKABLE void resetToDefaults();

    /// Checks a model file before it is chosen: {ok: bool, error: string}. The error is the inline field text.
    /// Reads the first bytes of the file synchronously.
    Q_INVOKABLE QVariantMap validateModelFile(const QString& path) const;
    /// The local path of a file dialog's URL, with '/' separators: "D:/m.gguf", "/home/m.gguf", or
    /// "//server/share/m.gguf" for a network share. Empty for a URL that is not a local file.
    Q_INVOKABLE QString localPath(const QUrl& url) const;

    /// The values the next request uses.
    auto answerSettings() const -> AnswerSettings;

    /// The current model settings.
    auto modelSettings() const -> ModelSettings;

    /// Records the current model settings as the ones a load is using now, and returns them.
    auto markModelApplied() -> ModelSettings;

  signals:
    void answerLanguageChanged();
    void detailChanged();
    void maxAnswerTokensChanged();
    void temperatureChanged();
    void topPChanged();
    void historyTurnsChanged();
    void modelPathChanged();
    void contextTokensChanged();
    void cpuThreadsChanged();
    void pendingModelChangeChanged();
    void settingsReset();

  private:
    void load();
    void updatePending();

    QSettings& m_store;
    Environment m_environment;
    AnswerLanguage m_language{AnswerLanguage::Auto};
    Detail m_detail{Detail::Balanced};
    int m_max_answer_tokens{512};
    double m_temperature{0.2};
    double m_top_p{0.9};
    int m_history_turns{max_history_turns};
    QString m_model_path;
    int m_context_tokens{0};
    int m_cpu_threads{0};
    ModelSettings m_applied;
    bool m_pending{false};
};
} // namespace f1_pulse::gui
