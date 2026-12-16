#define DOCTEST_CONFIG_IMPLEMENT_WITH_MAIN
#include "doctest.h"

#include "services/InferenceService.hpp"

#include <algorithm>
#include <condition_variable>
#include <cstddef>
#include <expected>
#include <functional>
#include <latch>
#include <memory>
#include <mutex>
#include <new>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <variant>
#include <vector>

namespace
{
namespace ai = f1_pulse::ai;
using f1_pulse::services::InferenceService;
using f1_pulse::services::SubmitStatus;

class Gate
{
  public:
    void block(std::stop_token stop)
    {
        std::unique_lock lock(m_mutex);
        m_entered.count_down();
        m_changed.wait(lock, stop, [this] { return m_open; });
    }

    void wait_until_entered()
    {
        m_entered.wait();
    }

    void open()
    {
        {
            const std::lock_guard lock(m_mutex);
            m_open = true;
        }
        m_changed.notify_one();
    }

  private:
    std::latch m_entered{1};
    std::mutex m_mutex;
    std::condition_variable_any m_changed;
    bool m_open{false};
};

struct Call
{
    std::string prompt;
    ai::SamplingParams params;
    std::thread::id thread;
    bool initially_stopped;
};

void complete(const ai::CallbackFunction& callback, std::stop_token stop)
{
    if (stop.stop_requested())
    {
        callback(ai::Cancelled{});
        return;
    }
    callback(ai::Done{});
}

class FakeEngine final : public ai::IAIEngine
{
  public:
    using Script = std::function<void(std::string_view, const ai::CallbackFunction&, std::stop_token)>;

    explicit FakeEngine(std::vector<Call>& calls, Script script = {}, std::function<void()> on_destroy = {})
        : m_calls(calls), m_script(std::move(script)), m_on_destroy(std::move(on_destroy))
    {
    }

    ~FakeEngine() override
    {
        if (m_on_destroy)
        {
            m_on_destroy();
        }
    }

    auto init(const ai::EngineConfig&) -> std::expected<void, ai::EngineError> override
    {
        return std::unexpected(ai::EngineError{ai::EngineErrorCode::AlreadyInitialized, "Already initialized"});
    }

    auto embed(std::string_view) -> std::expected<std::vector<float>, ai::EngineError> override
    {
        return std::unexpected(ai::EngineError{ai::EngineErrorCode::EmbeddingsDisabled, "Embeddings disabled"});
    }

    auto infer(std::string_view prompt, const ai::CallbackFunction& callback, std::stop_token stop,
               const ai::SamplingParams& params) -> void override
    {
        m_calls.push_back({std::string{prompt}, params, std::this_thread::get_id(), stop.stop_requested()});
        if (m_script)
        {
            m_script(prompt, callback, stop);
            return;
        }
        complete(callback, stop);
    }

    auto is_ready() const noexcept -> bool override
    {
        return true;
    }

  private:
    std::vector<Call>& m_calls;
    Script m_script;
    std::function<void()> m_on_destroy;
};

struct ObservedEvent
{
    std::string request;
    ai::GenerationEvent event;
    std::thread::id thread;
};

class EventLog
{
  public:
    auto callback(std::string request) -> ai::CallbackFunction
    {
        return [this, request = std::move(request)](const ai::GenerationEvent& event) { record(request, event); };
    }

    void record(std::string_view request, const ai::GenerationEvent& event)
    {
        {
            const std::lock_guard lock(m_mutex);
            m_events.push_back({std::string{request}, event, std::this_thread::get_id()});
        }
        m_changed.notify_one();
    }

    void wait_for_terminal(std::string_view request)
    {
        std::unique_lock lock(m_mutex);
        m_changed.wait(
            lock,
            [&]
            {
                return std::ranges::any_of(
                    m_events, [&](const ObservedEvent& entry)
                    { return entry.request == request && !std::holds_alternative<ai::TextChunk>(entry.event); });
            });
    }

    // Read the complete log after the service has joined its worker.
    auto events() const -> const std::vector<ObservedEvent>&
    {
        return m_events;
    }

  private:
    std::mutex m_mutex;
    std::condition_variable m_changed;
    std::vector<ObservedEvent> m_events;
};

TEST_CASE("T01 FIFO streaming on a single worker")
{
    Gate first;
    std::vector<Call> calls;
    EventLog log;
    InferenceService service(std::make_unique<FakeEngine>(
        calls,
        [&](std::string_view prompt, const ai::CallbackFunction& callback, std::stop_token stop)
        {
            if (prompt == "A")
            {
                first.block(stop);
            }
            if (!stop.stop_requested())
            {
                callback(ai::TextChunk{std::string{prompt} + "1"});
                callback(ai::TextChunk{std::string{prompt} + "2"});
            }
            complete(callback, stop);
        }));

    REQUIRE(service.submit("A", {}, log.callback("A")) == SubmitStatus::Accepted);
    first.wait_until_entered();
    REQUIRE(service.submit("B", {}, log.callback("B")) == SubmitStatus::Accepted);
    REQUIRE(service.submit("C", {}, log.callback("C")) == SubmitStatus::Accepted);
    first.open();
    log.wait_for_terminal("C");
    service.shutdown();

    const auto& events = log.events();
    REQUIRE(calls.size() == 3);
    REQUIRE(events.size() == 9);
    const auto worker = calls.front().thread;
    CHECK(worker != std::this_thread::get_id());
    const std::vector<std::string> expected{"A", "B", "C"};
    for (std::size_t i = 0; i < expected.size(); ++i)
    {
        CHECK(calls[i].prompt == expected[i]);
        CHECK(calls[i].thread == worker);
        const auto& first_chunk = events[3 * i];
        const auto& second_chunk = events[3 * i + 1];
        const auto& terminal = events[3 * i + 2];
        CHECK(first_chunk.request == expected[i]);
        CHECK(second_chunk.request == expected[i]);
        CHECK(terminal.request == expected[i]);
        CHECK(first_chunk.thread == worker);
        CHECK(second_chunk.thread == worker);
        CHECK(terminal.thread == worker);
        REQUIRE(std::holds_alternative<ai::TextChunk>(first_chunk.event));
        REQUIRE(std::holds_alternative<ai::TextChunk>(second_chunk.event));
        CHECK(std::get<ai::TextChunk>(first_chunk.event).text == expected[i] + "1");
        CHECK(std::get<ai::TextChunk>(second_chunk.event).text == expected[i] + "2");
        CHECK(std::holds_alternative<ai::Done>(terminal.event));
    }
}

TEST_CASE("T02 queued prompt, sampling parameters, and callback are owned")
{
    Gate first;
    std::vector<Call> calls;
    EventLog log;
    InferenceService service(std::make_unique<FakeEngine>(
        calls,
        [&](std::string_view prompt, const ai::CallbackFunction& callback, std::stop_token stop)
        {
            if (prompt == "gate")
            {
                first.block(stop);
            }
            complete(callback, stop);
        }));

    REQUIRE(service.submit("gate", {}, log.callback("gate")) == SubmitStatus::Accepted);
    first.wait_until_entered();
    {
        std::string prompt = "queued prompt with caller-owned storage";
        ai::SamplingParams params{{"first stop sequence", "second stop sequence"}, 0.25f, 0.75f, 12, 64};
        auto callback = log.callback("owned");
        REQUIRE(service.submit(prompt, params, callback) == SubmitStatus::Accepted);
        std::ranges::fill(prompt, 'x');
        params.stop_sequences.front().assign("changed");
        params.stop_sequences.clear();
        params.temperature = 0.0f;
        params.top_p = 1.0f;
        params.top_k = 1;
        params.max_tokens = 1;
        callback = log.callback("replacement");
    }
    first.open();
    log.wait_for_terminal("owned");
    service.shutdown();

    REQUIRE(calls.size() == 2);
    CHECK(calls[1].prompt == "queued prompt with caller-owned storage");
    const auto& seen = calls[1].params;
    const std::vector<std::string> stop_sequences{"first stop sequence", "second stop sequence"};
    CHECK(seen.stop_sequences == stop_sequences);
    CHECK(seen.temperature == 0.25f);
    CHECK(seen.top_p == 0.75f);
    CHECK(seen.top_k == 12);
    CHECK(seen.max_tokens == 64);
}

TEST_CASE("T03 capacity counts waiting requests and rejected requests receive no events")
{
    Gate active;
    std::vector<Call> calls;
    EventLog log;
    InferenceService service(std::make_unique<FakeEngine>(
        calls,
        [&](std::string_view prompt, const ai::CallbackFunction& callback, std::stop_token stop)
        {
            if (prompt == "active")
            {
                active.block(stop);
            }
            complete(callback, stop);
        }));

    CHECK(service.submit("invalid", {}, {}) == SubmitStatus::InvalidCallback);
    REQUIRE(service.submit("active", {}, log.callback("active")) == SubmitStatus::Accepted);
    active.wait_until_entered();
    for (int i = 0; i < 16; ++i)
    {
        const auto request = std::to_string(i);
        REQUIRE(service.submit(request, {}, log.callback(request)) == SubmitStatus::Accepted);
    }
    CHECK(service.submit("overflow", {}, log.callback("overflow")) == SubmitStatus::QueueFull);
    CHECK(service.submit("invalid", {}, {}) == SubmitStatus::InvalidCallback);
    service.shutdown();
    CHECK(service.submit("closed", {}, log.callback("closed")) == SubmitStatus::Closed);
    CHECK(service.submit("closed", {}, {}) == SubmitStatus::Closed);

    const auto& events = log.events();
    REQUIRE(events.size() == 17);
    CHECK(events.front().request == "active");
    CHECK(std::holds_alternative<ai::Cancelled>(events.front().event));
    for (std::size_t i = 1; i < events.size(); ++i)
    {
        CHECK(events[i].request == std::to_string(i - 1));
        CHECK(std::holds_alternative<ai::Cancelled>(events[i].event));
    }
    REQUIRE(calls.size() == 1);
    CHECK(calls.front().prompt == "active");
}

TEST_CASE("T04 cancellation isolates active requests even after a terminal event")
{
    Gate before_terminal;
    Gate after_terminal;
    std::latch last_request_released{1};
    std::vector<Call> calls;
    EventLog log;
    InferenceService service(std::make_unique<FakeEngine>(
        calls,
        [&](std::string_view prompt, const ai::CallbackFunction& callback, std::stop_token stop)
        {
            if (prompt == "A")
            {
                before_terminal.block(stop);
            }
            complete(callback, stop);
            if (prompt == "C")
            {
                after_terminal.block(stop);
            }
        }));

    CHECK_FALSE(service.cancel_current());
    REQUIRE(service.submit("A", {}, log.callback("A")) == SubmitStatus::Accepted);
    before_terminal.wait_until_entered();
    REQUIRE(service.submit("B", {}, log.callback("B")) == SubmitStatus::Accepted);
    CHECK(service.cancel_current());
    log.wait_for_terminal("B");

    REQUIRE(service.submit("C", {}, log.callback("C")) == SubmitStatus::Accepted);
    after_terminal.wait_until_entered();
    // The last callback's release signals that infer() returned and the request was discarded.
    auto last_log = std::shared_ptr<EventLog>(&log, [&](EventLog*) { last_request_released.count_down(); });
    REQUIRE(service.submit("D", {}, [log_owner = std::move(last_log)](const ai::GenerationEvent& event)
                           { log_owner->record("D", event); }) == SubmitStatus::Accepted);
    CHECK(service.cancel_current());
    last_request_released.wait();
    CHECK_FALSE(service.cancel_current());
    service.shutdown();

    REQUIRE(calls.size() == 4);
    CHECK(calls[1].prompt == "B");
    CHECK_FALSE(calls[1].initially_stopped);
    CHECK(calls[3].prompt == "D");
    CHECK_FALSE(calls[3].initially_stopped);
    const auto& events = log.events();
    REQUIRE(events.size() == 4);
    CHECK(events[0].request == "A");
    CHECK(std::holds_alternative<ai::Cancelled>(events[0].event));
    CHECK(events[1].request == "B");
    CHECK(std::holds_alternative<ai::Done>(events[1].event));
    CHECK(events[2].request == "C");
    CHECK(std::holds_alternative<ai::Done>(events[2].event));
    CHECK(events[3].request == "D");
    CHECK(std::holds_alternative<ai::Done>(events[3].event));
}

TEST_CASE("T05 callback can submit and cancel on the same service")
{
    std::vector<Call> calls;
    EventLog log;
    auto nested_submit = SubmitStatus::Closed;
    bool nested_cancel = false;
    InferenceService service(std::make_unique<FakeEngine>(
        calls,
        [](std::string_view prompt, const ai::CallbackFunction& callback, std::stop_token stop)
        {
            if (prompt == "A")
            {
                callback(ai::TextChunk{"first"});
            }
            complete(callback, stop);
        }));

    REQUIRE(service.submit("A", {},
                           [&](const ai::GenerationEvent& event)
                           {
                               if (std::holds_alternative<ai::TextChunk>(event))
                               {
                                   nested_submit = service.submit("B", {}, log.callback("B"));
                                   nested_cancel = service.cancel_current();
                               }
                               log.record("A", event);
                           }) == SubmitStatus::Accepted);
    log.wait_for_terminal("A");
    REQUIRE(nested_submit == SubmitStatus::Accepted);
    log.wait_for_terminal("B");
    service.shutdown();

    CHECK(nested_cancel);
    REQUIRE(calls.size() == 2);
    CHECK(calls[1].prompt == "B");
    const auto& events = log.events();
    REQUIRE(events.size() == 3);
    CHECK(events[0].request == "A");
    CHECK(std::holds_alternative<ai::TextChunk>(events[0].event));
    CHECK(events[1].request == "A");
    CHECK(std::holds_alternative<ai::Cancelled>(events[1].event));
    CHECK(events[2].request == "B");
    CHECK(std::holds_alternative<ai::Done>(events[2].event));
}

TEST_CASE("T06 shutdown cancels active work and drains pending requests on the worker")
{
    Gate active;
    std::vector<Call> calls;
    EventLog log;
    InferenceService service(std::make_unique<FakeEngine>(
        calls,
        [&](std::string_view prompt, const ai::CallbackFunction& callback, std::stop_token stop)
        {
            if (prompt == "A")
            {
                active.block(stop);
            }
            complete(callback, stop);
        }));

    REQUIRE(service.submit("A", {}, log.callback("A")) == SubmitStatus::Accepted);
    active.wait_until_entered();
    REQUIRE(service.submit("B", {}, log.callback("B")) == SubmitStatus::Accepted);
    REQUIRE(service.submit("C", {}, log.callback("C")) == SubmitStatus::Accepted);
    service.shutdown();
    service.shutdown();

    REQUIRE(calls.size() == 1);
    CHECK(calls.front().prompt == "A");
    CHECK(calls.front().thread != std::this_thread::get_id());
    const auto& events = log.events();
    REQUIRE(events.size() == 3);
    CHECK(events[0].request == "A");
    CHECK(events[1].request == "B");
    CHECK(events[2].request == "C");
    for (const auto& event : events)
    {
        CHECK(std::holds_alternative<ai::Cancelled>(event.event));
        CHECK(event.thread == calls.front().thread);
    }
}

TEST_CASE("T07 destructor stops and joins inference before destroying the engine")
{
    enum class Stage
    {
        StopObserved,
        CancelledDelivered,
        InferenceLeaving,
        EngineDestroyed,
    };
    Gate active;
    std::vector<Call> calls;
    std::mutex stages_mutex;
    std::vector<Stage> stages;
    const auto record = [&](Stage stage)
    {
        const std::lock_guard lock(stages_mutex);
        stages.push_back(stage);
    };
    {
        InferenceService service(std::make_unique<FakeEngine>(
            calls,
            [&](std::string_view, const ai::CallbackFunction& callback, std::stop_token stop)
            {
                active.block(stop);
                if (stop.stop_requested())
                {
                    record(Stage::StopObserved);
                }
                complete(callback, stop);
                record(Stage::InferenceLeaving);
            },
            [&] { record(Stage::EngineDestroyed); }));
        REQUIRE(service.submit("active", {},
                               [&](const ai::GenerationEvent& event)
                               {
                                   if (std::holds_alternative<ai::Cancelled>(event))
                                   {
                                       record(Stage::CancelledDelivered);
                                   }
                               }) == SubmitStatus::Accepted);
        active.wait_until_entered();
    }

    REQUIRE(calls.size() == 1);
    const std::vector<Stage> expected{Stage::StopObserved, Stage::CancelledDelivered, Stage::InferenceLeaving,
                                      Stage::EngineDestroyed};
    CHECK(stages == expected);
}

TEST_CASE("T08 null engine is closed and an engine error leaves later work runnable")
{
    EventLog log;
    {
        InferenceService closed(nullptr);
        CHECK(closed.submit("closed", {}, log.callback("closed")) == SubmitStatus::Closed);
        CHECK_FALSE(closed.cancel_current());
        closed.shutdown();
    }

    std::vector<Call> calls;
    InferenceService service(std::make_unique<FakeEngine>(
        calls,
        [](std::string_view prompt, const ai::CallbackFunction& callback, std::stop_token stop)
        {
            if (prompt.empty())
            {
                callback(ai::Failed{{ai::EngineErrorCode::EmptyInput, "Empty prompt"}});
                return;
            }
            complete(callback, stop);
        }));
    REQUIRE(service.submit("", {}, log.callback("empty")) == SubmitStatus::Accepted);
    REQUIRE(service.submit("valid", {}, log.callback("valid")) == SubmitStatus::Accepted);
    log.wait_for_terminal("valid");
    service.shutdown();

    REQUIRE(calls.size() == 2);
    CHECK(calls[0].prompt.empty());
    CHECK(calls[1].prompt == "valid");
    const auto& events = log.events();
    REQUIRE(events.size() == 2);
    CHECK(events[0].request == "empty");
    REQUIRE(std::holds_alternative<ai::Failed>(events[0].event));
    const auto& error = std::get<ai::Failed>(events[0].event).error;
    CHECK(error.code == ai::EngineErrorCode::EmptyInput);
    CHECK(error.message == "Empty prompt");
    CHECK(events[1].request == "valid");
    CHECK(std::holds_alternative<ai::Done>(events[1].event));
}

TEST_CASE("F01 callback target moves and destruction can reenter submission")
{
    struct ReentrantCallback
    {
        InferenceService& service;
        EventLog& log;

        ReentrantCallback(InferenceService& owner, EventLog& events) : service(owner), log(events)
        {
        }

        ReentrantCallback(const ReentrantCallback&) = default;

        ReentrantCallback(ReentrantCallback&& other) noexcept : service(other.service), log(other.log)
        {
            service.submit("invalid", {}, {});
        }

        ~ReentrantCallback()
        {
            service.submit("invalid", {}, {});
        }

        void operator()(const ai::GenerationEvent& event) const
        {
            log.record("probe", event);
        }
    };

    Gate active;
    std::vector<Call> calls;
    EventLog log;
    InferenceService service(std::make_unique<FakeEngine>(
        calls,
        [&](std::string_view prompt, const ai::CallbackFunction& callback, std::stop_token stop)
        {
            if (prompt == "active")
            {
                active.block(stop);
            }
            complete(callback, stop);
        }));

    REQUIRE(service.submit("run", {}, ReentrantCallback(service, log)) == SubmitStatus::Accepted);
    log.wait_for_terminal("probe");
    REQUIRE(service.submit("active", {}, log.callback("active")) == SubmitStatus::Accepted);
    active.wait_until_entered();
    REQUIRE(service.submit("drain", {}, ReentrantCallback(service, log)) == SubmitStatus::Accepted);
    for (int i = 1; i < 16; ++i)
    {
        REQUIRE(service.submit("queued", {}, log.callback("queued")) == SubmitStatus::Accepted);
    }
    CHECK(service.submit("overflow", {}, ReentrantCallback(service, log)) == SubmitStatus::QueueFull);
    CHECK(service.submit("invalid", {}, {}) == SubmitStatus::InvalidCallback);
    service.shutdown();
    CHECK(service.submit("closed", {}, ReentrantCallback(service, log)) == SubmitStatus::Closed);
    CHECK(service.submit("closed", {}, {}) == SubmitStatus::Closed);

    REQUIRE(calls.size() == 2);
    CHECK(calls[0].prompt == "run");
    CHECK(calls[1].prompt == "active");
    const auto& events = log.events();
    REQUIRE(events.size() == 18);
    CHECK(events[0].request == "probe");
    CHECK(std::holds_alternative<ai::Done>(events[0].event));
    CHECK(events[1].request == "active");
    CHECK(events[2].request == "probe");
    CHECK(std::holds_alternative<ai::Cancelled>(events[2].event));
}

TEST_CASE("F02 backend exceptions preserve terminal events and leave later work runnable")
{
    bool emit_chunk = false;
    bool emit_done = false;
    bool throw_nonstandard = false;
    bool throw_bad_alloc = false;
    SUBCASE("throw before emitting any event")
    {
    }
    SUBCASE("throw after streaming a chunk")
    {
        emit_chunk = true;
    }
    SUBCASE("throw after emitting Done")
    {
        emit_done = true;
    }
    SUBCASE("throw a non-standard exception")
    {
        throw_nonstandard = true;
    }
    SUBCASE("throw std::bad_alloc")
    {
        throw_bad_alloc = true;
    }

    Gate failing;
    std::vector<Call> calls;
    EventLog log;
    bool active_during_failure = false;
    bool active_on_release = true;
    InferenceService service(std::make_unique<FakeEngine>(
        calls,
        [&](std::string_view prompt, const ai::CallbackFunction& callback, std::stop_token stop)
        {
            if (prompt == "next")
            {
                complete(callback, stop);
                return;
            }
            failing.block(stop);
            if (emit_chunk)
            {
                callback(ai::TextChunk{"partial"});
            }
            if (emit_done)
            {
                callback(ai::Done{});
            }
            if (throw_nonstandard)
            {
                throw 42;
            }
            if (throw_bad_alloc)
            {
                throw std::bad_alloc{};
            }
            throw std::runtime_error("private backend detail");
        }));
    // The last callback owner is released after the failed request and before the next becomes active.
    auto failing_log =
        std::shared_ptr<EventLog>(&log, [&](EventLog*) { active_on_release = service.cancel_current(); });
    REQUIRE(service.submit("throws", {},
                           [&, failing_log = std::move(failing_log)](const ai::GenerationEvent& event)
                           {
                               if (std::holds_alternative<ai::Failed>(event))
                               {
                                   active_during_failure = service.cancel_current();
                               }
                               failing_log->record("throws", event);
                           }) == SubmitStatus::Accepted);
    failing.wait_until_entered();
    REQUIRE(service.submit("next", {}, log.callback("next")) == SubmitStatus::Accepted);
    failing.open();
    log.wait_for_terminal("next");
    service.shutdown();

    CHECK_FALSE(active_during_failure);
    CHECK_FALSE(active_on_release);
    REQUIRE(calls.size() == 2);
    CHECK(calls[0].prompt == "throws");
    CHECK(calls[1].prompt == "next");
    CHECK_FALSE(calls[1].initially_stopped);
    const auto worker = calls.front().thread;
    CHECK(worker != std::this_thread::get_id());
    CHECK(calls[1].thread == worker);

    const auto& events = log.events();
    REQUIRE(events.size() == (emit_chunk ? 3U : 2U));
    for (const auto& event : events)
    {
        CHECK(event.thread == worker);
    }
    if (emit_chunk)
    {
        CHECK(events.front().request == "throws");
        REQUIRE(std::holds_alternative<ai::TextChunk>(events.front().event));
        CHECK(std::get<ai::TextChunk>(events.front().event).text == "partial");
    }
    const auto& terminal = events[events.size() - 2];
    CHECK(terminal.request == "throws");
    if (emit_done)
    {
        CHECK(std::holds_alternative<ai::Done>(terminal.event));
    }
    else
    {
        REQUIRE(std::holds_alternative<ai::Failed>(terminal.event));
        const auto& error = std::get<ai::Failed>(terminal.event).error;
        CHECK(error.code == ai::EngineErrorCode::DecodeFailed);
        CHECK(error.message.find("private backend detail") == std::string::npos);
    }
    CHECK(events.back().request == "next");
    CHECK(std::holds_alternative<ai::Done>(events.back().event));
}

TEST_CASE("T09 a caller's stop source cancels exactly its own request, queued or active")
{
    Gate hold_a;
    Gate hold_c;
    std::vector<Call> calls;
    EventLog log;
    InferenceService service(std::make_unique<FakeEngine>(
        calls,
        [&](std::string_view prompt, const ai::CallbackFunction& callback, std::stop_token stop)
        {
            if (prompt == "A")
            {
                hold_a.block(stop);
            }
            if (prompt == "C")
            {
                hold_c.block(stop);
            }
            complete(callback, stop);
        }));

    // B is stopped while still queued behind A: it is cancelled without reaching the engine, and A is untouched.
    std::stop_source stop_a;
    std::stop_source stop_b;
    REQUIRE(service.submit("A", {}, log.callback("A"), stop_a) == SubmitStatus::Accepted);
    hold_a.wait_until_entered();
    REQUIRE(service.submit("B", {}, log.callback("B"), stop_b) == SubmitStatus::Accepted);
    stop_b.request_stop();
    hold_a.open();
    log.wait_for_terminal("B");

    // C is stopped while active: the engine sees its token. D, queued behind it with its own source, still runs.
    std::stop_source stop_c;
    REQUIRE(service.submit("C", {}, log.callback("C"), stop_c) == SubmitStatus::Accepted);
    hold_c.wait_until_entered();
    REQUIRE(service.submit("D", {}, log.callback("D"), std::stop_source{}) == SubmitStatus::Accepted);
    stop_c.request_stop();
    log.wait_for_terminal("D");
    service.shutdown();

    REQUIRE(calls.size() == 3); // A, C and D; B never reached the engine
    CHECK(calls[0].prompt == "A");
    CHECK(calls[1].prompt == "C");
    CHECK(calls[2].prompt == "D");
    CHECK_FALSE(calls[2].initially_stopped);
    const auto& events = log.events();
    REQUIRE(events.size() == 4);
    CHECK(events[0].request == "A");
    CHECK(std::holds_alternative<ai::Done>(events[0].event));
    CHECK(events[1].request == "B");
    CHECK(std::holds_alternative<ai::Cancelled>(events[1].event));
    CHECK(events[2].request == "C");
    CHECK(std::holds_alternative<ai::Cancelled>(events[2].event));
    CHECK(events[3].request == "D");
    CHECK(std::holds_alternative<ai::Done>(events[3].event));
}

TEST_CASE("T10 a stop source without stop state is replaced, so the request can still be cancelled")
{
    std::vector<Call> calls;
    EventLog log;
    bool stoppable = false;
    InferenceService service(
        std::make_unique<FakeEngine>(calls,
                                     [&](std::string_view, const ai::CallbackFunction& callback, std::stop_token stop)
                                     {
                                         stoppable = stop.stop_possible();
                                         complete(callback, stop);
                                     }));

    REQUIRE(service.submit("A", {}, log.callback("A"), std::stop_source{std::nostopstate}) == SubmitStatus::Accepted);
    log.wait_for_terminal("A");
    service.shutdown();

    REQUIRE(calls.size() == 1);
    CHECK(stoppable); // the engine got a token that a stop request can reach
    REQUIRE(log.events().size() == 1);
    CHECK(std::holds_alternative<ai::Done>(log.events()[0].event));
}
} // namespace
