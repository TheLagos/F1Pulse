#include "assistant/Conversation.hpp"
#include "assistant/PromptFormat.hpp"
#include "assistant/TelemetryContext.hpp"
#include "gui/AppSettings.hpp"
#include "gui/ChatBridge.hpp"
#include "gui/ChatMessageModel.hpp"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QMetaEnum>
#include <QRegularExpression>
#include <QScopeGuard>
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
namespace assistant = f1_pulse::assistant;
namespace gui = f1_pulse::gui;
using gui::ChatBridge;
using gui::ChatMessageModel;

/// Observations shared between a test and the engine it hands to a bridge (the engine runs on the worker).
struct Probe
{
    std::atomic<bool> entered{false};
    std::atomic<bool> stop_seen{false};
    std::atomic<bool> destroyed{false};
    std::mutex mutex;
    std::vector<std::string> prompts;
    std::vector<ai::SamplingParams> params;

    auto prompt(std::size_t index) -> std::string
    {
        const std::lock_guard lock(mutex);
        return prompts.at(index);
    }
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
               const ai::SamplingParams& params) -> void override
    {
        {
            const std::lock_guard lock(m_probe->mutex);
            m_probe->prompts.emplace_back(prompt);
            m_probe->params.push_back(params);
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

/// A comparison whose key is its label. An empty text has no document, like a selection whose lap is loading.
auto comparison(const QString& text, const QString& label,
                assistant::ContextMode mode = assistant::ContextMode::Comparison) -> gui::ComparisonContext
{
    if (text.isEmpty())
    {
        return {nullptr, label, label, mode};
    }
    auto doc = std::make_shared<assistant::ContextDoc>();
    doc->text = text.toStdString() + "\n";
    doc->sections = {{"Data", {"DATA", text.toStdString()}}};
    return {doc, label, label, mode};
}

/// Answers the Nth prompt with "answer N".
auto numbered_answers(std::shared_ptr<Probe> probe) -> Script
{
    return [probe](std::string_view, const ai::CallbackFunction& callback, std::stop_token)
    {
        std::size_t count = 0;
        {
            const std::lock_guard lock(probe->mutex);
            count = probe->prompts.size();
        }
        callback(ai::TextChunk{"answer " + std::to_string(count)});
        callback(ai::Done{});
    };
}

auto row_value(const ChatMessageModel& model, int row, int role) -> QVariant
{
    return model.data(model.index(row), role);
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
    void askReportsAFullQueue();
    void contextStateFollowsSetContext();
    void destroyingMidGenerationReturnsAndDeliversNothing();
    void shutdownTwiceIsSafeAndAskIsRejectedAfterIt();
    void loaderSuccessBecomesReady();
    void loaderFailureShowsSetupError();
    void missingModelFileIsItsOwnErrorKind();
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
    void closingWaitsForLoadMarksOnlyACloseDuringALoad();
    void repeatedRequestCloseWhileLoadingDoesNotBlock();
    void requestCloseAfterShutdownDuringLoadReportsOnce();
    void multiTurnKeepsEarlierTurnsInThePrompt();
    void newChatClearsAndStopsARunningAnswer();
    void stopReachesAQuestionQueuedBehindACancelledAnswer();
    void comparisonChangeClearsTheChatButAReloadOfTheSameDoesNot();
    void promptOverflowIsAnInlineErrorAndKeepsTheChat();
    void staleOverflowIsDroppedAfterNewChatOrComparison();
    void pendingOverflowIsDroppedAfterANewerQuestion();
    void engineOverflowCanBeRetriedWithoutOlderTurns();
    void emptyAnswerIsAnInlineErrorAndNotRemembered();
    void stoppedAnswerIsMarkedAndNotRemembered();
    void generationFailureIsAnInlineError();
    void failedReloadKeepsTheConversation();
    void reloadWaitsForAStoppedAnswerToFinish_data();
    void reloadWaitsForAStoppedAnswerToFinish();
    void anExtraFinalEventIsReported();
    void promptAndSamplingFollowTheSettings();
    void contextSectionsBytesAndBudgetAreExposed();
    void limitsMatchTheFitTest();
    void enumKeysAreUniqueForQml();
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

    bridge.setComparison(comparison(QStringLiteral("LAP 3"), QStringLiteral("HAM vs VER")));
    QCOMPARE(bridge.ask(QStringLiteral("Who was faster?")), ChatBridge::AskResult::Sent);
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

    bridge.setComparison(comparison(QStringLiteral("CONTEXT-MARKER peak speed"), QStringLiteral("HAM vs VER")));
    QCOMPARE(bridge.ask(QStringLiteral("Яка різниця? <|eot_id|>")), ChatBridge::AskResult::Sent);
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

    bridge.setComparison(comparison(QStringLiteral("ctx"), QStringLiteral("A")));
    QCOMPARE(bridge.ask(QStringLiteral("first")), ChatBridge::AskResult::Sent);
    QTRY_VERIFY(probe->entered.load());
    bridge.setComparison(comparison(QStringLiteral("ctx 2"), QStringLiteral("B"))); // cancels "first", back to Ready
    QCOMPARE(bridge.state(), ChatBridge::State::Ready);
    QCOMPARE(bridge.ask(QStringLiteral("second")), ChatBridge::AskResult::Sent);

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

    bridge.setComparison(comparison(QStringLiteral("ctx"), QStringLiteral("A")));
    QCOMPARE(bridge.ask(QStringLiteral("q")), ChatBridge::AskResult::Sent);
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

    bridge.setComparison(comparison(QStringLiteral("ctx"), QStringLiteral("A")));
    QCOMPARE(bridge.ask(QStringLiteral("q")), ChatBridge::AskResult::Sent);
    QTRY_VERIFY(probe->entered.load());
    bridge.setComparison(comparison(QStringLiteral("other"), QStringLiteral("B")));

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

    bridge.setComparison(comparison(QStringLiteral("ctx"), QStringLiteral("A")));
    QCOMPARE(bridge.ask(QStringLiteral("q")), ChatBridge::AskResult::Sent);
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

    bridge.setComparison(comparison(QStringLiteral("ctx"), QStringLiteral("A")));
    QCOMPARE(bridge.ask(QStringLiteral("q")), ChatBridge::AskResult::ServiceClosed);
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

    QCOMPARE(bridge.ask(QStringLiteral("no context yet")), ChatBridge::AskResult::Unavailable);
    bridge.setComparison(comparison(QStringLiteral("ctx"), QStringLiteral("A")));
    QCOMPARE(bridge.ask(QString()), ChatBridge::AskResult::Unavailable);
    // 513 two-byte characters = 1,026 UTF-8 bytes: over the 1,024-byte cap.
    QCOMPARE(bridge.ask(QString(513, QChar(0x0457))), ChatBridge::AskResult::TooLong);
    QCOMPARE(bridge.state(), ChatBridge::State::Ready);

    // Exactly 1,024 bytes is accepted.
    QCOMPARE(bridge.ask(QString(512, QChar(0x0457))), ChatBridge::AskResult::Sent);
    QTRY_COMPARE(finished.count(), 1);
    QCOMPARE(probe->prompts.size(), std::size_t{1});
}

// Review #5: each rejection has its own reason, so the composer can say what went wrong. The queue fills when New
// chat keeps stopping answers that the engine has not returned from yet.
void ChatBridgeTests::askReportsAFullQueue()
{
    auto probe = std::make_shared<Probe>();
    std::promise<void> release;
    auto released = release.get_future().share();
    ChatBridge bridge(make_engine(probe,
                                  [released](std::string_view, const ai::CallbackFunction& callback, std::stop_token)
                                  {
                                      released.wait(); // ignores the stop until the test lets it return
                                      callback(ai::Cancelled{});
                                  }),
                      QStringLiteral("fake"));
    const auto unblock = qScopeGuard([&] { release.set_value(); });
    bridge.setComparison(comparison(QStringLiteral("ctx"), QStringLiteral("A")));

    QCOMPARE(bridge.ask(QStringLiteral("q0")), ChatBridge::AskResult::Sent);
    QTRY_VERIFY(probe->entered.load());
    // One request runs; InferenceService queues 16 more behind it, each stopped by New chat but still queued.
    for (int i = 1; i <= 16; ++i)
    {
        bridge.newChat();
        QCOMPARE(bridge.ask(QStringLiteral("q%1").arg(i)), ChatBridge::AskResult::Sent);
    }
    bridge.newChat();
    QCOMPARE(bridge.ask(QStringLiteral("one too many")), ChatBridge::AskResult::QueueFull);
    QCOMPARE(bridge.state(), ChatBridge::State::Ready);
    QCOMPARE(bridge.messages()->rowCount(), 0); // a rejected question leaves no message
}

void ChatBridgeTests::contextStateFollowsSetContext()
{
    auto probe = std::make_shared<Probe>();
    ChatBridge bridge(make_engine(probe), QStringLiteral("fake"));
    QSignalSpy changed(&bridge, &ChatBridge::contextChanged);
    QVERIFY(!bridge.hasContext());

    bridge.setComparison(comparison(QStringLiteral("ctx"), QStringLiteral("HAM vs VER · Lap 3")));
    QVERIFY(bridge.hasContext());
    QCOMPARE(bridge.contextLabel(), QStringLiteral("HAM vs VER · Lap 3"));

    // While a selection's lap loads it has no context: the input is disabled, questions are rejected.
    bridge.setComparison(comparison({}, QStringLiteral("HAM vs VER · Lap 3")));
    QVERIFY(!bridge.hasContext());
    QCOMPARE(bridge.ask(QStringLiteral("q")), ChatBridge::AskResult::Unavailable);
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

    bridge->setComparison(comparison(QStringLiteral("ctx"), QStringLiteral("A")));
    QCOMPARE(bridge->ask(QStringLiteral("q")), ChatBridge::AskResult::Sent);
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
    bridge.setComparison(comparison(QStringLiteral("ctx"), QStringLiteral("A")));

    bridge.shutdown();
    QVERIFY(probe->destroyed.load()); // the engine is released by shutdown(), not later
    bridge.shutdown();

    QCOMPARE(bridge.state(), ChatBridge::State::Closing);
    QCOMPARE(bridge.ask(QStringLiteral("q")), ChatBridge::AskResult::Unavailable);
    bridge.stop();                                                              // no service: must be a no-op
    bridge.setComparison(comparison(QStringLiteral("x"), QStringLiteral("B"))); // likewise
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
    QCOMPARE(bridge.ask(QStringLiteral("q")), ChatBridge::AskResult::Unavailable);

    QTRY_COMPARE(bridge.state(), ChatBridge::State::Ready);
    QVERIFY(loaded_off_gui_thread.load());

    QSignalSpy finished(&bridge, &ChatBridge::answerFinished);
    bridge.setComparison(comparison(QStringLiteral("ctx"), QStringLiteral("A")));
    QCOMPARE(bridge.ask(QStringLiteral("q")), ChatBridge::AskResult::Sent);
    QTRY_COMPARE(finished.count(), 1);
}

// Item 11: the card and the status line tell a missing file apart from other load failures.
void ChatBridgeTests::missingModelFileIsItsOwnErrorKind()
{
    SettingsFixture fixture;
    ChatBridge bridge([](const gui::ModelRequest&)
                      { return load_error(gui::LoadErrorKind::ModelNotFound, "D:\\models\\x.gguf"); },
                      fixture.settings);
    QTRY_COMPARE(bridge.state(), ChatBridge::State::Failed);
    QCOMPARE(bridge.errorKind(), ChatBridge::ErrorKind::ModelNotFound);
    QCOMPARE(bridge.errorDetail(), QStringLiteral("D:\\models\\x.gguf"));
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
    bridge.setComparison(comparison(QStringLiteral("ctx"), QStringLiteral("A")));
    QCOMPARE(bridge.ask(QStringLiteral("q")), ChatBridge::AskResult::Unavailable);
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

    bridge.setComparison(comparison(QStringLiteral("ctx"), QStringLiteral("A")));
    QCOMPARE(bridge.ask(QStringLiteral("q")), ChatBridge::AskResult::Sent);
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
    bridge.setComparison(comparison(QStringLiteral("ctx"), QStringLiteral("A")));

    fixture.settings.setModelPath(QStringLiteral("D:/models/other.gguf"));
    QVERIFY(fixture.settings.pendingModelChange());
    QVERIFY(bridge.reloadModel());
    QVERIFY(!fixture.settings.pendingModelChange());
    QCOMPARE(bridge.state(), ChatBridge::State::Loading);
    QCOMPARE(bridge.modelName(), QStringLiteral("other"));
    QTRY_COMPARE(bridge.state(), ChatBridge::State::Failed);
    QVERIFY(first->destroyed.load());
    QCOMPARE(bridge.errorKind(), ChatBridge::ErrorKind::LoadFailed);
    QCOMPARE(bridge.ask(QStringLiteral("q")), ChatBridge::AskResult::Unavailable);
    QVERIFY(bridge.hasContext()); // the comparison survives the reload

    QVERIFY(bridge.reloadModel()); // Failed allows a retry
    QCOMPARE(bridge.errorKind(), ChatBridge::ErrorKind::None);
    QTRY_COMPARE(bridge.state(), ChatBridge::State::Ready);
    QCOMPARE(bridge.contextTokens(), 2048U);
    QSignalSpy finished(&bridge, &ChatBridge::answerFinished);
    QCOMPARE(bridge.ask(QStringLiteral("q")), ChatBridge::AskResult::Sent);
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
    QCOMPARE(bridge.ask(QStringLiteral("q")), ChatBridge::AskResult::Unavailable);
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
    bridge.requestClose(); // already closed: reported once only
    QCOMPARE(close_ready.count(), 1);
}

// D-g: the flag records that the close began during a load. Never set by a close in another state; kept after the
// close is reported.
void ChatBridgeTests::closingWaitsForLoadMarksOnlyACloseDuringALoad()
{
    {
        SettingsFixture fixture;
        ChatBridge failed([](const gui::ModelRequest&)
                          { return load_error(gui::LoadErrorKind::ModelNotFound, "x.gguf"); }, fixture.settings);
        QTRY_COMPARE(failed.state(), ChatBridge::State::Failed);
        QSignalSpy waits_changed(&failed, &ChatBridge::closingWaitsForLoadChanged);
        QSignalSpy close_ready(&failed, &ChatBridge::closeReady);
        failed.requestClose();
        QCOMPARE(close_ready.count(), 1);
        QVERIFY(!failed.closingWaitsForLoad());
        QCOMPARE(waits_changed.count(), 0);
    }
    SettingsFixture fixture;
    auto probe = std::make_shared<Probe>();
    std::promise<void> release;
    auto released = release.get_future().share();
    ChatBridge loading(
        [probe, released](const gui::ModelRequest&) -> gui::LoadResult
        {
            released.wait_for(std::chrono::seconds(2));
            return gui::LoadedEngine{make_engine(probe), {}, 4096};
        },
        fixture.settings);
    QSignalSpy waits_changed(&loading, &ChatBridge::closingWaitsForLoadChanged);
    QSignalSpy close_ready(&loading, &ChatBridge::closeReady);
    loading.requestClose();
    QVERIFY(loading.closingWaitsForLoad());
    release.set_value();
    QTRY_COMPARE(close_ready.count(), 1);
    QVERIFY(loading.closingWaitsForLoad()); // still true after the close
    QCOMPARE(waits_changed.count(), 1);     // set once, never cleared
}

// The app's aboutToQuit handler may shut the bridge down while a close waits for the load; a later close request
// must still be answered, once.
void ChatBridgeTests::requestCloseAfterShutdownDuringLoadReportsOnce()
{
    SettingsFixture fixture;
    auto probe = std::make_shared<Probe>();
    std::promise<void> release;
    auto released = release.get_future().share();
    ChatBridge bridge(
        [probe, released](const gui::ModelRequest&) -> gui::LoadResult
        {
            released.wait_for(std::chrono::seconds(2));
            return gui::LoadedEngine{make_engine(probe), {}, 4096};
        },
        fixture.settings);
    QSignalSpy close_ready(&bridge, &ChatBridge::closeReady);

    bridge.requestClose(); // waits for the load
    QVERIFY(bridge.closingWaitsForLoad());
    release.set_value();
    bridge.shutdown(); // joins the loader; its result is dropped
    QTest::qWait(30);
    QCOMPARE(close_ready.count(), 0);

    bridge.requestClose();
    QCOMPARE(close_ready.count(), 1);
    bridge.requestClose();
    QCOMPARE(close_ready.count(), 1);
}

// The window may ask to close again while it waits for the load: that must neither block nor report twice.
void ChatBridgeTests::repeatedRequestCloseWhileLoadingDoesNotBlock()
{
    SettingsFixture fixture;
    auto probe = std::make_shared<Probe>();
    std::promise<void> release;
    auto released = release.get_future().share();
    ChatBridge bridge(
        [probe, released](const gui::ModelRequest&) -> gui::LoadResult
        {
            // Bounded, so a blocking requestClose() fails the timing check instead of hanging the test.
            released.wait_for(std::chrono::seconds(2));
            return gui::LoadedEngine{make_engine(probe), {}, 4096};
        },
        fixture.settings);
    QSignalSpy close_ready(&bridge, &ChatBridge::closeReady);

    bridge.requestClose();
    QElapsedTimer timer;
    timer.start();
    bridge.requestClose();
    bridge.requestClose();
    QVERIFY2(timer.elapsed() < 500, "a repeated requestClose() waited for the load on the GUI thread");
    QCOMPARE(bridge.state(), ChatBridge::State::Closing);
    QVERIFY(bridge.closingWaitsForLoad());
    QCOMPARE(close_ready.count(), 0);

    release.set_value();
    QTRY_COMPARE(close_ready.count(), 1);
    QVERIFY(probe->destroyed.load());
    bridge.requestClose(); // already closed: nothing more to report
    QCOMPARE(close_ready.count(), 1);
}

void ChatBridgeTests::multiTurnKeepsEarlierTurnsInThePrompt()
{
    auto probe = std::make_shared<Probe>();
    ChatBridge bridge(make_engine(probe, numbered_answers(probe)), QStringLiteral("fake"));
    QSignalSpy finished(&bridge, &ChatBridge::answerFinished);
    bridge.setComparison(comparison(QStringLiteral("ctx"), QStringLiteral("A")));

    QCOMPARE(bridge.ask(QStringLiteral("first question")), ChatBridge::AskResult::Sent);
    QTRY_COMPARE(finished.count(), 1);
    QCOMPARE(bridge.ask(QStringLiteral("second question")), ChatBridge::AskResult::Sent);
    QTRY_COMPARE(finished.count(), 2);

    const auto second = probe->prompt(1);
    QVERIFY(second.find("first question") != std::string::npos);
    QVERIFY(second.find("answer 1") != std::string::npos);
    QVERIFY(second.find("second question") != std::string::npos);

    const auto& messages = *bridge.messages();
    QCOMPARE(messages.rowCount(), 4);
    QCOMPARE(row_value(messages, 0, ChatMessageModel::RoleRole).value<ChatMessageModel::Role>(),
             ChatMessageModel::Role::User);
    QCOMPARE(row_value(messages, 0, ChatMessageModel::TextRole).toString(), QStringLiteral("first question"));
    QCOMPARE(row_value(messages, 1, ChatMessageModel::RoleRole).value<ChatMessageModel::Role>(),
             ChatMessageModel::Role::Assistant);
    QCOMPARE(row_value(messages, 1, ChatMessageModel::TextRole).toString(), QStringLiteral("answer 1"));
    QCOMPARE(row_value(messages, 3, ChatMessageModel::TextRole).toString(), QStringLiteral("answer 2"));
    QVERIFY(!row_value(messages, 3, ChatMessageModel::StreamingRole).toBool());
    QVERIFY(!row_value(messages, 3, ChatMessageModel::StoppedRole).toBool());
    QVERIFY(row_value(messages, 3, ChatMessageModel::DurationRole).toDouble() >= 0.0);
    QVERIFY(!row_value(messages, 3, ChatMessageModel::DurationRole).isNull());
    QCOMPARE(row_value(messages, 3, ChatMessageModel::ErrorKindRole).value<ChatMessageModel::ErrorKind>(),
             ChatMessageModel::ErrorKind::None);
}

void ChatBridgeTests::newChatClearsAndStopsARunningAnswer()
{
    auto probe = std::make_shared<Probe>();
    ChatBridge bridge(
        make_engine(probe,
                    [probe](std::string_view prompt, const ai::CallbackFunction& callback, std::stop_token stop)
                    {
                        if (prompt.find("WAIT-FOR-STOP") != std::string_view::npos)
                        {
                            wait_for_stop(stop);
                            probe->stop_seen = true;
                            callback(ai::Cancelled{});
                            return;
                        }
                        callback(ai::TextChunk{"remembered answer"});
                        callback(ai::Done{});
                    }),
        QStringLiteral("fake"));
    QSignalSpy finished(&bridge, &ChatBridge::answerFinished);
    QSignalSpy cleared(&bridge, &ChatBridge::chatCleared);
    bridge.setComparison(comparison(QStringLiteral("ctx"), QStringLiteral("A")));
    QCOMPARE(cleared.count(), 0); // the first comparison has nothing to clear

    QCOMPARE(bridge.ask(QStringLiteral("first question")), ChatBridge::AskResult::Sent);
    QTRY_COMPARE(finished.count(), 1);
    probe->entered = false; // set again once the worker runs the next request
    QCOMPARE(bridge.ask(QStringLiteral("WAIT-FOR-STOP")), ChatBridge::AskResult::Sent);
    QCOMPARE(bridge.state(), ChatBridge::State::Busy);
    QTRY_VERIFY(probe->entered.load());

    bridge.newChat();
    QCOMPARE(bridge.state(), ChatBridge::State::Ready);
    QCOMPARE(cleared.count(), 1);
    QCOMPARE(bridge.messages()->rowCount(), 0);
    QCOMPARE(bridge.liveAnswer(), QString());
    QTRY_VERIFY(probe->stop_seen.load());
    QTest::qWait(50);
    QCOMPARE(finished.count(), 1); // the stopped answer's events are stale

    QCOMPARE(bridge.ask(QStringLiteral("next question")), ChatBridge::AskResult::Sent);
    QTRY_COMPARE(finished.count(), 2);
    QVERIFY(probe->prompt(2).find("first question") == std::string::npos);
    QVERIFY(probe->prompt(2).find("remembered answer") == std::string::npos);
    QVERIFY(bridge.hasContext()); // the comparison stays
}

// Report §6 item 2: after New chat the cancelled answer may still be winding down on the worker. Stop on the next
// question must reach that question, even while it is still queued behind the old one.
void ChatBridgeTests::stopReachesAQuestionQueuedBehindACancelledAnswer()
{
    auto probe = std::make_shared<Probe>();
    auto release_first = std::make_shared<std::atomic<bool>>(false);
    ChatBridge bridge(
        make_engine(probe,
                    [probe, release_first](std::string_view prompt, const ai::CallbackFunction& callback,
                                           std::stop_token stop)
                    {
                        if (prompt.find("SLOW-TO-STOP") != std::string_view::npos)
                        {
                            wait_for_stop(stop);
                            probe->stop_seen = true;
                            while (!release_first->load()) // still winding down after the stop
                            {
                                std::this_thread::sleep_for(std::chrono::milliseconds(2));
                            }
                            callback(ai::Cancelled{});
                            return;
                        }
                        if (stop.stop_requested())
                        {
                            callback(ai::Cancelled{});
                            return;
                        }
                        callback(ai::TextChunk{"full answer"});
                        callback(ai::Done{});
                    }),
        QStringLiteral("fake"));
    QSignalSpy finished(&bridge, &ChatBridge::answerFinished);
    bridge.setComparison(comparison(QStringLiteral("ctx"), QStringLiteral("A")));

    QCOMPARE(bridge.ask(QStringLiteral("SLOW-TO-STOP")), ChatBridge::AskResult::Sent);
    QTRY_VERIFY(probe->entered.load());
    bridge.newChat();
    QTRY_VERIFY(probe->stop_seen.load()); // the old answer is stopped but has not returned yet

    QCOMPARE(bridge.ask(QStringLiteral("second question")), ChatBridge::AskResult::Sent);
    QCOMPARE(bridge.state(), ChatBridge::State::Busy);
    bridge.stop();
    release_first->store(true);

    QTRY_COMPARE(finished.count(), 1);
    QCOMPARE(finished.at(0).at(0).value<ChatBridge::Outcome>(), ChatBridge::Outcome::Cancelled);
    QCOMPARE(bridge.state(), ChatBridge::State::Ready);
    QVERIFY(!bridge.liveAnswer().contains(QStringLiteral("full answer")));
    {
        const std::lock_guard lock(probe->mutex);
        QCOMPARE(probe->prompts.size(), std::size_t{1}); // the stopped question never reached the engine
    }
}

void ChatBridgeTests::comparisonChangeClearsTheChatButAReloadOfTheSameDoesNot()
{
    auto probe = std::make_shared<Probe>();
    ChatBridge bridge(make_engine(probe, numbered_answers(probe)), QStringLiteral("fake"));
    QSignalSpy finished(&bridge, &ChatBridge::answerFinished);
    QSignalSpy cleared(&bridge, &ChatBridge::chatCleared);
    bridge.setComparison(comparison(QStringLiteral("ctx"), QStringLiteral("HAM|VER|3")));
    QCOMPARE(bridge.ask(QStringLiteral("q1")), ChatBridge::AskResult::Sent);
    QTRY_COMPARE(finished.count(), 1);

    // The same selection loading again (no document, then the document) keeps the chat.
    bridge.setComparison(comparison({}, QStringLiteral("HAM|VER|3")));
    QVERIFY(!bridge.hasContext());
    bridge.setComparison(comparison(QStringLiteral("ctx"), QStringLiteral("HAM|VER|3")));
    QCOMPARE(cleared.count(), 0);
    QCOMPARE(bridge.messages()->rowCount(), 2);

    // Another lap is another comparison: the chat is cleared as soon as it is selected.
    bridge.setComparison(comparison({}, QStringLiteral("HAM|VER|4")));
    QCOMPARE(cleared.count(), 1);
    QCOMPARE(bridge.messages()->rowCount(), 0);
    bridge.setComparison(comparison(QStringLiteral("ctx 4"), QStringLiteral("HAM|VER|4")));
    QCOMPARE(cleared.count(), 1);
    QCOMPARE(bridge.ask(QStringLiteral("q2")), ChatBridge::AskResult::Sent);
    QTRY_COMPARE(finished.count(), 2);
    QVERIFY(probe->prompt(1).find("q1") == std::string::npos);
    QVERIFY(probe->prompt(1).find("CONTEXT\nctx 4") != std::string::npos);
}

// E9 from the budget: the context and the question alone do not fit, so nothing is submitted.
void ChatBridgeTests::promptOverflowIsAnInlineErrorAndKeepsTheChat()
{
    auto probe = std::make_shared<Probe>();
    // 1,200 tokens of context: a 512-token answer leaves no room for the context.
    ChatBridge bridge(make_engine(probe, numbered_answers(probe)), QStringLiteral("fake"), nullptr, 1200);
    QSignalSpy finished(&bridge, &ChatBridge::answerFinished);
    bridge.setComparison(comparison(QStringLiteral("small"), QStringLiteral("A")));
    QCOMPARE(bridge.ask(QStringLiteral("q1")), ChatBridge::AskResult::Sent);
    QTRY_COMPARE(finished.count(), 1);

    bridge.setComparison(comparison(QString(2000, QLatin1Char('x')), QStringLiteral("A")));
    QCOMPARE(bridge.ask(QStringLiteral("q2")), ChatBridge::AskResult::Sent); // taken: the answer is an inline error
    QCOMPARE(bridge.state(), ChatBridge::State::Ready);
    QTRY_COMPARE(finished.count(), 2); // queued, so the v0.1 panel has added its pending row first
    QCOMPARE(finished.at(1).at(0).value<ChatBridge::Outcome>(), ChatBridge::Outcome::ContextOverflow);
    {
        const std::lock_guard lock(probe->mutex);
        QCOMPARE(probe->prompts.size(), std::size_t{1}); // nothing was submitted
    }
    const auto& messages = *bridge.messages();
    QCOMPARE(messages.rowCount(), 4); // the earlier exchange stays
    QCOMPARE(row_value(messages, 2, ChatMessageModel::TextRole).toString(), QStringLiteral("q2"));
    QCOMPARE(row_value(messages, 3, ChatMessageModel::ErrorKindRole).value<ChatMessageModel::ErrorKind>(),
             ChatMessageModel::ErrorKind::Overflow);
    QVERIFY(!row_value(messages, 3, ChatMessageModel::StreamingRole).toBool());

    // Retrying cannot help when the context alone is too large: the card stays an Overflow.
    QVERIFY(bridge.retryWithoutOlder());
    QCOMPARE(messages.rowCount(), 4);
    QCOMPARE(row_value(messages, 3, ChatMessageModel::ErrorKindRole).value<ChatMessageModel::ErrorKind>(),
             ChatMessageModel::ErrorKind::Overflow);
    QTRY_COMPARE(finished.count(), 3);

    // The failed retry forgot nothing: the next question still carries the first exchange.
    bridge.setComparison(comparison(QStringLiteral("small"), QStringLiteral("A")));
    QCOMPARE(bridge.ask(QStringLiteral("q3")), ChatBridge::AskResult::Sent);
    QTRY_COMPARE(finished.count(), 4);
    const auto next = probe->prompt(1);
    QVERIFY(next.find("q1") != std::string::npos);
    QVERIFY(next.find("answer 1") != std::string::npos);
    QVERIFY(next.find("q3") != std::string::npos);
}

// A budget Overflow is reported queued; a new chat or comparison before it arrives makes it stale.
void ChatBridgeTests::staleOverflowIsDroppedAfterNewChatOrComparison()
{
    auto probe = std::make_shared<Probe>();
    ChatBridge bridge(make_engine(probe), QStringLiteral("fake"), nullptr, 1200);
    QSignalSpy finished(&bridge, &ChatBridge::answerFinished);
    const auto too_large = QString(2000, QLatin1Char('x'));

    bridge.setComparison(comparison(too_large, QStringLiteral("A")));
    // An inline Overflow, reported after this returns.
    QCOMPARE(bridge.ask(QStringLiteral("q1")), ChatBridge::AskResult::Sent);
    bridge.newChat();
    QTest::qWait(30);
    QCOMPARE(finished.count(), 0);

    QCOMPARE(bridge.ask(QStringLiteral("q2")), ChatBridge::AskResult::Sent);
    bridge.setComparison(comparison(too_large, QStringLiteral("B")));
    QTest::qWait(30);
    QCOMPARE(finished.count(), 0);

    // Still reported when nothing intervenes.
    QCOMPARE(bridge.ask(QStringLiteral("q3")), ChatBridge::AskResult::Sent);
    QTRY_COMPARE(finished.count(), 1);
    QCOMPARE(outcome_of(finished, 0), ChatBridge::Outcome::ContextOverflow);
}

// A newer question replaces the pending Overflow report: only the newer one is reported.
void ChatBridgeTests::pendingOverflowIsDroppedAfterANewerQuestion()
{
    auto probe = std::make_shared<Probe>();
    ChatBridge bridge(make_engine(probe), QStringLiteral("fake"), nullptr, 1200);
    QSignalSpy finished(&bridge, &ChatBridge::answerFinished);
    bridge.setComparison(comparison(QString(2000, QLatin1Char('x')), QStringLiteral("A")));

    QCOMPARE(bridge.ask(QStringLiteral("q1")), ChatBridge::AskResult::Sent); // Overflow, reported after this returns
    QCOMPARE(bridge.ask(QStringLiteral("q2")), ChatBridge::AskResult::Sent); // Ready again at once: a newer Overflow
    QTRY_COMPARE(finished.count(), 1);
    QTest::qWait(30);
    QCOMPARE(finished.count(), 1);
    QCOMPARE(outcome_of(finished, 0), ChatBridge::Outcome::ContextOverflow);
    QCOMPARE(bridge.messages()->rowCount(), 4);
}

// E9 from the engine: the estimate let the prompt through, the engine refused it, and the retry drops history.
void ChatBridgeTests::engineOverflowCanBeRetriedWithoutOlderTurns()
{
    auto probe = std::make_shared<Probe>();
    ChatBridge bridge(
        make_engine(probe,
                    [](std::string_view prompt, const ai::CallbackFunction& callback, std::stop_token)
                    {
                        if (prompt.find("old answer") != std::string_view::npos)
                        {
                            callback(
                                ai::Failed{ai::EngineError{ai::EngineErrorCode::ContextOverflow, "too many tokens"}});
                            return;
                        }
                        callback(ai::TextChunk{prompt.find("SECOND-Q") != std::string_view::npos ? "new answer"
                                                                                                 : "old answer"});
                        callback(ai::Done{});
                    }),
        QStringLiteral("fake"));
    QSignalSpy finished(&bridge, &ChatBridge::answerFinished);
    bridge.setComparison(comparison(QStringLiteral("ctx"), QStringLiteral("A")));
    QVERIFY(!bridge.retryWithoutOlder()); // nothing to retry
    QCOMPARE(bridge.ask(QStringLiteral("q1")), ChatBridge::AskResult::Sent);
    QTRY_COMPARE(finished.count(), 1);
    QCOMPARE(bridge.ask(QStringLiteral("SECOND-Q")), ChatBridge::AskResult::Sent);
    QTRY_COMPARE(finished.count(), 2);
    QCOMPARE(finished.at(1).at(0).value<ChatBridge::Outcome>(), ChatBridge::Outcome::ContextOverflow);

    const auto& messages = *bridge.messages();
    QCOMPARE(messages.rowCount(), 4);
    QCOMPARE(row_value(messages, 3, ChatMessageModel::ErrorKindRole).value<ChatMessageModel::ErrorKind>(),
             ChatMessageModel::ErrorKind::Overflow);

    QVERIFY(bridge.retryWithoutOlder());
    QCOMPARE(bridge.state(), ChatBridge::State::Busy);
    QTRY_COMPARE(finished.count(), 3);
    QCOMPARE(finished.at(2).at(0).value<ChatBridge::Outcome>(), ChatBridge::Outcome::Done);
    QCOMPARE(messages.rowCount(), 4); // the error card became the answer
    QCOMPARE(row_value(messages, 3, ChatMessageModel::TextRole).toString(), QStringLiteral("new answer"));
    QCOMPARE(row_value(messages, 3, ChatMessageModel::ErrorKindRole).value<ChatMessageModel::ErrorKind>(),
             ChatMessageModel::ErrorKind::None);
    const auto retried = probe->prompt(2);
    QVERIFY(retried.find("old answer") == std::string::npos);
    QVERIFY(retried.find("SECOND-Q") != std::string::npos);
    QVERIFY(!bridge.retryWithoutOlder()); // the pending question was answered
}

// E12
void ChatBridgeTests::emptyAnswerIsAnInlineErrorAndNotRemembered()
{
    auto probe = std::make_shared<Probe>();
    ChatBridge bridge(make_engine(probe,
                                  [](std::string_view prompt, const ai::CallbackFunction& callback, std::stop_token)
                                  {
                                      if (prompt.find("EMPTY-PLEASE") != std::string_view::npos)
                                      {
                                          callback(ai::TextChunk{" \n "});
                                      }
                                      else
                                      {
                                          callback(ai::TextChunk{"fine"});
                                      }
                                      callback(ai::Done{});
                                  }),
                      QStringLiteral("fake"));
    QSignalSpy finished(&bridge, &ChatBridge::answerFinished);
    bridge.setComparison(comparison(QStringLiteral("ctx"), QStringLiteral("A")));
    QCOMPARE(bridge.ask(QStringLiteral("EMPTY-PLEASE")), ChatBridge::AskResult::Sent);
    QTRY_COMPARE(finished.count(), 1);
    const auto& messages = *bridge.messages();
    QCOMPARE(row_value(messages, 1, ChatMessageModel::ErrorKindRole).value<ChatMessageModel::ErrorKind>(),
             ChatMessageModel::ErrorKind::Empty);
    QVERIFY(row_value(messages, 1, ChatMessageModel::TextRole).toString().isEmpty());

    QCOMPARE(bridge.ask(QStringLiteral("again")), ChatBridge::AskResult::Sent);
    QTRY_COMPARE(finished.count(), 2);
    QVERIFY(probe->prompt(1).find("EMPTY-PLEASE") == std::string::npos);
}

// E11
void ChatBridgeTests::stoppedAnswerIsMarkedAndNotRemembered()
{
    auto probe = std::make_shared<Probe>();
    ChatBridge bridge(
        make_engine(probe,
                    [](std::string_view prompt, const ai::CallbackFunction& callback, std::stop_token stop)
                    {
                        if (prompt.find("STREAM-UNTIL-STOP") != std::string_view::npos)
                        {
                            callback(ai::TextChunk{"partial"});
                            wait_for_stop(stop);
                            callback(ai::Cancelled{});
                            return;
                        }
                        callback(ai::TextChunk{"short"});
                        callback(ai::Done{});
                    }),
        QStringLiteral("fake"));
    QSignalSpy finished(&bridge, &ChatBridge::answerFinished);
    bridge.setComparison(comparison(QStringLiteral("ctx"), QStringLiteral("A")));
    QCOMPARE(bridge.ask(QStringLiteral("STREAM-UNTIL-STOP")), ChatBridge::AskResult::Sent);
    const auto& messages = *bridge.messages();
    QTRY_COMPARE(row_value(messages, 1, ChatMessageModel::TextRole).toString(), QStringLiteral("partial"));
    QVERIFY(row_value(messages, 1, ChatMessageModel::StreamingRole).toBool());
    bridge.stop();
    QTRY_COMPARE(finished.count(), 1);
    QVERIFY(row_value(messages, 1, ChatMessageModel::StoppedRole).toBool());
    QVERIFY(!row_value(messages, 1, ChatMessageModel::StreamingRole).toBool());
    QCOMPARE(row_value(messages, 1, ChatMessageModel::TextRole).toString(), QStringLiteral("partial"));

    QCOMPARE(bridge.ask(QStringLiteral("next")), ChatBridge::AskResult::Sent);
    QTRY_COMPARE(finished.count(), 2);
    QVERIFY(probe->prompt(1).find("STREAM-UNTIL-STOP") == std::string::npos);
}

// E10
void ChatBridgeTests::generationFailureIsAnInlineError()
{
    auto probe = std::make_shared<Probe>();
    ChatBridge bridge(
        make_engine(probe, [](std::string_view, const ai::CallbackFunction& callback, std::stop_token)
                    { callback(ai::Failed{ai::EngineError{ai::EngineErrorCode::DecodeFailed, "decode failed"}}); }),
        QStringLiteral("fake"));
    QSignalSpy finished(&bridge, &ChatBridge::answerFinished);
    bridge.setComparison(comparison(QStringLiteral("ctx"), QStringLiteral("A")));
    QCOMPARE(bridge.ask(QStringLiteral("q")), ChatBridge::AskResult::Sent);
    QTRY_COMPARE(finished.count(), 1);
    QCOMPARE(finished.at(0).at(0).value<ChatBridge::Outcome>(), ChatBridge::Outcome::Error);
    const auto& messages = *bridge.messages();
    QCOMPARE(row_value(messages, 1, ChatMessageModel::ErrorKindRole).value<ChatMessageModel::ErrorKind>(),
             ChatMessageModel::ErrorKind::GenerationFailed);
    QCOMPARE(row_value(messages, 1, ChatMessageModel::ErrorDetailRole).toString(), QStringLiteral("decode failed"));
    QVERIFY(!bridge.retryWithoutOlder()); // only an overflow is retried without history
}

// Review #3: after New chat stops an answer, the state is Ready while the engine still returns from it. A reload then
// would join the worker on the GUI thread, so it is refused, and answerFinishing (which disables Apply) stays true,
// until that request's terminal event arrives, whichever it is.
void ChatBridgeTests::reloadWaitsForAStoppedAnswerToFinish_data()
{
    QTest::addColumn<bool>("endsWithError");
    QTest::newRow("cancelled") << false;
    QTest::newRow("error") << true;
}

void ChatBridgeTests::reloadWaitsForAStoppedAnswerToFinish()
{
    QFETCH(bool, endsWithError);
    SettingsFixture fixture;
    auto probe = std::make_shared<Probe>();
    std::promise<void> release;
    auto released = release.get_future().share();
    Script script =
        [probe, released, endsWithError](std::string_view, const ai::CallbackFunction& callback, std::stop_token stop)
    {
        wait_for_stop(stop);
        probe->stop_seen = true;
        released.wait(); // still returning from the engine after the stop
        if (endsWithError)
        {
            callback(ai::Failed{ai::EngineError{ai::EngineErrorCode::DecodeFailed, "decode failed"}});
        }
        else
        {
            callback(ai::Cancelled{});
        }
    };
    ScriptedLoader loader;
    loader.results = {[probe, script] { return gui::LoadedEngine{make_engine(probe, script), {}, 4096}; },
                      [] { return gui::LoadedEngine{make_engine(std::make_shared<Probe>()), {}, 4096}; }};
    ChatBridge bridge(loader.loader(), fixture.settings);
    bool released_once = false;
    const auto unblock = qScopeGuard( // a failed check returns early: free the engine before the bridge joins it
        [&]
        {
            if (!released_once)
            {
                release.set_value();
            }
        });
    QTRY_COMPARE(bridge.state(), ChatBridge::State::Ready);
    QVERIFY(!bridge.answerFinishing());
    QSignalSpy finishing(&bridge, &ChatBridge::answerFinishingChanged);

    bridge.setComparison(comparison(QStringLiteral("ctx"), QStringLiteral("A")));
    QCOMPARE(bridge.ask(QStringLiteral("q")), ChatBridge::AskResult::Sent);
    QTRY_VERIFY(probe->entered.load());
    QVERIFY(bridge.answerFinishing());
    bridge.newChat();
    QTRY_VERIFY(probe->stop_seen.load());
    QCOMPARE(bridge.state(), ChatBridge::State::Ready);
    QVERIFY(bridge.answerFinishing());
    QVERIFY(!bridge.reloadModel()); // would wait on the GUI thread for the stopped answer
    QCOMPARE(loader.calls(), std::size_t{1});

    release.set_value();
    released_once = true;
    QTRY_VERIFY(!bridge.answerFinishing());
    QVERIFY(finishing.count() >= 2);
    QCOMPARE(bridge.state(), ChatBridge::State::Ready); // the stale terminal event changes nothing else
    QVERIFY(bridge.reloadModel());
    QTRY_COMPARE(bridge.state(), ChatBridge::State::Ready);
    QCOMPARE(loader.calls(), std::size_t{2});
}

// An engine owes one final event per request. A second one finds the unfinished count at 0: the count stays at 0 and a
// warning names the broken contract, so a drifting count cannot go unnoticed.
void ChatBridgeTests::anExtraFinalEventIsReported()
{
    auto probe = std::make_shared<Probe>();
    ChatBridge bridge(make_engine(probe,
                                  [](std::string_view, const ai::CallbackFunction& callback, std::stop_token)
                                  {
                                      callback(ai::TextChunk{"answer"});
                                      callback(ai::Done{});
                                      callback(ai::Done{}); // breaks the one-final-event contract
                                  }),
                      QStringLiteral("fake"));
    QSignalSpy finished(&bridge, &ChatBridge::answerFinished);
    bridge.setComparison(comparison(QStringLiteral("ctx"), QStringLiteral("A")));

    QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("more than one final event")));
    QCOMPARE(bridge.ask(QStringLiteral("q")), ChatBridge::AskResult::Sent);
    QTRY_COMPARE(finished.count(), 1);
    QTRY_VERIFY(!bridge.answerFinishing());
    QTest::qWait(20); // the second Done is queued behind the first
    QVERIFY(!bridge.answerFinishing());
    QCOMPARE(finished.count(), 1);
}

void ChatBridgeTests::failedReloadKeepsTheConversation()
{
    SettingsFixture fixture;
    auto first = std::make_shared<Probe>();
    auto third = std::make_shared<Probe>();
    ScriptedLoader loader;
    loader.results = {[first] { return gui::LoadedEngine{make_engine(first, numbered_answers(first)), {}, 4096}; },
                      [] { return load_error(gui::LoadErrorKind::LoadFailed, "Failed to initialize model: no"); },
                      [third] { return gui::LoadedEngine{make_engine(third, numbered_answers(third)), {}, 4096}; }};
    ChatBridge bridge(loader.loader(), fixture.settings);
    QTRY_COMPARE(bridge.state(), ChatBridge::State::Ready);
    QSignalSpy finished(&bridge, &ChatBridge::answerFinished);
    QSignalSpy cleared(&bridge, &ChatBridge::chatCleared);
    bridge.setComparison(comparison(QStringLiteral("ctx"), QStringLiteral("A")));
    QCOMPARE(bridge.ask(QStringLiteral("before reload")), ChatBridge::AskResult::Sent);
    QTRY_COMPARE(finished.count(), 1);

    QVERIFY(bridge.reloadModel());
    QTRY_COMPARE(bridge.state(), ChatBridge::State::Failed);
    QCOMPARE(bridge.messages()->rowCount(), 2);
    QVERIFY(bridge.reloadModel());
    QTRY_COMPARE(bridge.state(), ChatBridge::State::Ready);
    QCOMPARE(bridge.messages()->rowCount(), 2);
    QCOMPARE(cleared.count(), 0);

    QCOMPARE(bridge.ask(QStringLiteral("after reload")), ChatBridge::AskResult::Sent);
    QTRY_COMPARE(finished.count(), 2);
    const auto prompt = third->prompt(0);
    QVERIFY(prompt.find("before reload") != std::string::npos);
    QVERIFY(prompt.find("answer 1") != std::string::npos);
}

void ChatBridgeTests::promptAndSamplingFollowTheSettings()
{
    SettingsFixture fixture;
    auto& settings = fixture.settings;
    settings.setAnswerLanguage(gui::AppSettings::AnswerLanguage::English);
    settings.setDetail(gui::AppSettings::Detail::Brief);
    settings.setMaxAnswerTokens(256);
    settings.setTemperature(0.5);
    settings.setTopP(0.75);
    settings.setHistoryTurns(0);

    auto probe = std::make_shared<Probe>();
    ChatBridge bridge(make_engine(probe, numbered_answers(probe)), QStringLiteral("fake"), &settings);
    QSignalSpy finished(&bridge, &ChatBridge::answerFinished);
    bridge.setComparison(
        comparison(QStringLiteral("solo ctx"), QStringLiteral("HAM|-|3"), assistant::ContextMode::Solo));
    QCOMPARE(bridge.ask(QStringLiteral("q1")), ChatBridge::AskResult::Sent);
    QTRY_COMPARE(finished.count(), 1);
    QCOMPARE(bridge.ask(QStringLiteral("q2")), ChatBridge::AskResult::Sent);
    QTRY_COMPARE(finished.count(), 2);

    // The prompt is exactly what Conversation builds from the GUI system text for this mode and style.
    assistant::Conversation expected;
    expected.set_system(assistant::system_instructions(assistant::ContextMode::Solo,
                                                       {assistant::AnswerLanguage::English, assistant::Detail::Brief}));
    expected.set_context("solo ctx\n");
    expected.add_turn("q1", "answer 1"); // history 0: left out of the prompt
    const auto built = expected.build_prompt("q2", 4096, 256, 0);
    QVERIFY(built.has_value());
    QCOMPARE(probe->prompt(1), built->prompt);

    const std::lock_guard lock(probe->mutex);
    const auto& params = probe->params.at(1);
    QCOMPARE(params.max_tokens, 256U);
    QCOMPARE(params.temperature, 0.5F);
    QCOMPARE(params.top_p, 0.75F);
    QVERIFY(params.stop_sequences == assistant::llama3_stop_sequences());
}

void ChatBridgeTests::contextSectionsBytesAndBudgetAreExposed()
{
    SettingsFixture fixture;
    fixture.settings.setMaxAnswerTokens(1024);
    auto probe = std::make_shared<Probe>();
    ChatBridge bridge(make_engine(probe), QStringLiteral("fake"), &fixture.settings, 4096);
    QVERIFY(bridge.contextSections().isEmpty());
    QVERIFY(bridge.contextBytes().isNull()); // no context: unknown, not 0

    QSignalSpy changed(&bridge, &ChatBridge::contextChanged);
    bridge.setComparison(comparison(QStringLiteral("line"), QStringLiteral("A")));
    const auto sections = bridge.contextSections();
    QCOMPARE(sections.size(), 1);
    const auto section = sections.at(0).toMap();
    QCOMPARE(section.value(QStringLiteral("title")).toString(), QStringLiteral("Data"));
    QCOMPARE(section.value(QStringLiteral("lines")).toStringList(),
             (QStringList{QStringLiteral("DATA"), QStringLiteral("line")}));
    // The fixed part of every prompt: the system instructions plus the context.
    const auto system = assistant::system_instructions(assistant::ContextMode::Comparison, {});
    QCOMPARE(bridge.contextBytes(),
             QVariant(static_cast<int>(system.size() + std::string("\n\nCONTEXT\nline\n").size())));
    // The prompt budget in bytes: (n_ctx - answer tokens) tokens back through the bytes / 2.5 + 10 % estimate.
    QCOMPARE(bridge.contextBudgetBytes(), QVariant((4096 - 1024) * 25 / 11));
    QVERIFY(changed.count() >= 1);

    QSignalSpy budget(&bridge, &ChatBridge::contextBudgetChanged);
    fixture.settings.setMaxAnswerTokens(512);
    QCOMPARE(budget.count(), 1);
    QCOMPARE(changed.count(), 1); // the comparison did not change
    QCOMPARE(bridge.contextBudgetBytes(), QVariant((4096 - 512) * 25 / 11));

    // No model loaded: no budget.
    SettingsFixture other;
    ChatBridge loading([](const gui::ModelRequest&) { return load_error(gui::LoadErrorKind::LoadFailed, "no"); },
                       other.settings);
    QVERIFY(loading.contextBudgetBytes().isNull());
}

// The assistant.context fit test assumes these limits.
void ChatBridgeTests::limitsMatchTheFitTest()
{
    QCOMPARE(ChatBridge::max_question_bytes, std::size_t{1024});
    QCOMPARE(gui::AppSettings::max_answer_tokens, 1024);
    QCOMPARE(gui::AppSettings::contextTokenOptions(), (QList<int>{0, 4096}));
}

// QML puts the keys of every enum of a type in one scope (ChatBridge.Failed): a shared key overwrites another
// enum's value and logs a registration warning (report §6 item 4).
void ChatBridgeTests::enumKeysAreUniqueForQml()
{
    QStringList keys;
    const auto& meta = ChatBridge::staticMetaObject;
    for (int e = meta.enumeratorOffset(); e < meta.enumeratorCount(); ++e)
    {
        const auto enumerator = meta.enumerator(e);
        for (int k = 0; k < enumerator.keyCount(); ++k)
        {
            const auto key = QString::fromLatin1(enumerator.key(k));
            QVERIFY2(!keys.contains(key), qPrintable(key + QStringLiteral(" is a key of two ChatBridge enums")));
            keys.append(key);
        }
    }
    QVERIFY(keys.contains(QStringLiteral("Error")));
}

QTEST_GUILESS_MAIN(ChatBridgeTests)
#include "ChatBridgeTests.moc"
