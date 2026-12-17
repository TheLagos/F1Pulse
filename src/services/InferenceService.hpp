#pragma once

#include "ai/IAIEngine.hpp"

#include <condition_variable>
#include <cstddef>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <stop_token>
#include <string>
#include <thread>

namespace f1_pulse::services
{
/// @brief Admission result for a generation request, checked in the order Closed, InvalidCallback, QueueFull.
enum class SubmitStatus
{
    Accepted,
    QueueFull,
    Closed,
    InvalidCallback,
};

/// @brief Owns an initialized engine and processes generation requests in FIFO order on one worker thread.
/// Keep the service alive while other threads call submit() or cancel_current(). Externally serialize shutdown()
/// and destruction, and perform both from outside the worker.
class InferenceService
{
  public:
    /// @brief Takes exclusive ownership of an already-initialized engine. A null engine creates a closed service.
    explicit InferenceService(std::unique_ptr<ai::IAIEngine> engine);

    /// @brief Shuts down and joins the worker before releasing the engine.
    ~InferenceService();

    InferenceService(const InferenceService&) = delete;
    auto operator=(const InferenceService&) -> InferenceService& = delete;
    InferenceService(InferenceService&&) = delete;
    auto operator=(InferenceService&&) -> InferenceService& = delete;

    /// @brief Owns the request data and queues up to 16 waiting requests in addition to the active request.
    /// Rejected requests receive no events. Accepted requests receive the engine's events in order, or a single
    /// Cancelled if skipped during shutdown. A backend exception before a terminal event yields a generic Failed.
    /// Callbacks run synchronously on the worker without the service mutex.
    /// They may call submit() and cancel_current(), must not throw or block indefinitely, and must not call engine
    /// methods, call shutdown(), or destroy the service. submit() may be called concurrently with other submissions,
    /// cancellation, and shutdown.
    /// `stop_source` lets the caller cancel this request alone: stopping it before the request runs yields a single
    /// Cancelled without calling the engine; stopping it while the request runs reaches the engine's stop token.
    auto submit(std::string prompt, ai::SamplingParams params, ai::CallbackFunction callback,
                std::stop_source stop_source = std::stop_source{}) -> SubmitStatus;

    /// @brief Requests cooperative cancellation of the request active at the time of observation.
    /// Returns true if an active request was observed, even if it completes normally. Safe to call concurrently.
    auto cancel_current() noexcept -> bool;

    /// @brief Closes admission, requests active cancellation, and joins after the worker cancels pending requests.
    /// Sequential calls are safe. A backend that does not stop or a blocked callback can delay shutdown indefinitely.
    void shutdown();

  private:
    struct Request
    {
        std::string prompt;
        ai::SamplingParams params;
        ai::CallbackFunction callback;
        std::stop_source stop_source{std::nostopstate};
    };

    static constexpr std::size_t max_pending_requests = 16;

    void run();

    std::unique_ptr<ai::IAIEngine> m_engine;
    std::mutex m_mutex;
    std::condition_variable m_ready;
    std::deque<std::unique_ptr<Request>> m_queue;
    std::optional<std::stop_source> m_active_stop_source;
    std::optional<ai::GenerationEvent> m_generic_failure;
    bool m_closing;
    std::thread m_worker;
};
} // namespace f1_pulse::services
