#include "InferenceService.hpp"

#include <exception>
#include <utility>
#include <variant>

namespace f1_pulse::services
{
InferenceService::InferenceService(std::unique_ptr<ai::IAIEngine> engine)
    : m_engine(std::move(engine)), m_closing(!m_engine)
{
    if (m_engine)
    {
        m_generic_failure.emplace(
            ai::Failed{{ai::EngineErrorCode::DecodeFailed, "Inference backend threw an exception"}});
        m_worker = std::thread(&InferenceService::run, this);
    }
}

InferenceService::~InferenceService()
{
    shutdown();
}

auto InferenceService::submit(std::string prompt, ai::SamplingParams params, ai::CallbackFunction callback,
                              std::stop_source stop_source) -> SubmitStatus
{
    {
        const std::lock_guard lock(m_mutex);
        if (m_closing)
        {
            return SubmitStatus::Closed;
        }
        if (!callback)
        {
            return SubmitStatus::InvalidCallback;
        }
        if (m_queue.size() == max_pending_requests)
        {
            return SubmitStatus::QueueFull;
        }
    }

    // Construct and destroy callback targets outside the lock, including on rejection.
    if (!stop_source.stop_possible())
    {
        stop_source = std::stop_source{}; // a source without stop state could never cancel this request
    }
    auto request =
        std::make_unique<Request>(std::move(prompt), std::move(params), std::move(callback), std::move(stop_source));
    {
        const std::lock_guard lock(m_mutex);
        if (m_closing)
        {
            return SubmitStatus::Closed;
        }
        if (m_queue.size() == max_pending_requests)
        {
            return SubmitStatus::QueueFull;
        }
        m_queue.push_back(std::move(request));
    }

    m_ready.notify_one();
    return SubmitStatus::Accepted;
}

auto InferenceService::cancel_current() noexcept -> bool
{
    std::optional<std::stop_source> source;
    {
        const std::lock_guard lock(m_mutex);
        source = m_active_stop_source;
    }

    if (!source)
    {
        return false;
    }
    // request_stop() can invoke stop callbacks synchronously.
    source->request_stop();
    return true;
}

void InferenceService::shutdown()
{
    {
        const std::lock_guard lock(m_mutex);
        m_closing = true;
    }

    cancel_current();
    m_ready.notify_one();
    if (m_worker.joinable())
    {
        m_worker.join();
    }
}

void InferenceService::run()
{
    for (;;)
    {
        std::unique_ptr<Request> request;
        std::stop_token token;
        bool closing;
        {
            std::unique_lock lock(m_mutex);
            m_ready.wait(lock, [this] { return m_closing || !m_queue.empty(); });
            if (m_queue.empty())
            {
                return;
            }

            request = std::move(m_queue.front());
            m_queue.pop_front();
            closing = m_closing;
            if (!closing)
            {
                token = m_active_stop_source.emplace(std::move(request->stop_source)).get_token();
            }
        }

        // Skipped during shutdown, or stopped by its caller while it was still queued.
        if (closing || token.stop_requested())
        {
            if (!closing)
            {
                const std::lock_guard lock(m_mutex);
                m_active_stop_source.reset();
            }
            request->callback(ai::Cancelled{});
            continue;
        }

        bool terminal_forwarded = false;
        try
        {
            // The deleter clears the active state at scope exit without deleting the member.
            const auto clear_active = [this](std::optional<std::stop_source>* active) noexcept
            {
                const std::lock_guard lock(m_mutex);
                active->reset();
            };
            const std::unique_ptr<std::optional<std::stop_source>, decltype(clear_active)> active(&m_active_stop_source,
                                                                                                  clear_active);

            // A throwing user callback violates the callback contract and must not enter the backend catch handlers.
            const ai::CallbackFunction forward = [&](const ai::GenerationEvent& event) noexcept
            {
                terminal_forwarded = terminal_forwarded || !std::holds_alternative<ai::TextChunk>(event);
                request->callback(event);
            };
            m_engine->infer(request->prompt, forward, token, request->params);
            continue;
        }
        catch (const std::exception&)
        {
            // Report a generic failure without the backend's exception details.
        }
        catch (...)
        {
            // Non-standard exceptions use the same failure event.
        }

        if (!terminal_forwarded)
        {
            request->callback(*m_generic_failure);
        }
    }
}
} // namespace f1_pulse::services
