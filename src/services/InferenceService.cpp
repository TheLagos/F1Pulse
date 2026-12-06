#include "InferenceService.hpp"

#include <utility>

namespace f1_pulse::services
{
InferenceService::InferenceService(std::unique_ptr<ai::IAIEngine> engine)
    : m_engine(std::move(engine)), m_closing(!m_engine)
{
    if (m_engine)
    {
        m_worker = std::thread(&InferenceService::run, this);
    }
}

InferenceService::~InferenceService()
{
    shutdown();
}

auto InferenceService::submit(std::string prompt, ai::SamplingParams params, ai::CallbackFunction callback)
    -> SubmitStatus
{
    // Construct and destroy callback targets outside the lock, including on rejection.
    auto request = std::make_unique<Request>(std::move(prompt), std::move(params), std::move(callback));
    {
        const std::lock_guard lock(m_mutex);
        if (m_closing)
        {
            return SubmitStatus::Closed;
        }
        if (!request->callback)
        {
            return SubmitStatus::InvalidCallback;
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
                token = m_active_stop_source.emplace().get_token();
            }
        }

        if (closing)
        {
            request->callback(ai::Cancelled{});
            continue;
        }

        m_engine->infer(request->prompt, request->callback, token, request->params);
        const std::lock_guard lock(m_mutex);
        m_active_stop_source.reset();
    }
}
} // namespace f1_pulse::services
