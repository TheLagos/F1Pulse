#include "gui/ChatBridge.hpp"

#include "assistant/PromptFormat.hpp"
#include "assistant/TelemetryContext.hpp"

#include <QByteArray>
#include <QDebug>
#include <QMetaObject>

#include <array>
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

/// Same sampling as the CLI (TASK-006).
auto sampling_params() -> ai::SamplingParams
{
    ai::SamplingParams params;
    params.stop_sequences = assistant::llama3_stop_sequences();
    params.temperature = 0.2f;
    params.top_p = 0.9f;
    params.max_tokens = ChatBridge::answer_token_budget;
    return params;
}

/// Runs on the loader thread: an exception must not escape a std::thread.
auto run_loader(const EngineLoader& loader) -> LoadResult
{
    try
    {
        if (!loader)
        {
            return std::unexpected(std::string{"No model loader was configured."});
        }
        return loader();
    }
    catch (const std::exception& error)
    {
        return std::unexpected(std::string{"Model loading failed: "} + error.what());
    }
    catch (...)
    {
        return std::unexpected(std::string{"Model loading failed."});
    }
}
} // namespace

ChatBridge::ChatBridge(EngineLoader loader, QString model_name, QObject* parent)
    : QObject(parent), m_state(State::Loading), m_model_name(std::move(model_name))
{
    // T1/T6: the thread posts one value-capturing functor; `this` is only the queued receiver. shutdown() joins
    // the thread before QObject teardown, and ~QObject discards the functor if it was never delivered.
    m_loader = std::thread(
        [this, loader = std::move(loader)]
        {
            auto result = std::make_shared<LoadResult>(run_loader(loader));
            QMetaObject::invokeMethod(this, [this, result] { onLoaded(std::move(*result)); }, Qt::QueuedConnection);
        });
}

ChatBridge::ChatBridge(std::unique_ptr<ai::IAIEngine> engine, QString model_name, QObject* parent)
    : QObject(parent), m_state(State::Ready), m_model_name(std::move(model_name)),
      m_service(std::make_unique<services::InferenceService>(std::move(engine)))
{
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
    return !m_context.empty();
}

auto ChatBridge::contextLabel() const -> QString
{
    return m_context_label;
}

void ChatBridge::setContext(const QString& context, const QString& label)
{
    if (m_shut_down)
    {
        return;
    }
    m_context = context.toStdString();
    m_context_label = label;
    emit contextChanged();
    if (m_state == State::Busy)
    {
        // The abandoned request's remaining events carry an old id and are dropped in onEvent().
        m_service->cancel_current();
        m_current_request_id = 0;
        setState(State::Ready);
    }
    if (!m_live_answer.isEmpty())
    {
        m_live_answer.clear();
        emit liveAnswerChanged();
    }
}

bool ChatBridge::ask(const QString& question)
{
    if (m_shut_down || m_state != State::Ready || !m_service || m_context.empty() || question.trimmed().isEmpty())
    {
        return false;
    }
    const QByteArray utf8 = question.toUtf8();
    if (static_cast<std::size_t>(utf8.size()) > max_question_bytes)
    {
        return false;
    }

    const std::array messages{
        assistant::Message{assistant::Role::System,
                           std::string(assistant::grounding_instructions()) + "\n\nCONTEXT\n" + m_context},
        assistant::Message{assistant::Role::User, utf8.toStdString()}};

    const auto request_id = m_next_request_id++;
    // T4: runs on the inference worker; it never blocks and never touches bridge state, it only posts.
    const auto status = m_service->submit(assistant::format_llama3(messages), sampling_params(),
                                          [this, request_id](const ai::GenerationEvent& event)
                                          {
                                              QMetaObject::invokeMethod(
                                                  this, [this, request_id, event] { onEvent(request_id, event); },
                                                  Qt::QueuedConnection);
                                          });
    if (status != services::SubmitStatus::Accepted)
    {
        return false;
    }

    m_current_request_id = request_id;
    if (!m_live_answer.isEmpty())
    {
        m_live_answer.clear();
        emit liveAnswerChanged();
    }
    setState(State::Busy);
    return true;
}

void ChatBridge::stop()
{
    if (m_service && m_state == State::Busy)
    {
        m_service->cancel_current();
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

void ChatBridge::onLoaded(LoadResult result)
{
    if (m_shut_down)
    {
        return; // the engine is released here, on the GUI thread
    }
    if (!result)
    {
        setState(State::Failed, to_qstring(result.error()));
        return;
    }
    if (!result->engine)
    {
        setState(State::Failed, QStringLiteral("The model loader returned no engine."));
        return;
    }
    if (!result->log.empty())
    {
        qInfo().noquote() << to_qstring(result->log);
    }
    m_service = std::make_unique<services::InferenceService>(std::move(result->engine));
    setState(State::Ready);
}

void ChatBridge::onEvent(std::uint64_t request_id, const ai::GenerationEvent& event)
{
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

    std::visit(
        [&](const auto& value)
        {
            using Event = std::decay_t<decltype(value)>;
            if constexpr (std::is_same_v<Event, ai::TextChunk>)
            {
                const auto text = to_qstring(value.text);
                m_live_answer += text;
                emit liveAnswerChanged();
                emit chunkReceived(text);
            }
            else if constexpr (std::is_same_v<Event, ai::Done>)
            {
                finish(Outcome::Done, {});
            }
            else if constexpr (std::is_same_v<Event, ai::Cancelled>)
            {
                finish(Outcome::Cancelled, {});
            }
            else
            {
                const auto outcome = value.error.code == ai::EngineErrorCode::ContextOverflow ? Outcome::ContextOverflow
                                                                                              : Outcome::Failed;
                finish(outcome, to_qstring(value.error.message));
            }
        },
        event);
}
} // namespace f1_pulse::gui
