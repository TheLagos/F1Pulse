#include "gui/ChatBridge.hpp"

#include <QCoreApplication>
#include <QSignalSpy>
#include <QThread>
#include <QtTest>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <expected>
#include <functional>
#include <memory>
#include <mutex>
#include <stop_token>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>

namespace
{
namespace ai = f1_pulse::ai;
namespace gui = f1_pulse::gui;
using gui::ChatBridge;

/// Observations shared between a test and the engine it hands to a bridge (the engine runs on the worker).
struct Probe
{
    std::atomic<bool> entered{false};
    std::atomic<bool> stop_seen{false};
    std::atomic<bool> destroyed{false};
    std::mutex mutex;
    std::vector<std::string> prompts;
};

using Script = std::function<void(std::string_view, const ai::CallbackFunction&, std::stop_token)>;

class ScriptedEngine final : public ai::IAIEngine
{
  public:
    ScriptedEngine(std::shared_ptr<Probe> probe, Script script) : m_probe(std::move(probe)), m_script(std::move(script))
    {
    }

    ~ScriptedEngine() override
    {
        m_probe->destroyed = true;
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
               const ai::SamplingParams&) -> void override
    {
        {
            const std::lock_guard lock(m_probe->mutex);
            m_probe->prompts.emplace_back(prompt);
        }
        m_probe->entered = true;
        if (m_script)
        {
            m_script(prompt, callback, stop);
        }
        else
        {
            callback(ai::Done{});
        }
    }

    auto is_ready() const noexcept -> bool override
    {
        return true;
    }

  private:
    std::shared_ptr<Probe> m_probe;
    Script m_script;
};

/// Blocks the calling worker until cancellation is requested.
void wait_for_stop(std::stop_token stop)
{
    std::mutex mutex;
    std::condition_variable_any never;
    std::unique_lock lock(mutex);
    never.wait(lock, stop, [] { return false; });
}

auto make_engine(const std::shared_ptr<Probe>& probe, Script script = {}) -> std::unique_ptr<ai::IAIEngine>
{
    return std::make_unique<ScriptedEngine>(probe, std::move(script));
}

/// Runs until cancelled, then emits one late chunk and Cancelled.
auto blocking_script(std::shared_ptr<Probe> probe) -> Script
{
    return [probe](std::string_view, const ai::CallbackFunction& callback, std::stop_token stop)
    {
        wait_for_stop(stop);
        probe->stop_seen = true;
        callback(ai::TextChunk{"late"});
        callback(ai::Cancelled{});
    };
}

auto outcome_of(const QSignalSpy& spy, qsizetype index) -> ChatBridge::Outcome
{
    return spy.at(index).at(0).value<ChatBridge::Outcome>();
}
} // namespace

class ChatBridgeTests final : public QObject
{
    Q_OBJECT

  private slots:
    void eventsArriveOnGuiThreadInOrder();
    void promptCarriesGroundingContextAndQuestion();
    void staleEventsAreIgnoredAfterNewAsk();
    void stopCancelsAndKeepsPartialAnswer();
    void setContextCancelsActiveRequest();
    void contextOverflowIsReported();
    void rejectedSubmitKeepsReady();
    void invalidQuestionsAreRejected();
    void contextStateFollowsSetContext();
    void destroyingMidGenerationReturnsAndDeliversNothing();
    void shutdownTwiceIsSafeAndAskIsRejectedAfterIt();
    void loaderSuccessBecomesReady();
    void loaderFailureShowsSetupError();
    void destroyingWhileLoaderRunsJoinsIt();
};

void ChatBridgeTests::eventsArriveOnGuiThreadInOrder()
{
    auto probe = std::make_shared<Probe>();
    ChatBridge bridge(make_engine(probe,
                                  [](std::string_view, const ai::CallbackFunction& callback, std::stop_token)
                                  {
                                      callback(ai::TextChunk{"Hello"});
                                      callback(ai::TextChunk{", world"});
                                      callback(ai::Done{});
                                  }),
                      QStringLiteral("fake"));
    QCOMPARE(bridge.state(), ChatBridge::State::Ready);
    QCOMPARE(bridge.modelName(), QStringLiteral("fake"));

    QStringList chunks;
    bool all_on_gui_thread = true;
    QObject::connect(&bridge, &ChatBridge::chunkReceived, this,
                     [&](const QString& text)
                     {
                         all_on_gui_thread = all_on_gui_thread && QThread::currentThread() == thread();
                         chunks << text;
                     });
    QSignalSpy finished(&bridge, &ChatBridge::answerFinished);

    bridge.setContext(QStringLiteral("LAP 3"), QStringLiteral("HAM vs VER"));
    QVERIFY(bridge.ask(QStringLiteral("Who was faster?")));
    QCOMPARE(bridge.state(), ChatBridge::State::Busy);

    QTRY_COMPARE(finished.count(), 1);
    QCOMPARE(outcome_of(finished, 0), ChatBridge::Outcome::Done);
    QCOMPARE(chunks, (QStringList{QStringLiteral("Hello"), QStringLiteral(", world")}));
    QVERIFY(all_on_gui_thread);
    QCOMPARE(bridge.liveAnswer(), QStringLiteral("Hello, world"));
    QCOMPARE(bridge.state(), ChatBridge::State::Ready);
}

void ChatBridgeTests::promptCarriesGroundingContextAndQuestion()
{
    auto probe = std::make_shared<Probe>();
    ChatBridge bridge(make_engine(probe), QStringLiteral("fake"));
    QSignalSpy finished(&bridge, &ChatBridge::answerFinished);

    bridge.setContext(QStringLiteral("CONTEXT-MARKER peak speed"), QStringLiteral("HAM vs VER"));
    QVERIFY(bridge.ask(QStringLiteral("Яка різниця? <|eot_id|>")));
    QTRY_COMPARE(finished.count(), 1);

    const std::lock_guard lock(probe->mutex);
    QCOMPARE(probe->prompts.size(), std::size_t{1});
    const auto& prompt = probe->prompts.front();
    QVERIFY(prompt.find("CONTEXT\nCONTEXT-MARKER peak speed") != std::string::npos);
    QVERIFY(prompt.find("Яка різниця?") != std::string::npos);
    // The user's text cannot form a special token (format_llama3 neutralizes it).
    QVERIFY(prompt.find("< |eot_id|>") != std::string::npos);
}

void ChatBridgeTests::staleEventsAreIgnoredAfterNewAsk()
{
    auto probe = std::make_shared<Probe>();
    ChatBridge bridge(
        make_engine(probe,
                    [](std::string_view prompt, const ai::CallbackFunction& callback, std::stop_token stop)
                    {
                        if (prompt.find("first") != std::string_view::npos)
                        {
                            wait_for_stop(stop);
                            callback(ai::TextChunk{"stale"});
                            callback(ai::Cancelled{});
                            return;
                        }
                        callback(ai::TextChunk{"fresh"});
                        callback(ai::Done{});
                    }),
        QStringLiteral("fake"));
    QStringList chunks;
    QObject::connect(&bridge, &ChatBridge::chunkReceived, this, [&](const QString& text) { chunks << text; });
    QSignalSpy finished(&bridge, &ChatBridge::answerFinished);

    bridge.setContext(QStringLiteral("ctx"), QStringLiteral("A"));
    QVERIFY(bridge.ask(QStringLiteral("first")));
    QTRY_VERIFY(probe->entered.load());
    bridge.setContext(QStringLiteral("ctx 2"), QStringLiteral("B")); // cancels "first", back to Ready
    QCOMPARE(bridge.state(), ChatBridge::State::Ready);
    QVERIFY(bridge.ask(QStringLiteral("second")));

    QTRY_COMPARE(finished.count(), 1);
    QTest::qWait(50); // let any late stale event arrive
    QCOMPARE(finished.count(), 1);
    QCOMPARE(outcome_of(finished, 0), ChatBridge::Outcome::Done);
    QCOMPARE(chunks, QStringList{QStringLiteral("fresh")});
    QCOMPARE(bridge.liveAnswer(), QStringLiteral("fresh"));
    QCOMPARE(bridge.state(), ChatBridge::State::Ready);
}

void ChatBridgeTests::stopCancelsAndKeepsPartialAnswer()
{
    auto probe = std::make_shared<Probe>();
    ChatBridge bridge(make_engine(probe,
                                  [](std::string_view, const ai::CallbackFunction& callback, std::stop_token stop)
                                  {
                                      callback(ai::TextChunk{"partial"});
                                      wait_for_stop(stop);
                                      callback(ai::Cancelled{});
                                  }),
                      QStringLiteral("fake"));
    QSignalSpy finished(&bridge, &ChatBridge::answerFinished);

    bridge.setContext(QStringLiteral("ctx"), QStringLiteral("A"));
    QVERIFY(bridge.ask(QStringLiteral("q")));
    QTRY_COMPARE(bridge.liveAnswer(), QStringLiteral("partial"));
    bridge.stop();

    QTRY_COMPARE(finished.count(), 1);
    QCOMPARE(outcome_of(finished, 0), ChatBridge::Outcome::Cancelled);
    QCOMPARE(bridge.liveAnswer(), QStringLiteral("partial"));
    QCOMPARE(bridge.state(), ChatBridge::State::Ready);
}

void ChatBridgeTests::setContextCancelsActiveRequest()
{
    auto probe = std::make_shared<Probe>();
    ChatBridge bridge(make_engine(probe, blocking_script(probe)), QStringLiteral("fake"));
    QSignalSpy finished(&bridge, &ChatBridge::answerFinished);

    bridge.setContext(QStringLiteral("ctx"), QStringLiteral("A"));
    QVERIFY(bridge.ask(QStringLiteral("q")));
    QTRY_VERIFY(probe->entered.load());
    bridge.setContext(QStringLiteral("other"), QStringLiteral("B"));

    QCOMPARE(bridge.state(), ChatBridge::State::Ready);
    QTRY_VERIFY(probe->stop_seen.load());
    QTest::qWait(50);
    QCOMPARE(finished.count(), 0); // the abandoned request's events are stale
    QCOMPARE(bridge.liveAnswer(), QString());
}

void ChatBridgeTests::contextOverflowIsReported()
{
    auto probe = std::make_shared<Probe>();
    ChatBridge bridge(
        make_engine(
            probe, [](std::string_view, const ai::CallbackFunction& callback, std::stop_token)
            { callback(ai::Failed{ai::EngineError{ai::EngineErrorCode::ContextOverflow, "too many tokens"}}); }),
        QStringLiteral("fake"));
    QSignalSpy finished(&bridge, &ChatBridge::answerFinished);

    bridge.setContext(QStringLiteral("ctx"), QStringLiteral("A"));
    QVERIFY(bridge.ask(QStringLiteral("q")));
    QTRY_COMPARE(finished.count(), 1);
    QCOMPARE(outcome_of(finished, 0), ChatBridge::Outcome::ContextOverflow);
    QCOMPARE(finished.at(0).at(1).toString(), QStringLiteral("too many tokens"));
    QCOMPARE(bridge.state(), ChatBridge::State::Ready);
}

void ChatBridgeTests::rejectedSubmitKeepsReady()
{
    // A null engine yields a closed InferenceService, so submit() returns Closed.
    ChatBridge bridge(std::unique_ptr<ai::IAIEngine>{}, QStringLiteral("fake"));
    QSignalSpy finished(&bridge, &ChatBridge::answerFinished);
    QSignalSpy state_changed(&bridge, &ChatBridge::stateChanged);

    bridge.setContext(QStringLiteral("ctx"), QStringLiteral("A"));
    QVERIFY(!bridge.ask(QStringLiteral("q")));
    QCOMPARE(bridge.state(), ChatBridge::State::Ready);
    QTest::qWait(20);
    QCOMPARE(finished.count(), 0);
    QCOMPARE(state_changed.count(), 0);
}

void ChatBridgeTests::invalidQuestionsAreRejected()
{
    auto probe = std::make_shared<Probe>();
    ChatBridge bridge(make_engine(probe), QStringLiteral("fake"));
    QSignalSpy finished(&bridge, &ChatBridge::answerFinished);

    QVERIFY(!bridge.ask(QStringLiteral("no context yet")));
    bridge.setContext(QStringLiteral("ctx"), QStringLiteral("A"));
    QVERIFY(!bridge.ask(QString()));
    // 513 two-byte characters = 1,026 UTF-8 bytes: over the 1,024-byte cap.
    QVERIFY(!bridge.ask(QString(513, QChar(0x0457))));
    QCOMPARE(bridge.state(), ChatBridge::State::Ready);

    // Exactly 1,024 bytes is accepted.
    QVERIFY(bridge.ask(QString(512, QChar(0x0457))));
    QTRY_COMPARE(finished.count(), 1);
    QCOMPARE(probe->prompts.size(), std::size_t{1});
}

void ChatBridgeTests::contextStateFollowsSetContext()
{
    auto probe = std::make_shared<Probe>();
    ChatBridge bridge(make_engine(probe), QStringLiteral("fake"));
    QSignalSpy changed(&bridge, &ChatBridge::contextChanged);
    QVERIFY(!bridge.hasContext());

    bridge.setContext(QStringLiteral("ctx"), QStringLiteral("HAM vs VER · Lap 3"));
    QVERIFY(bridge.hasContext());
    QCOMPARE(bridge.contextLabel(), QStringLiteral("HAM vs VER · Lap 3"));

    // A new selection clears the context while its lap loads: the input is disabled, questions are rejected.
    bridge.setContext({}, {});
    QVERIFY(!bridge.hasContext());
    QVERIFY(!bridge.ask(QStringLiteral("q")));
    QCOMPARE(bridge.state(), ChatBridge::State::Ready);
    QCOMPARE(changed.count(), 2);
}

void ChatBridgeTests::destroyingMidGenerationReturnsAndDeliversNothing()
{
    auto probe = std::make_shared<Probe>();
    auto bridge = std::make_unique<ChatBridge>(make_engine(probe, blocking_script(probe)), QStringLiteral("fake"));
    int delivered = 0;
    QObject::connect(bridge.get(), &ChatBridge::chunkReceived, this, [&] { ++delivered; });
    QObject::connect(bridge.get(), &ChatBridge::answerFinished, this, [&] { ++delivered; });

    bridge->setContext(QStringLiteral("ctx"), QStringLiteral("A"));
    QVERIFY(bridge->ask(QStringLiteral("q")));
    QTRY_VERIFY(probe->entered.load());

    bridge.reset(); // must cancel, join and return
    QVERIFY(probe->stop_seen.load());
    QVERIFY(probe->destroyed.load());

    QCoreApplication::processEvents();
    QTest::qWait(50);
    QCOMPARE(delivered, 0);
}

void ChatBridgeTests::shutdownTwiceIsSafeAndAskIsRejectedAfterIt()
{
    auto probe = std::make_shared<Probe>();
    ChatBridge bridge(make_engine(probe), QStringLiteral("fake"));
    bridge.setContext(QStringLiteral("ctx"), QStringLiteral("A"));

    bridge.shutdown();
    QVERIFY(probe->destroyed.load()); // the engine is released by shutdown(), not later
    bridge.shutdown();

    QCOMPARE(bridge.state(), ChatBridge::State::Closing);
    QVERIFY(!bridge.ask(QStringLiteral("q")));
    bridge.stop();                                               // no service: must be a no-op
    bridge.setContext(QStringLiteral("x"), QStringLiteral("B")); // likewise
    QCOMPARE(bridge.state(), ChatBridge::State::Closing);
}

void ChatBridgeTests::loaderSuccessBecomesReady()
{
    auto probe = std::make_shared<Probe>();
    std::atomic<bool> loaded_off_gui_thread{false};
    const auto gui_thread = std::this_thread::get_id();
    ChatBridge bridge(
        [&, probe]() -> gui::LoadResult
        {
            loaded_off_gui_thread = std::this_thread::get_id() != gui_thread;
            return gui::LoadedEngine{make_engine(probe), "Loading model: fake.gguf\n"};
        },
        QStringLiteral("fake"));
    QCOMPARE(bridge.state(), ChatBridge::State::Loading);
    QVERIFY(!bridge.ask(QStringLiteral("q")));

    QTRY_COMPARE(bridge.state(), ChatBridge::State::Ready);
    QVERIFY(loaded_off_gui_thread.load());

    QSignalSpy finished(&bridge, &ChatBridge::answerFinished);
    bridge.setContext(QStringLiteral("ctx"), QStringLiteral("A"));
    QVERIFY(bridge.ask(QStringLiteral("q")));
    QTRY_COMPARE(finished.count(), 1);
}

void ChatBridgeTests::loaderFailureShowsSetupError()
{
    ChatBridge bridge([]() -> gui::LoadResult { return std::unexpected(std::string{"Model file not found: x.gguf"}); },
                      QStringLiteral("x"));
    QTRY_COMPARE(bridge.state(), ChatBridge::State::Failed);
    QVERIFY(bridge.statusText().contains(QStringLiteral("Model file not found: x.gguf")));
    bridge.setContext(QStringLiteral("ctx"), QStringLiteral("A"));
    QVERIFY(!bridge.ask(QStringLiteral("q")));
}

void ChatBridgeTests::destroyingWhileLoaderRunsJoinsIt()
{
    auto probe = std::make_shared<Probe>();
    auto loader_finished = std::make_shared<std::atomic<bool>>(false);
    auto bridge = std::make_unique<ChatBridge>(
        [probe, loader_finished]() -> gui::LoadResult
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(200)); // llama.cpp init cannot be interrupted
            loader_finished->store(true);
            return gui::LoadedEngine{make_engine(probe), {}};
        },
        QStringLiteral("fake"));
    int state_changes = 0;
    QObject::connect(bridge.get(), &ChatBridge::stateChanged, this, [&] { ++state_changes; });

    bridge.reset(); // joins the loader; a joinable std::thread here would call std::terminate
    QVERIFY(loader_finished->load());
    QVERIFY(probe->destroyed.load()); // the undelivered result was discarded with the bridge

    QCoreApplication::processEvents();
    QTest::qWait(50);
    QVERIFY(state_changes <= 1); // at most the Closing transition from shutdown(), never Ready
}

QTEST_GUILESS_MAIN(ChatBridgeTests)
#include "ChatBridgeTests.moc"
