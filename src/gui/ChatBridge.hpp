#pragma once

#include "ai/IAIEngine.hpp"
#include "services/InferenceService.hpp"

#include <QObject>
#include <QString>

#include <cstddef>
#include <cstdint>
#include <expected>
#include <functional>
#include <memory>
#include <string>
#include <thread>

namespace f1_pulse::gui
{
/// Outcome of one model load: an initialized engine plus the setup log, or the setup error text.
struct LoadedEngine
{
    std::unique_ptr<ai::IAIEngine> engine;
    std::string log;
};
using LoadResult = std::expected<LoadedEngine, std::string>;

/// Loads and initializes an engine. Runs on the bridge's loader thread, never on the GUI thread.
using EngineLoader = std::function<LoadResult()>;

/// Connects the QML chat panel to services::InferenceService (TASK-007 §3.1, T1-T6).
///
/// Lives on the GUI thread. Worker threads (the model loader and the inference worker) never call its
/// methods or emit its signals: they only post a value-capturing functor with Qt::QueuedConnection.
/// Every accepted request gets a new id; events of any other id are dropped (T3).
class ChatBridge final : public QObject
{
    Q_OBJECT
    Q_PROPERTY(State state READ state NOTIFY stateChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY stateChanged)
    Q_PROPERTY(QString modelName READ modelName CONSTANT)
    Q_PROPERTY(QString liveAnswer READ liveAnswer NOTIFY liveAnswerChanged)
    /// False while no comparison is selected (e.g. a lap is loading): the chat input stays disabled.
    Q_PROPERTY(bool hasContext READ hasContext NOTIFY contextChanged)
    Q_PROPERTY(QString contextLabel READ contextLabel NOTIFY contextChanged)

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
        Failed,
        ContextOverflow,
    };
    Q_ENUM(Outcome)

    static constexpr std::size_t max_question_bytes = 1024;
    static constexpr std::uint32_t answer_token_budget = 512;

    /// Starts `loader` on a std::thread; the bridge is Loading until its result arrives.
    ChatBridge(EngineLoader loader, QString model_name, QObject* parent = nullptr);

    /// Takes an engine that is already initialized (used by tests); the bridge starts Ready.
    ChatBridge(std::unique_ptr<ai::IAIEngine> engine, QString model_name, QObject* parent = nullptr);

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

    /// Replaces the grounding context (empty: none). Cancels any active request and resets the busy state.
    Q_INVOKABLE void setContext(const QString& context, const QString& label);

    /// Submits `question` grounded in the current context. Returns false, without any event, when the bridge is
    /// not Ready, there is no context, the question is empty or longer than max_question_bytes in UTF-8, or the
    /// service rejects the request.
    Q_INVOKABLE bool ask(const QString& question);

    /// Requests cancellation of the active request; its terminal event still arrives.
    Q_INVOKABLE void stop();

    /// Idempotent: closes admission, cancels, joins the loader thread, joins the inference worker, then releases
    /// the engine. Blocks while llama.cpp is still loading the model (T6).
    void shutdown();

  signals:
    void stateChanged();
    void contextChanged();
    void liveAnswerChanged();
    void chunkReceived(const QString& text);
    void answerFinished(f1_pulse::gui::ChatBridge::Outcome outcome, const QString& detail);

  private:
    void setState(State state, QString status_text = {});
    void onLoaded(LoadResult result);
    void onEvent(std::uint64_t request_id, const ai::GenerationEvent& event);

    State m_state;
    QString m_status_text;
    QString m_model_name;
    QString m_live_answer;
    std::string m_context;
    QString m_context_label;
    std::unique_ptr<services::InferenceService> m_service;
    std::uint64_t m_next_request_id{1};
    std::uint64_t m_current_request_id{0};
    bool m_shut_down{false};
    std::thread m_loader;
};
} // namespace f1_pulse::gui
