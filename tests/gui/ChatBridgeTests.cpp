#include "gui/AppSettings.hpp"
#include "gui/ChatBridge.hpp"

#include <QCoreApplication>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThread>
#include <QtTest>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <expected>
#include <functional>
#include <future>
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

/// Settings in a private INI file; the default model is "fake.gguf". Must outlive every bridge built from it.
struct SettingsFixture
{
    QTemporaryDir dir;
    QSettings store{dir.filePath(QStringLiteral("settings.ini")), QSettings::IniFormat};
    gui::AppSettings settings{store, {12, QStringLiteral("D:/models/fake.gguf")}};
};

/// A loader that answers each call with the next scripted result and records every request it receives.
struct ScriptedLoader
{
    std::mutex mutex;
    std::vector<gui::ModelRequest> requests;
    std::vector<std::function<gui::LoadResult()>> results;

    auto loader() -> gui::EngineLoader
    {
        return [this](const gui::ModelRequest& request) -> gui::LoadResult
        {
            std::function<gui::LoadResult()> next;
            {
                const std::lock_guard lock(mutex);
                requests.push_back(request);
                next = results.at(requests.size() - 1);
            }
            return next();
        };
    }

    auto calls() -> std::size_t
    {
        const std::lock_guard lock(mutex);
        return requests.size();
    }
};

auto load_error(gui::LoadErrorKind kind, std::string detail, std::optional<std::uint64_t> required = {},
                std::optional<std::uint64_t> available = {}) -> gui::LoadResult
{
    return std::unexpected(gui::LoadError{kind, std::move(detail), required, available});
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
    void loaderReceivesTheSettingsModelRequest();
    void unsupportedModelSetsTheErrorKind();
    void notEnoughMemoryCarriesTheByteValues();
    void reloadIsRefusedWhileLoadingOrBusy();
    void failedReloadStaysFailedAndAllowsRetry();
    void reloadReleasesTheOldEngineBeforeLoading();
    void loadResultAfterShutdownIsDropped();
    void requestCloseWhileLoadingWaitsForTheLoad();
    void requestCloseWhenReadyClosesAtOnce();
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
    SettingsFixture fixture;
    ChatBridge bridge(
        [&, probe](const gui::ModelRequest&) -> gui::LoadResult
        {
            loaded_off_gui_thread = std::this_thread::get_id() != gui_thread;
            return gui::LoadedEngine{make_engine(probe), "Loading model: fake.gguf\n", 4096};
        },
        fixture.settings);
    QCOMPARE(bridge.modelName(), QStringLiteral("fake"));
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
    SettingsFixture fixture;
    ChatBridge bridge([](const gui::ModelRequest&)
                      { return load_error(gui::LoadErrorKind::LoadFailed, "Model file not found: x.gguf"); },
                      fixture.settings);
    QTRY_COMPARE(bridge.state(), ChatBridge::State::Failed);
    QVERIFY(bridge.statusText().contains(QStringLiteral("Model file not found: x.gguf")));
    QCOMPARE(bridge.errorKind(), ChatBridge::ErrorKind::LoadFailed);
    QCOMPARE(bridge.errorDetail(), QStringLiteral("Model file not found: x.gguf"));
    QVERIFY(bridge.requiredRam().isNull());
    QVERIFY(bridge.availableRam().isNull());
    bridge.setContext(QStringLiteral("ctx"), QStringLiteral("A"));
    QVERIFY(!bridge.ask(QStringLiteral("q")));
}

void ChatBridgeTests::destroyingWhileLoaderRunsJoinsIt()
{
    auto probe = std::make_shared<Probe>();
    auto loader_finished = std::make_shared<std::atomic<bool>>(false);
    SettingsFixture fixture;
    auto bridge = std::make_unique<ChatBridge>(
        [probe, loader_finished](const gui::ModelRequest&) -> gui::LoadResult
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(200)); // llama.cpp init cannot be interrupted
            loader_finished->store(true);
            return gui::LoadedEngine{make_engine(probe), {}, 4096};
        },
        fixture.settings);
    int state_changes = 0;
    QObject::connect(bridge.get(), &ChatBridge::stateChanged, this, [&] { ++state_changes; });

    bridge.reset(); // joins the loader; a joinable std::thread here would call std::terminate
    QVERIFY(loader_finished->load());
    QVERIFY(probe->destroyed.load()); // the undelivered result was discarded with the bridge

    QCoreApplication::processEvents();
    QTest::qWait(50);
    QVERIFY(state_changes <= 1); // at most the Closing transition from shutdown(), never Ready
}

void ChatBridgeTests::loaderReceivesTheSettingsModelRequest()
{
    SettingsFixture fixture;
    fixture.settings.setModelPath(QStringLiteral("D:/models/other.gguf"));
    fixture.settings.setContextTokens(4096);
    fixture.settings.setCpuThreads(2);
    QVERIFY(fixture.settings.pendingModelChange());

    auto probe = std::make_shared<Probe>();
    ScriptedLoader loader;
    loader.results = {[probe] { return gui::LoadedEngine{make_engine(probe), {}, 4096}; }};
    ChatBridge bridge(loader.loader(), fixture.settings);
    QVERIFY(!fixture.settings.pendingModelChange()); // the load uses the current model settings
    QCOMPARE(bridge.modelName(), QStringLiteral("other"));
    QTRY_COMPARE(bridge.state(), ChatBridge::State::Ready);

    const std::lock_guard lock(loader.mutex);
    QCOMPARE(loader.requests.size(), std::size_t{1});
    QCOMPARE(loader.requests[0].model, std::filesystem::path(u8"D:/models/other.gguf"));
    QCOMPARE(loader.requests[0].context_tokens, 4096U);
    QCOMPARE(loader.requests[0].cpu_threads, 2U);
    QCOMPARE(bridge.errorKind(), ChatBridge::ErrorKind::None);
}

// E6 and E14: a GGUF that is not llama.
void ChatBridgeTests::unsupportedModelSetsTheErrorKind()
{
    SettingsFixture fixture;
    ChatBridge bridge(
        [](const gui::ModelRequest&)
        {
            return load_error(gui::LoadErrorKind::UnsupportedModel,
                              "The model architecture is qwen2. F1Pulse needs a Llama 3.x Instruct GGUF.");
        },
        fixture.settings);
    QSignalSpy error_changed(&bridge, &ChatBridge::errorChanged);
    QTRY_COMPARE(bridge.state(), ChatBridge::State::Failed);
    QCOMPARE(bridge.errorKind(), ChatBridge::ErrorKind::UnsupportedModel);
    QVERIFY(bridge.errorDetail().contains(QStringLiteral("qwen2")));
    QVERIFY(bridge.requiredRam().isNull());
    QVERIFY(bridge.availableRam().isNull());
    QCOMPARE(error_changed.count(), 1);
}

// E7: the refusal carries the numbers the card shows.
void ChatBridgeTests::notEnoughMemoryCarriesTheByteValues()
{
    constexpr std::uint64_t gib = std::uint64_t{1} << 30;
    SettingsFixture fixture;
    ChatBridge bridge(
        [](const gui::ModelRequest&)
        {
            return load_error(gui::LoadErrorKind::NotEnoughMemory, "Insufficient available RAM after reserve.",
                              4 * gib + gib / 4, 3 * gib);
        },
        fixture.settings);
    QTRY_COMPARE(bridge.state(), ChatBridge::State::Failed);
    QCOMPARE(bridge.errorKind(), ChatBridge::ErrorKind::NotEnoughMemory);
    QCOMPARE(bridge.requiredRam(), QVariant(QStringLiteral("4.25 GiB")));
    QCOMPARE(bridge.availableRam(), QVariant(QStringLiteral("3.00 GiB")));
}

void ChatBridgeTests::reloadIsRefusedWhileLoadingOrBusy()
{
    SettingsFixture fixture;
    auto probe = std::make_shared<Probe>();
    std::promise<void> release;
    auto released = release.get_future().share();
    ScriptedLoader loader;
    loader.results = {[probe, released]
                      {
                          released.wait();
                          return gui::LoadedEngine{make_engine(probe, blocking_script(probe)), {}, 4096};
                      },
                      [] { return gui::LoadedEngine{make_engine(std::make_shared<Probe>()), {}, 4096}; }};
    ChatBridge bridge(loader.loader(), fixture.settings);
    QVERIFY(!bridge.reloadModel()); // Loading
    release.set_value();
    QTRY_COMPARE(bridge.state(), ChatBridge::State::Ready);

    bridge.setContext(QStringLiteral("ctx"), QStringLiteral("A"));
    QVERIFY(bridge.ask(QStringLiteral("q")));
    QTRY_VERIFY(probe->entered.load());
    QVERIFY(!bridge.reloadModel()); // Busy: a reload would cut the answer
    QCOMPARE(bridge.state(), ChatBridge::State::Busy);
    QCOMPARE(loader.calls(), std::size_t{1});

    QSignalSpy finished(&bridge, &ChatBridge::answerFinished);
    bridge.stop();
    QTRY_COMPARE(finished.count(), 1);
    QVERIFY(bridge.reloadModel());
    QTRY_COMPARE(bridge.state(), ChatBridge::State::Ready);
    QCOMPARE(loader.calls(), std::size_t{2});

    // A bridge built around an engine has no loader to reload with.
    ChatBridge fixed(make_engine(std::make_shared<Probe>()), QStringLiteral("fake"));
    QVERIFY(!fixed.reloadModel());
}

void ChatBridgeTests::failedReloadStaysFailedAndAllowsRetry()
{
    SettingsFixture fixture;
    auto first = std::make_shared<Probe>();
    auto third = std::make_shared<Probe>();
    ScriptedLoader loader;
    loader.results = {[first] { return gui::LoadedEngine{make_engine(first), {}, 4096}; },
                      [] { return load_error(gui::LoadErrorKind::LoadFailed, "Failed to initialize model: no"); },
                      [third] { return gui::LoadedEngine{make_engine(third), {}, 2048}; }};
    ChatBridge bridge(loader.loader(), fixture.settings);
    QTRY_COMPARE(bridge.state(), ChatBridge::State::Ready);
    bridge.setContext(QStringLiteral("ctx"), QStringLiteral("A"));

    fixture.settings.setModelPath(QStringLiteral("D:/models/other.gguf"));
    QVERIFY(fixture.settings.pendingModelChange());
    QVERIFY(bridge.reloadModel());
    QVERIFY(!fixture.settings.pendingModelChange());
    QCOMPARE(bridge.state(), ChatBridge::State::Loading);
    QCOMPARE(bridge.modelName(), QStringLiteral("other"));
    QTRY_COMPARE(bridge.state(), ChatBridge::State::Failed);
    QVERIFY(first->destroyed.load());
    QCOMPARE(bridge.errorKind(), ChatBridge::ErrorKind::LoadFailed);
    QVERIFY(!bridge.ask(QStringLiteral("q")));
    QVERIFY(bridge.hasContext()); // the comparison survives the reload

    QVERIFY(bridge.reloadModel()); // Failed allows a retry
    QCOMPARE(bridge.errorKind(), ChatBridge::ErrorKind::None);
    QTRY_COMPARE(bridge.state(), ChatBridge::State::Ready);
    QCOMPARE(bridge.contextTokens(), 2048U);
    QSignalSpy finished(&bridge, &ChatBridge::answerFinished);
    QVERIFY(bridge.ask(QStringLiteral("q")));
    QTRY_COMPARE(finished.count(), 1);
    QVERIFY(third->entered.load());
}

void ChatBridgeTests::reloadReleasesTheOldEngineBeforeLoading()
{
    SettingsFixture fixture;
    auto first = std::make_shared<Probe>();
    auto released_before_load = std::make_shared<std::atomic<bool>>(false);
    ScriptedLoader loader;
    loader.results = {[first] { return gui::LoadedEngine{make_engine(first), {}, 4096}; },
                      [first, released_before_load]
                      {
                          // Two models never share RAM: the old engine is gone when the new load starts.
                          released_before_load->store(first->destroyed.load());
                          return gui::LoadedEngine{make_engine(std::make_shared<Probe>()), {}, 4096};
                      }};
    ChatBridge bridge(loader.loader(), fixture.settings);
    QTRY_COMPARE(bridge.state(), ChatBridge::State::Ready);
    QVERIFY(bridge.reloadModel());
    QTRY_COMPARE(bridge.state(), ChatBridge::State::Ready);
    QVERIFY(released_before_load->load());
}

void ChatBridgeTests::loadResultAfterShutdownIsDropped()
{
    SettingsFixture fixture;
    auto probe = std::make_shared<Probe>();
    ChatBridge bridge(
        [probe](const gui::ModelRequest&) -> gui::LoadResult
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
            return gui::LoadedEngine{make_engine(probe), {}, 4096};
        },
        fixture.settings);
    QSignalSpy state_changed(&bridge, &ChatBridge::stateChanged);

    bridge.shutdown(); // joins the loader; its result is already posted
    QCOMPARE(bridge.state(), ChatBridge::State::Closing);
    QCoreApplication::processEvents();
    QTest::qWait(50);
    QVERIFY(probe->destroyed.load()); // dropped and released on the GUI thread
    QCOMPARE(bridge.state(), ChatBridge::State::Closing);
    QCOMPARE(state_changed.count(), 1);
}

// E16: closing during a load cannot interrupt llama.cpp, so the window waits without blocking the GUI thread.
void ChatBridgeTests::requestCloseWhileLoadingWaitsForTheLoad()
{
    SettingsFixture fixture;
    auto probe = std::make_shared<Probe>();
    std::promise<void> release;
    auto released = release.get_future().share();
    ChatBridge bridge(
        [probe, released](const gui::ModelRequest&) -> gui::LoadResult
        {
            released.wait();
            return gui::LoadedEngine{make_engine(probe), {}, 4096};
        },
        fixture.settings);
    QSignalSpy close_ready(&bridge, &ChatBridge::closeReady);
    QSignalSpy waits_changed(&bridge, &ChatBridge::closingWaitsForLoadChanged);

    bridge.requestClose(); // returns at once
    QCOMPARE(bridge.state(), ChatBridge::State::Closing);
    QVERIFY(bridge.closingWaitsForLoad());
    QCOMPARE(waits_changed.count(), 1);
    QTest::qWait(30);
    QCOMPARE(close_ready.count(), 0);
    QVERIFY(!bridge.reloadModel());

    release.set_value();
    QTRY_COMPARE(close_ready.count(), 1);
    QVERIFY(probe->destroyed.load()); // the loaded engine is released, never made Ready
    QCOMPARE(bridge.state(), ChatBridge::State::Closing);
    QVERIFY(!bridge.ask(QStringLiteral("q")));
}

void ChatBridgeTests::requestCloseWhenReadyClosesAtOnce()
{
    auto probe = std::make_shared<Probe>();
    ChatBridge bridge(make_engine(probe), QStringLiteral("fake"));
    QSignalSpy close_ready(&bridge, &ChatBridge::closeReady);
    bridge.requestClose();
    QCOMPARE(close_ready.count(), 1);
    QVERIFY(!bridge.closingWaitsForLoad());
    QVERIFY(probe->destroyed.load());
    QCOMPARE(bridge.state(), ChatBridge::State::Closing);
}

QTEST_GUILESS_MAIN(ChatBridgeTests)
#include "ChatBridgeTests.moc"
