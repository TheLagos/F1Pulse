#pragma once

#include "ai/IAIEngine.hpp"
#include "assistant/Conversation.hpp"
#include "gui/ChatMessageModel.hpp"
#include "gui/ComparisonContext.hpp"
#include "gui/ModelPreflight.hpp"
#include "services/InferenceService.hpp"

#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QVariant>
#include <QVariantList>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <string>
#include <stop_token>
#include <thread>

namespace f1_pulse::gui
{
class AppSettings;
struct AnswerSettings;

/// Outcome of one model load: an initialized engine, the setup log and its context size in tokens, or the error.
struct LoadedEngine
{
    std::unique_ptr<ai::IAIEngine> engine;
    std::string log;
    std::uint32_t context_tokens{};
};
using LoadResult = std::expected<LoadedEngine, LoadError>;

/// Loads and initializes an engine for `request`. Runs on the bridge's loader thread, never on the GUI thread.
using EngineLoader = std::function<LoadResult(const ModelRequest&)>;

/// Connects the QML chat panel to services::InferenceService (TASK-007 §3.1, T1-T6) and keeps one multi-turn
/// chat about the selected comparison (TASK-008 K6): a new comparison key starts a new chat.
///
/// Lives on the GUI thread. Worker threads (the model loader and the inference worker) never call its
/// methods or emit its signals: they only post a value-capturing functor with Qt::QueuedConnection.
/// Every accepted request gets a new id; events of any other id are dropped (T3).
class ChatBridge final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(State state READ state NOTIFY stateChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY stateChanged)
    /// The GGUF file stem of the model loaded or being loaded.
    Q_PROPERTY(QString modelName READ modelName NOTIFY modelNameChanged)
    /// Why the last load failed (None otherwise), with its detail text.
    Q_PROPERTY(ErrorKind errorKind READ errorKind NOTIFY errorChanged)
    Q_PROPERTY(QString errorDetail READ errorDetail NOTIFY errorChanged)
    /// For NotEnoughMemory: formatted sizes such as "4.25 GiB"; otherwise null.
    Q_PROPERTY(QVariant requiredRam READ requiredRam NOTIFY errorChanged)
    Q_PROPERTY(QVariant availableRam READ availableRam NOTIFY errorChanged)
    /// True once requestClose() was called while the model was loading. llama.cpp cannot interrupt a load, so that
    /// close waits for the load's result and completes in onLoaded() (E16); the window shows the S20B load-wait
    /// scrim meanwhile. A close in any other state never sets it. It is set at most once and never cleared, so it
    /// stays true after closeReady(): it records how the close began, not that a wait is still running.
    Q_PROPERTY(bool closingWaitsForLoad READ closingWaitsForLoad NOTIFY closingWaitsForLoadChanged)
    Q_PROPERTY(QString liveAnswer READ liveAnswer NOTIFY liveAnswerChanged)
    /// True while a submitted request has not sent its terminal event, including one that Stop, New chat or a
    /// comparison change abandoned and that is still returning from the engine (up to about 10 s on CPU). A reload
    /// is refused meanwhile, so "Apply and reload model" is disabled: it would wait for that request on the GUI thread.
    Q_PROPERTY(bool answerFinishing READ answerFinishing NOTIFY answerFinishingChanged)
    /// False while no comparison is selected (e.g. a lap is loading): the chat input stays disabled.
    Q_PROPERTY(bool hasContext READ hasContext NOTIFY contextChanged)
    Q_PROPERTY(QString contextLabel READ contextLabel NOTIFY contextChanged)
    /// The context document as a list of {title, lines}; empty without a context.
    Q_PROPERTY(QVariantList contextSections READ contextSections NOTIFY contextChanged)
    /// Bytes of the fixed part of every prompt: the system instructions and the context; null without a context.
    Q_PROPERTY(QVariant contextBytes READ contextBytes NOTIFY contextBudgetChanged)
    /// Bytes the prompt may take with the loaded context size after the answer's tokens; null while no model is
    /// loaded. Uses the same bytes / 2.5 + 10 % estimate as the prompt budget.
    Q_PROPERTY(QVariant contextBudgetBytes READ contextBudgetBytes NOTIFY contextBudgetChanged)
    Q_PROPERTY(f1_pulse::gui::ChatMessageModel* messages READ messages CONSTANT)

  public:
    enum class State
    {
        Loading,
        Ready,
        Busy,
        Failed,
        Closing,
    };
    Q_ENUM(State)

    enum class Outcome
    {
        Done,
        Cancelled,
        Error, // the model failed or returned an empty answer; not "Failed", a State key (QML shares the scope)
        ContextOverflow,
    };
    Q_ENUM(Outcome)

    enum class ErrorKind
    {
        None,
        UnsupportedModel,
        NotEnoughMemory,
        ModelNotFound, // errorDetail is the full path that was looked at
        LoadFailed,
    };
    Q_ENUM(ErrorKind)

    /// Why ask() did or did not take a question; the composer names the reason.
    enum class AskResult
    {
        Sent,          // accepted; an answer, or an inline Overflow, follows
        TooLong,       // over max_question_bytes in UTF-8
        QueueFull,     // too many stopped answers are still waiting to end
        ServiceClosed, // the inference service no longer takes requests
        Unavailable,   // not Ready, no context, or an empty question
    };
    Q_ENUM(AskResult)

    /// The assistant.context fit test assumes this limit.
    static constexpr std::size_t max_question_bytes = 1024;

    /// Starts `loader` on a std::thread with the current model settings, which become the applied ones; the bridge
    /// is Loading until its result arrives. `settings` must outlive the bridge; reloadModel() reads it again, and
    /// every question reads its answer settings.
    ChatBridge(EngineLoader loader, AppSettings& settings, QObject* parent = nullptr);

    /// Takes an engine that is already initialized with `context_tokens` (used by tests); the bridge starts Ready
    /// and cannot reload. Without `settings`, questions use the default answer settings.
    ChatBridge(std::unique_ptr<ai::IAIEngine> engine, QString model_name, AppSettings* settings = nullptr,
               std::uint32_t context_tokens = 4096, QObject* parent = nullptr);

    /// Calls shutdown(): joins every thread that can post to this object before QObject teardown.
    ~ChatBridge() override;

    ChatBridge(const ChatBridge&) = delete;
    auto operator=(const ChatBridge&) -> ChatBridge& = delete;

    auto state() const -> State;
    auto statusText() const -> QString;
    auto modelName() const -> QString;
    auto liveAnswer() const -> QString;
    auto hasContext() const -> bool;
    auto contextLabel() const -> QString;
    auto contextSections() const -> QVariantList;
    auto contextBytes() const -> QVariant;
    auto contextBudgetBytes() const -> QVariant;
    auto messages() -> ChatMessageModel*;
    auto errorKind() const -> ErrorKind;
    auto errorDetail() const -> QString;
    auto requiredRam() const -> QVariant;
    auto availableRam() const -> QVariant;
    auto closingWaitsForLoad() const -> bool;
    auto answerFinishing() const -> bool;
    /// The loaded engine's context size in tokens; 0 while none is loaded.
    auto contextTokens() const -> std::uint32_t;

    /// Replaces the comparison. A different key starts a new chat (stopping a running answer first); the same key
    /// only replaces the document, so a selection's lap loading again keeps its chat.
    void setComparison(const f1_pulse::gui::ComparisonContext& comparison);

    /// Submits `question` with the chat's earlier turns, grounded in the current context. Anything but Sent comes
    /// without any event or message: Unavailable when the bridge is not Ready, there is no context or the question
    /// is empty; TooLong over max_question_bytes in UTF-8; QueueFull or ServiceClosed when the service rejects the
    /// request. A prompt that does not fit the context even without history is Sent as an inline Overflow answer
    /// (answerFinished follows, queued).
    Q_INVOKABLE f1_pulse::gui::ChatBridge::AskResult ask(const QString& question);

    /// Requests cancellation of the active request; its terminal event still arrives and marks the answer
    /// stopped. A stopped answer is not part of the chat's history.
    Q_INVOKABLE void stop();

    /// Stops a running answer and forgets every message and turn; the comparison stays.
    Q_INVOKABLE void newChat();

    /// After an Overflow answer: forgets the earlier turns and asks its question again in the same message.
    /// Returns false when the last answer is not an Overflow or the bridge is not Ready.
    Q_INVOKABLE bool retryWithoutOlder();

    /// Loads the model the settings name now (Ready or Failed only, never while an answer is generated). Releases
    /// the current engine on the GUI thread first, so two models never share RAM; the comparison context stays.
    /// Returns false when refused.
    Q_INVOKABLE bool reloadModel();

    /// Closes without blocking the GUI thread: during a load, waits for its result (closingWaitsForLoad), then
    /// shuts down; otherwise shuts down at once. Emits closeReady() once, when nothing is running any more; a
    /// repeated call while waiting for the load does nothing. After shutdown() (also an external one) it only
    /// reports closeReady, if not reported yet.
    Q_INVOKABLE void requestClose();

    /// Idempotent: closes admission, cancels, joins the loader thread, joins the inference worker, then releases
    /// the engine. Blocks while llama.cpp is still loading the model (T6).
    void shutdown();

  signals:
    void stateChanged();
    void modelNameChanged();
    void errorChanged();
    void closingWaitsForLoadChanged();
    void answerFinishingChanged();
    void closeReady();
    void contextChanged();
    void contextBudgetChanged();
    /// The chat was emptied: newChat() or a new comparison.
    void chatCleared();
    void liveAnswerChanged();
    void chunkReceived(const QString& text);
    void answerFinished(f1_pulse::gui::ChatBridge::Outcome outcome, const QString& detail);

  private:
    void setState(State state, QString status_text = {});
    void setError(ErrorKind kind, QString detail = {}, QVariant required = {}, QVariant available = {});
    void startLoad(const ModelRequest& request);
    /// Emits closeReady() the first time only.
    void reportCloseReady();
    void onLoaded(std::uint64_t load_id, LoadResult result);
    void onEvent(std::uint64_t request_id, const ai::GenerationEvent& event);
    void watchAnswerSettings();
    auto answerSettings() const -> AnswerSettings;
    auto systemText() const -> std::string;
    /// Submits `prompt` for the answer in `m_answer_row`. False when the service refuses it.
    auto submit(const assistant::BuiltPrompt& prompt, const ai::SamplingParams& sampling) -> services::SubmitStatus;
    /// Turns the answer row into an Overflow card and reports it after the caller returns.
    void overflow(const QString& detail);
    void cancelActive();
    void clearChat();
    void clearLiveAnswer();

    State m_state;
    QString m_status_text;
    QString m_model_name;
    QString m_live_answer;
    ComparisonContext m_comparison;
    assistant::Conversation m_conversation;
    ChatMessageModel m_messages;
    int m_answer_row{-1};    // the message the running or last answer fills
    std::string m_question;  // its question, in UTF-8
    bool m_can_retry{false}; // the last answer is an Overflow that a retry without history may fix
    QElapsedTimer m_answer_timer;
    ErrorKind m_error_kind{ErrorKind::None};
    QString m_error_detail;
    QVariant m_required_ram;
    QVariant m_available_ram;
    std::unique_ptr<services::InferenceService> m_service;
    std::uint32_t m_context_tokens{0};
    std::uint64_t m_next_request_id{1};
    std::uint64_t m_current_request_id{0};
    std::stop_source m_request_stop{std::nostopstate}; // stops the submitted request only, queued or running
    std::size_t m_unfinished_requests{0};              // accepted requests whose terminal event has not arrived yet
    bool m_shut_down{false};
    bool m_closing_waits_for_load{false};
    bool m_close_reported{false};
    EngineLoader m_engine_loader;
    AppSettings* m_settings{nullptr};
    std::uint64_t m_load_id{0}; // results of any other load are dropped
    std::thread m_loader;
};
} // namespace f1_pulse::gui
