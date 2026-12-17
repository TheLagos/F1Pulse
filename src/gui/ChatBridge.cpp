#include "gui/ChatBridge.hpp"

#include "assistant/PromptFormat.hpp"
#include "assistant/TelemetryContext.hpp"
#include "gui/AppSettings.hpp"

#include <QByteArray>
#include <QDebug>
#include <QMetaObject>

#include <exception>
#include <string_view>
#include <type_traits>
#include <utility>
#include <variant>

namespace f1_pulse::gui
{
namespace
{
auto to_qstring(std::string_view text) -> QString
{
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

/// The answer settings of a bridge without AppSettings: AppSettings' defaults, the CLI's sampling (TASK-006).
auto default_answer_settings() -> AnswerSettings
{
    AnswerSettings settings;
    settings.sampling.stop_sequences = assistant::llama3_stop_sequences();
    settings.sampling.temperature = 0.2f;
    settings.sampling.top_p = 0.9f;
    settings.sampling.max_tokens = 512;
    settings.history_turns = static_cast<std::size_t>(AppSettings::max_history_turns);
    return settings;
}

/// The system turn's text around the context, as Conversation formats it.
constexpr std::string_view context_heading = "\n\nCONTEXT\n";

auto is_blank(const QString& text) -> bool
{
    return text.trimmed().isEmpty();
}

auto load_failed(std::string detail) -> LoadResult
{
    return std::unexpected(LoadError{LoadErrorKind::LoadFailed, std::move(detail)});
}

/// Runs on the loader thread: an exception must not escape a std::thread.
auto run_loader(const EngineLoader& loader, const ModelRequest& request) -> LoadResult
{
    try
    {
        if (!loader)
        {
            return load_failed("No model loader was configured.");
        }
        return loader(request);
    }
    catch (const std::exception& error)
    {
        return load_failed(std::string{"Model loading failed: "} + error.what());
    }
    catch (...)
    {
        return load_failed("Model loading failed.");
    }
}

auto to_path(const QString& text) -> std::filesystem::path
{
#ifdef _WIN32
    return {text.toStdWString()};
#else
    return {text.toStdString()};
#endif
}

auto to_request(const ModelSettings& settings) -> ModelRequest
{
    return {to_path(settings.path), static_cast<std::uint32_t>(settings.context_tokens),
            static_cast<std::uint32_t>(settings.cpu_threads)};
}

auto file_stem(const std::filesystem::path& path) -> QString
{
    const auto stem = path.stem().u8string();
    return QString::fromUtf8(reinterpret_cast<const char*>(stem.data()), static_cast<qsizetype>(stem.size()));
}

/// Sizes for the memory card, in the CLI's unit: "4.25 GiB". Null when unknown.
auto ram_text(std::optional<std::uint64_t> bytes) -> QVariant
{
    if (!bytes)
    {
        return {};
    }
    constexpr double gib = static_cast<double>(std::uint64_t{1} << 30);
    return QString::number(static_cast<double>(*bytes) / gib, 'f', 2) + QStringLiteral(" GiB");
}

auto error_kind(LoadErrorKind kind) -> ChatBridge::ErrorKind
{
    switch (kind)
    {
    case LoadErrorKind::UnsupportedModel:
        return ChatBridge::ErrorKind::UnsupportedModel;
    case LoadErrorKind::NotEnoughMemory:
        return ChatBridge::ErrorKind::NotEnoughMemory;
    case LoadErrorKind::ModelNotFound:
        return ChatBridge::ErrorKind::ModelNotFound;
    case LoadErrorKind::LoadFailed:
        break;
    }
    return ChatBridge::ErrorKind::LoadFailed;
}
} // namespace

ChatBridge::ChatBridge(EngineLoader loader, AppSettings& settings, QObject* parent)
    : QObject(parent), m_state(State::Loading), m_engine_loader(std::move(loader)), m_settings(&settings)
{
    watchAnswerSettings();
    startLoad(to_request(settings.markModelApplied()));
}

ChatBridge::ChatBridge(std::unique_ptr<ai::IAIEngine> engine, QString model_name, AppSettings* settings,
                       std::uint32_t context_tokens, QObject* parent)
    : QObject(parent), m_state(State::Ready), m_model_name(std::move(model_name)),
      m_service(std::make_unique<services::InferenceService>(std::move(engine))), m_context_tokens(context_tokens),
      m_settings(settings)
{
    watchAnswerSettings();
}

ChatBridge::~ChatBridge()
{
    shutdown();
}

auto ChatBridge::state() const -> State
{
    return m_state;
}

auto ChatBridge::statusText() const -> QString
{
    return m_status_text;
}

auto ChatBridge::modelName() const -> QString
{
    return m_model_name;
}

auto ChatBridge::liveAnswer() const -> QString
{
    return m_live_answer;
}

auto ChatBridge::hasContext() const -> bool
{
    return m_comparison.doc != nullptr;
}

auto ChatBridge::contextLabel() const -> QString
{
    return m_comparison.label;
}

auto ChatBridge::contextSections() const -> QVariantList
{
    QVariantList sections;
    if (!m_comparison.doc)
    {
        return sections;
    }
    for (const auto& section : m_comparison.doc->sections)
    {
        QStringList lines;
        for (const auto& line : section.lines)
        {
            lines << to_qstring(line);
        }
        sections << QVariantMap{{QStringLiteral("title"), to_qstring(section.title)}, {QStringLiteral("lines"), lines}};
    }
    return sections;
}

auto ChatBridge::contextBytes() const -> QVariant
{
    if (!m_comparison.doc)
    {
        return {}; // unknown without a context, never 0
    }
    return static_cast<int>(systemText().size() + context_heading.size() + m_comparison.doc->text.size());
}

auto ChatBridge::contextBudgetBytes() const -> QVariant
{
    const auto answer_tokens = answerSettings().sampling.max_tokens;
    if (m_context_tokens <= answer_tokens)
    {
        return {};
    }
    // The largest prompt whose estimate_tokens() still fits: ceil(bytes * 11 / 25) <= tokens.
    return static_cast<int>(std::uint64_t{m_context_tokens - answer_tokens} * 25 / 11);
}

auto ChatBridge::messages() -> ChatMessageModel*
{
    return &m_messages;
}

auto ChatBridge::errorKind() const -> ErrorKind
{
    return m_error_kind;
}

auto ChatBridge::errorDetail() const -> QString
{
    return m_error_detail;
}

auto ChatBridge::requiredRam() const -> QVariant
{
    return m_required_ram;
}

auto ChatBridge::availableRam() const -> QVariant
{
    return m_available_ram;
}

auto ChatBridge::closingWaitsForLoad() const -> bool
{
    return m_closing_waits_for_load;
}

auto ChatBridge::answerFinishing() const -> bool
{
    return m_unfinished_requests > 0;
}

auto ChatBridge::contextTokens() const -> std::uint32_t
{
    return m_context_tokens;
}

void ChatBridge::setComparison(const ComparisonContext& comparison)
{
    if (m_shut_down)
    {
        return;
    }
    if (comparison.key != m_comparison.key && (m_state == State::Busy || m_messages.rowCount() > 0))
    {
        clearChat(); // stops a running answer first: it was about the previous comparison
    }
    m_comparison = comparison;
    m_conversation.set_context(m_comparison.doc ? m_comparison.doc->text : std::string{});
    emit contextChanged();
    emit contextBudgetChanged();
}

auto ChatBridge::ask(const QString& question) -> AskResult
{
    if (m_shut_down || m_state != State::Ready || !m_service || !m_comparison.doc || is_blank(question))
    {
        return AskResult::Unavailable;
    }
    const QByteArray utf8 = question.toUtf8();
    if (static_cast<std::size_t>(utf8.size()) > max_question_bytes)
    {
        return AskResult::TooLong;
    }

    const auto settings = answerSettings();
    m_conversation.set_system(systemText());
    const auto built = m_conversation.build_prompt(utf8.toStdString(), m_context_tokens, settings.sampling.max_tokens,
                                                   settings.history_turns);
    if (built)
    {
        switch (submit(*built, settings.sampling))
        {
        case services::SubmitStatus::Accepted:
            break;
        case services::SubmitStatus::QueueFull:
            return AskResult::QueueFull;
        case services::SubmitStatus::Closed:
            return AskResult::ServiceClosed;
        case services::SubmitStatus::InvalidCallback:
            return AskResult::Unavailable; // submit() always passes a callback
        }
    }

    m_question = utf8.toStdString();
    m_can_retry = false;
    clearLiveAnswer();
    m_messages.appendUser(question);
    m_answer_row = m_messages.appendAssistant();
    if (!built)
    {
        overflow(QStringLiteral("The question and the lap data do not fit the model's context."));
        return AskResult::Sent;
    }
    setState(State::Busy);
    return AskResult::Sent;
}

void ChatBridge::stop()
{
    if (m_service && m_state == State::Busy)
    {
        m_request_stop.request_stop(); // this answer's own request, even if an older one is still winding down
    }
}

void ChatBridge::newChat()
{
    if (m_shut_down)
    {
        return;
    }
    clearChat();
}

bool ChatBridge::retryWithoutOlder()
{
    if (m_shut_down || m_state != State::Ready || !m_service || !m_comparison.doc || !m_can_retry ||
        m_messages.lastErrorKind() != ChatMessageModel::ErrorKind::Overflow)
    {
        return false;
    }
    const auto settings = answerSettings();
    m_conversation.set_system(systemText());
    const auto built = m_conversation.retry_without_older(m_question, m_context_tokens, settings.sampling.max_tokens);
    if (!built)
    {
        overflow(QStringLiteral("The question and the lap data do not fit the model's context."));
        return true;
    }
    if (submit(*built, settings.sampling) != services::SubmitStatus::Accepted)
    {
        return false;
    }
    m_can_retry = false;
    clearLiveAnswer();
    m_messages.restart(m_answer_row);
    setState(State::Busy);
    return true;
}

bool ChatBridge::reloadModel()
{
    if (m_shut_down || !m_engine_loader || !m_settings || (m_state != State::Ready && m_state != State::Failed) ||
        answerFinishing())
    {
        return false; // a stopped answer still returning from the engine would make shutdown() wait on this thread
    }
    m_current_request_id = 0;
    if (m_service)
    {
        // Joins the worker, which is idle: every submitted request has sent its terminal event.
        m_service->shutdown();
        m_service.reset(); // releases the engine here, on the GUI thread, before the next model loads
    }
    m_context_tokens = 0;
    emit contextBudgetChanged();
    if (m_loader.joinable())
    {
        m_loader.join(); // the previous loader has already reported, so this returns at once
    }
    setError(ErrorKind::None);
    startLoad(to_request(m_settings->markModelApplied()));
    return true;
}

void ChatBridge::requestClose()
{
    if (m_shut_down)
    {
        reportCloseReady(); // e.g. shut down by the app while a close waited for the load: nothing left to wait for
        return;
    }
    if (m_closing_waits_for_load)
    {
        return; // already waiting for the load; onLoaded() reports the close
    }
    if (m_state == State::Loading)
    {
        // llama.cpp cannot be interrupted: finish closing when the load reports, in onLoaded().
        m_closing_waits_for_load = true;
        emit closingWaitsForLoadChanged();
        setState(State::Closing);
        return;
    }
    shutdown();
    reportCloseReady();
}

void ChatBridge::reportCloseReady()
{
    if (!m_close_reported)
    {
        m_close_reported = true;
        emit closeReady();
    }
}

void ChatBridge::shutdown()
{
    if (m_shut_down)
    {
        return;
    }
    m_shut_down = true;
    m_current_request_id = 0;
    setState(State::Closing);

    if (m_service)
    {
        m_service->cancel_current();
    }
    if (m_loader.joinable())
    {
        m_loader.join(); // llama.cpp init cannot be interrupted: waits for the load to finish
    }
    if (m_service)
    {
        m_service->shutdown(); // joins the worker: nothing can post to this object afterwards
        m_service.reset();     // releases the engine
    }
}

void ChatBridge::setState(State state, QString status_text)
{
    if (m_state == state && m_status_text == status_text)
    {
        return;
    }
    m_state = state;
    m_status_text = std::move(status_text);
    emit stateChanged();
}

void ChatBridge::setError(ErrorKind kind, QString detail, QVariant required, QVariant available)
{
    if (m_error_kind == kind && m_error_detail == detail && m_required_ram == required && m_available_ram == available)
    {
        return;
    }
    m_error_kind = kind;
    m_error_detail = std::move(detail);
    m_required_ram = std::move(required);
    m_available_ram = std::move(available);
    emit errorChanged();
}

void ChatBridge::startLoad(const ModelRequest& request)
{
    if (const auto name = file_stem(request.model); name != m_model_name)
    {
        m_model_name = name;
        emit modelNameChanged();
    }
    const auto load_id = ++m_load_id;
    setState(State::Loading);
    // T1/T6: the thread posts one value-capturing functor; `this` is only the queued receiver. shutdown() joins
    // the thread before QObject teardown, and ~QObject discards the functor if it was never delivered.
    m_loader = std::thread(
        [this, loader = m_engine_loader, request, load_id]
        {
            auto result = std::make_shared<LoadResult>(run_loader(loader, request));
            QMetaObject::invokeMethod(
                this, [this, load_id, result] { onLoaded(load_id, std::move(*result)); }, Qt::QueuedConnection);
        });
}

void ChatBridge::onLoaded(std::uint64_t load_id, LoadResult result)
{
    if (m_shut_down || load_id != m_load_id)
    {
        return; // a late or superseded result: its engine is released here, on the GUI thread
    }
    if (m_closing_waits_for_load)
    {
        {
            const auto discarded = std::move(result); // release the engine before reporting the close
        }
        shutdown();
        reportCloseReady();
        return;
    }
    if (!result)
    {
        const auto& error = result.error();
        const auto detail = to_qstring(error.detail);
        setError(error_kind(error.kind), detail, ram_text(error.required), ram_text(error.available));
        setState(State::Failed, detail);
        return;
    }
    if (!result->engine)
    {
        const auto detail = QStringLiteral("The model loader returned no engine.");
        setError(ErrorKind::LoadFailed, detail);
        setState(State::Failed, detail);
        return;
    }
    if (!result->log.empty())
    {
        qInfo().noquote() << to_qstring(result->log);
    }
    m_service = std::make_unique<services::InferenceService>(std::move(result->engine));
    m_context_tokens = result->context_tokens;
    emit contextBudgetChanged();
    setState(State::Ready);
}

void ChatBridge::onEvent(std::uint64_t request_id, const ai::GenerationEvent& event)
{
    // Every terminal event ends its request, stale or not: Done, Failed, and Cancelled, which also covers a request
    // stopped by its caller or skipped by a closing service.
    if (!std::holds_alternative<ai::TextChunk>(event))
    {
        if (m_unfinished_requests == 0)
        {
            // The count stays at 0. A count that drifted low would let reloadModel() join a busy worker.
            qWarning("ChatBridge: request %llu sent more than one final event; the engine broke its contract",
                     static_cast<unsigned long long>(request_id));
        }
        else if (--m_unfinished_requests == 0)
        {
            emit answerFinishingChanged();
        }
    }
    if (m_shut_down || request_id != m_current_request_id)
    {
        return; // T3: stale request
    }

    const auto finish = [this](Outcome outcome, const QString& detail)
    {
        m_current_request_id = 0;
        setState(State::Ready);
        emit answerFinished(outcome, detail);
    };
    const auto seconds = static_cast<double>(m_answer_timer.elapsed()) / 1000.0;

    std::visit(
        [&](const auto& value)
        {
            using Event = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<Event, ai::TextChunk>)
            {
                const auto text = to_qstring(value.text);
                m_live_answer += text;
                m_messages.appendText(m_answer_row, text);
                emit liveAnswerChanged();
                emit chunkReceived(text);
            }
            else if constexpr (std::is_same_v<Event, ai::Done>)
            {
                if (is_blank(m_live_answer))
                {
                    // E12: nothing to show and nothing worth remembering.
                    m_messages.fail(m_answer_row, ChatMessageModel::ErrorKind::Empty);
                    finish(Outcome::Error, QStringLiteral("The model returned an empty answer."));
                    return;
                }
                m_messages.finish(m_answer_row, seconds);
                m_conversation.add_turn(m_question, m_live_answer.toStdString());
                finish(Outcome::Done, {});
            }
            else if constexpr (std::is_same_v<Event, ai::Cancelled>)
            {
                // E11: the partial answer stays on screen but is not part of the history.
                m_messages.finish(m_answer_row, seconds, true);
                finish(Outcome::Cancelled, {});
            }
            else
            {
                const auto detail = to_qstring(value.error.message);
                if (value.error.code == ai::EngineErrorCode::ContextOverflow)
                {
                    m_messages.fail(m_answer_row, ChatMessageModel::ErrorKind::Overflow, detail);
                    m_can_retry = true;
                    finish(Outcome::ContextOverflow, detail);
                    return;
                }
                m_messages.fail(m_answer_row, ChatMessageModel::ErrorKind::GenerationFailed, detail);
                finish(Outcome::Error, detail);
            }
        },
        event);
}
void ChatBridge::watchAnswerSettings()
{
    if (!m_settings)
    {
        return;
    }
    // The system text and the answer's share of the context set contextBytes and contextBudgetBytes.
    for (const auto signal :
         {&AppSettings::maxAnswerTokensChanged, &AppSettings::answerLanguageChanged, &AppSettings::detailChanged})
    {
        connect(m_settings, signal, this, &ChatBridge::contextBudgetChanged);
    }
}

auto ChatBridge::answerSettings() const -> AnswerSettings
{
    return m_settings ? m_settings->answerSettings() : default_answer_settings();
}

auto ChatBridge::systemText() const -> std::string
{
    return assistant::system_instructions(m_comparison.mode, answerSettings().style);
}

auto ChatBridge::submit(const assistant::BuiltPrompt& prompt, const ai::SamplingParams& sampling)
    -> services::SubmitStatus
{
    const auto request_id = m_next_request_id++;
    std::stop_source request_stop;
    // T4: runs on the inference worker; it never blocks and never touches bridge state, it only posts.
    const auto status = m_service->submit(prompt.prompt, sampling,
                                          [this, request_id](const ai::GenerationEvent& event)
                                          {
                                              QMetaObject::invokeMethod(
                                                  this, [this, request_id, event] { onEvent(request_id, event); },
                                                  Qt::QueuedConnection);
                                          },
                                          request_stop);
    if (status != services::SubmitStatus::Accepted)
    {
        return status;
    }
    if (++m_unfinished_requests == 1)
    {
        emit answerFinishingChanged();
    }
    m_current_request_id = request_id;
    m_request_stop = std::move(request_stop);
    m_answer_timer.start();
    return status;
}

void ChatBridge::overflow(const QString& detail)
{
    m_messages.fail(m_answer_row, ChatMessageModel::ErrorKind::Overflow, detail);
    m_can_retry = true;
    // Queued, like an engine's events: the caller (the v0.1 panel) adds its pending row after ask() returns.
    // It takes a request id like a submitted answer, so a new chat, comparison or question makes it stale (T3).
    const auto request_id = m_next_request_id++;
    m_current_request_id = request_id;
    QMetaObject::invokeMethod(
        this,
        [this, request_id, detail]
        {
            if (m_shut_down || request_id != m_current_request_id)
            {
                return;
            }
            m_current_request_id = 0;
            emit answerFinished(Outcome::ContextOverflow, detail);
        },
        Qt::QueuedConnection);
}

void ChatBridge::cancelActive()
{
    if (m_state == State::Busy)
    {
        // The abandoned request's remaining events carry an old id and are dropped in onEvent().
        m_request_stop.request_stop();
        m_current_request_id = 0;
        setState(State::Ready);
    }
}

void ChatBridge::clearChat()
{
    cancelActive();
    m_current_request_id = 0; // also makes a queued Overflow report stale
    m_conversation.clear();
    m_messages.clear();
    m_answer_row = -1;
    m_question.clear();
    m_can_retry = false;
    clearLiveAnswer();
    emit chatCleared();
}

void ChatBridge::clearLiveAnswer()
{
    if (!m_live_answer.isEmpty())
    {
        m_live_answer.clear();
        emit liveAnswerChanged();
    }
}
} // namespace f1_pulse::gui
