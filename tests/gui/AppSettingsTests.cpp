#include "gui/AppSettings.hpp"

#include "assistant/PromptFormat.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QSettings>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QUrl>
#include <QtTest>

#include <memory>

namespace
{
namespace assistant = f1_pulse::assistant;
namespace gui = f1_pulse::gui;
using gui::AppSettings;

constexpr int detected_cores = 12;
constexpr int max_threads = 8; // config::validate accepts at most 8 threads

class AppSettingsTests final : public QObject
{
    Q_OBJECT

  private:
    QTemporaryDir m_dir;

    auto settings_file() const -> QString
    {
        return m_dir.filePath(QStringLiteral("settings.ini"));
    }

    auto default_model() const -> QString
    {
        return m_dir.filePath(QStringLiteral("default.gguf"));
    }

    auto store() const -> std::unique_ptr<QSettings>
    {
        return std::make_unique<QSettings>(settings_file(), QSettings::IniFormat);
    }

    auto environment() const -> AppSettings::Environment
    {
        return {detected_cores, default_model()};
    }

    void write_file(const QString& path, const QByteArray& bytes) const
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        QCOMPARE(file.write(bytes), bytes.size());
    }

  private slots:
    void init()
    {
        QVERIFY(m_dir.isValid());
        QFile::remove(settings_file());
    }

    // S14 footer: the build's version and backend, as main.cpp passes them.
    void the_footer_values_come_from_the_environment()
    {
        const auto backing = store();
        AppSettings::Environment environment{detected_cores, default_model()};
        environment.app_version = QStringLiteral("v0.2");
        environment.backend = QStringLiteral("CPU");
        AppSettings settings(*backing, environment);
        QCOMPARE(settings.appVersion(), QStringLiteral("v0.2"));
        QCOMPARE(settings.backend(), QStringLiteral("CPU"));
    }

    // Review #8: the file dialog's URL becomes a local path through QUrl, so a network share keeps its host.
    void a_picked_file_url_becomes_a_local_path()
    {
        const auto backing = store();
        AppSettings settings(*backing, {detected_cores, default_model()});
#ifdef Q_OS_WIN
        QCOMPARE(settings.localPath(QUrl(QStringLiteral("file:///D:/models/m.gguf"))),
                 QStringLiteral("D:/models/m.gguf"));
        QCOMPARE(settings.localPath(QUrl(QStringLiteral("file:///D:/My%20Models/m.gguf"))),
                 QStringLiteral("D:/My Models/m.gguf"));
#else
        QCOMPARE(settings.localPath(QUrl(QStringLiteral("file:///home/u/m.gguf"))), QStringLiteral("/home/u/m.gguf"));
        QCOMPARE(settings.localPath(QUrl(QStringLiteral("file:///home/u/My%20Models/m.gguf"))),
                 QStringLiteral("/home/u/My Models/m.gguf"));
#endif
        // A UNC path: the regex the view used turned this into file://server/... and the check said not found.
        QCOMPARE(settings.localPath(QUrl(QStringLiteral("file://server/share/m.gguf"))),
                 QStringLiteral("//server/share/m.gguf"));
        QVERIFY(settings.localPath(QUrl(QStringLiteral("https://example.com/m.gguf"))).isEmpty());
    }

    // Item 11: a stored relative path never depends on the working directory.
    void a_relative_model_path_resolves_from_the_search_folders()
    {
        QVERIFY(QDir(m_dir.path()).mkpath(QStringLiteral("exe/model")));
        QVERIFY(QDir(m_dir.path()).mkpath(QStringLiteral("repo/model")));
        const auto exe_dir = m_dir.filePath(QStringLiteral("exe"));
        const auto repo_root = m_dir.filePath(QStringLiteral("repo"));
        write_file(repo_root + QStringLiteral("/model/b.gguf"), QByteArrayLiteral("GGUF"));
        const auto backing = store();
        backing->setValue(QStringLiteral("model/path"), QStringLiteral("model/b.gguf"));
        AppSettings settings(*backing, {detected_cores, default_model(), {exe_dir, repo_root}});
        QCOMPARE(settings.modelPath(), QStringLiteral("model/b.gguf")); // shown as stored
        QCOMPARE(QDir::cleanPath(settings.modelSettings().path), QDir::cleanPath(repo_root + "/model/b.gguf"));

        settings.setModelPath(QStringLiteral("model/none.gguf")); // found nowhere: the executable folder's path
        QCOMPARE(QDir::cleanPath(settings.modelSettings().path), QDir::cleanPath(exe_dir + "/model/none.gguf"));

        settings.setModelPath(default_model()); // absolute: unchanged
        QCOMPARE(settings.modelSettings().path, default_model());
    }

    void an_empty_store_gives_the_defaults_without_a_reset()
    {
        const auto backing = store();
        AppSettings settings(*backing, environment());
        QSignalSpy reset(&settings, &AppSettings::settingsReset);
        QCoreApplication::processEvents();

        QCOMPARE(reset.count(), 0);
        QCOMPARE(settings.answerLanguage(), AppSettings::AnswerLanguage::Auto);
        QCOMPARE(settings.detail(), AppSettings::Detail::Balanced);
        QCOMPARE(settings.maxAnswerTokens(), 512);
        QCOMPARE(settings.temperature(), 0.2);
        QCOMPARE(settings.topP(), 0.9);
        QCOMPARE(settings.historyTurns(), 4);
        QCOMPARE(settings.modelPath(), default_model());
        QCOMPARE(settings.contextTokens(), 0);
        QCOMPARE(settings.cpuThreads(), 0);
        QCOMPARE(settings.detectedCores(), detected_cores);
        QCOMPARE(settings.maxCpuThreads(), max_threads);
        QVERIFY(!settings.pendingModelChange());
        QCOMPARE(AppSettings::contextTokenOptions(), (QList<int>{0, 4096}));
    }

    void valid_stored_values_are_loaded()
    {
        {
            const auto backing = store();
            backing->setValue(QStringLiteral("answer/language"), QStringLiteral("Ukrainian"));
            backing->setValue(QStringLiteral("answer/detail"), QStringLiteral("Detailed"));
            backing->setValue(QStringLiteral("answer/maxTokens"), 1024);
            backing->setValue(QStringLiteral("answer/temperature"), 0.0);
            backing->setValue(QStringLiteral("answer/topP"), 0.5);
            backing->setValue(QStringLiteral("answer/historyTurns"), 0);
            backing->setValue(QStringLiteral("model/path"), QStringLiteral("D:/models/other.gguf"));
            backing->setValue(QStringLiteral("model/contextTokens"), 4096);
            backing->setValue(QStringLiteral("model/cpuThreads"), max_threads);
        }
        const auto backing = store();
        AppSettings settings(*backing, environment());
        QSignalSpy reset(&settings, &AppSettings::settingsReset);
        QCoreApplication::processEvents();

        QCOMPARE(reset.count(), 0);
        QCOMPARE(settings.answerLanguage(), AppSettings::AnswerLanguage::Ukrainian);
        QCOMPARE(settings.detail(), AppSettings::Detail::Detailed);
        QCOMPARE(settings.maxAnswerTokens(), 1024);
        QCOMPARE(settings.temperature(), 0.0);
        QCOMPARE(settings.topP(), 0.5);
        QCOMPARE(settings.historyTurns(), 0);
        QCOMPARE(settings.modelPath(), QStringLiteral("D:/models/other.gguf"));
        QCOMPARE(settings.contextTokens(), 4096);
        QCOMPARE(settings.cpuThreads(), max_threads);
        QVERIFY(!settings.pendingModelChange()); // the stored model settings are the ones loaded at startup
    }

    // E13: every unreadable or out-of-range value falls back on its own, the store is repaired, and the UI gets
    // exactly one settingsReset however many values were bad.
    void garbage_and_out_of_range_values_fall_back_with_exactly_one_reset()
    {
        {
            const auto backing = store();
            backing->setValue(QStringLiteral("answer/language"), QStringLiteral("Klingon"));
            backing->setValue(QStringLiteral("answer/detail"), QStringLiteral("Brief")); // valid, kept
            backing->setValue(QStringLiteral("answer/maxTokens"), 5000);
            backing->setValue(QStringLiteral("answer/temperature"), QStringLiteral("hot"));
            backing->setValue(QStringLiteral("answer/topP"), 0.3);
            backing->setValue(QStringLiteral("answer/historyTurns"), -1);
            backing->setValue(QStringLiteral("model/path"), QString());
            backing->setValue(QStringLiteral("model/contextTokens"), 2048);
            backing->setValue(QStringLiteral("model/cpuThreads"), max_threads + 1); // within the cores, over the cap
        }
        const auto backing = store();
        AppSettings settings(*backing, environment());
        QSignalSpy reset(&settings, &AppSettings::settingsReset);
        QCoreApplication::processEvents();
        QCoreApplication::processEvents();

        QCOMPARE(reset.count(), 1);
        QCOMPARE(settings.answerLanguage(), AppSettings::AnswerLanguage::Auto);
        QCOMPARE(settings.detail(), AppSettings::Detail::Brief);
        QCOMPARE(settings.maxAnswerTokens(), 512);
        QCOMPARE(settings.temperature(), 0.2);
        QCOMPARE(settings.topP(), 0.9);
        QCOMPARE(settings.historyTurns(), 4);
        QCOMPARE(settings.modelPath(), default_model());
        QCOMPARE(settings.contextTokens(), 0);
        QCOMPARE(settings.cpuThreads(), 0);
        QVERIFY(!settings.pendingModelChange());

        // The repaired store loads cleanly: no second reset on the next start.
        const auto reread = store();
        AppSettings again(*reread, environment());
        QSignalSpy second(&again, &AppSettings::settingsReset);
        QCoreApplication::processEvents();
        QCOMPARE(second.count(), 0);
        QCOMPARE(again.maxAnswerTokens(), 512);
        QCOMPARE(again.detail(), AppSettings::Detail::Brief);
    }

    void non_finite_numbers_are_garbage()
    {
        {
            const auto backing = store();
            backing->setValue(QStringLiteral("answer/temperature"), QStringLiteral("nan"));
            backing->setValue(QStringLiteral("answer/topP"), QStringLiteral("inf"));
        }
        const auto backing = store();
        AppSettings settings(*backing, environment());
        QSignalSpy reset(&settings, &AppSettings::settingsReset);
        QCoreApplication::processEvents();
        QCOMPARE(reset.count(), 1);
        QCOMPARE(settings.temperature(), 0.2);
        QCOMPARE(settings.topP(), 0.9);
    }

    void setters_reject_invalid_values_and_persist_valid_ones()
    {
        {
            const auto backing = store();
            AppSettings settings(*backing, environment());
            QSignalSpy changed(&settings, &AppSettings::maxAnswerTokensChanged);

            settings.setMaxAnswerTokens(127);
            settings.setMaxAnswerTokens(1025);
            settings.setTemperature(1.5);
            settings.setTopP(0.49);
            settings.setHistoryTurns(5);
            settings.setContextTokens(2048);
            settings.setCpuThreads(detected_cores + 1);
            settings.setCpuThreads(max_threads + 1);
            settings.setCpuThreads(-1);
            settings.setModelPath(QString());
            QCOMPARE(changed.count(), 0);
            QCOMPARE(settings.maxAnswerTokens(), 512);
            QCOMPARE(settings.temperature(), 0.2);
            QCOMPARE(settings.topP(), 0.9);
            QCOMPARE(settings.historyTurns(), 4);
            QCOMPARE(settings.contextTokens(), 0);
            QCOMPARE(settings.cpuThreads(), 0);
            QCOMPARE(settings.modelPath(), default_model());

            settings.setMaxAnswerTokens(256);
            settings.setMaxAnswerTokens(256); // unchanged: no second signal
            QCOMPARE(changed.count(), 1);
            settings.setAnswerLanguage(AppSettings::AnswerLanguage::English);
            settings.setDetail(AppSettings::Detail::Brief);
            settings.setTemperature(1.0);
            settings.setTopP(0.5);
            settings.setHistoryTurns(0);
            settings.setCpuThreads(1);
        }
        const auto backing = store();
        AppSettings reloaded(*backing, environment());
        QCOMPARE(reloaded.maxAnswerTokens(), 256);
        QCOMPARE(reloaded.answerLanguage(), AppSettings::AnswerLanguage::English);
        QCOMPARE(reloaded.detail(), AppSettings::Detail::Brief);
        QCOMPARE(reloaded.temperature(), 1.0);
        QCOMPARE(reloaded.topP(), 0.5);
        QCOMPARE(reloaded.historyTurns(), 0);
        QCOMPARE(reloaded.cpuThreads(), 1);
    }

    void without_detected_cores_only_automatic_threads_are_valid()
    {
        const auto backing = store();
        backing->setValue(QStringLiteral("model/cpuThreads"), 4);
        AppSettings settings(*backing, {0, default_model()});
        QSignalSpy reset(&settings, &AppSettings::settingsReset);
        QCoreApplication::processEvents();
        QCOMPARE(reset.count(), 1);
        QCOMPARE(settings.cpuThreads(), 0);
        QCOMPARE(settings.maxCpuThreads(), 0);

        // Fewer cores than the cap: the cores bound the choice.
        const auto small = store();
        AppSettings two_cores(*small, {2, default_model()});
        QCOMPARE(two_cores.maxCpuThreads(), 2);
        two_cores.setCpuThreads(3);
        QCOMPARE(two_cores.cpuThreads(), 0);
        two_cores.setCpuThreads(2);
        QCOMPARE(two_cores.cpuThreads(), 2);
        settings.setCpuThreads(1);
        QCOMPARE(settings.cpuThreads(), 0);
    }

    // Model settings apply only through a reload: pendingModelChange compares them with the last applied ones.
    void model_changes_are_pending_until_applied()
    {
        const auto backing = store();
        AppSettings settings(*backing, environment());
        QSignalSpy pending(&settings, &AppSettings::pendingModelChangeChanged);

        settings.setAnswerLanguage(AppSettings::AnswerLanguage::English);
        settings.setMaxAnswerTokens(1024);
        QVERIFY(!settings.pendingModelChange()); // answer settings apply to the next request
        QCOMPARE(pending.count(), 0);

        settings.setModelPath(QStringLiteral("D:/models/other.gguf"));
        QVERIFY(settings.pendingModelChange());
        QCOMPARE(pending.count(), 1);
        settings.setModelPath(default_model());
        QVERIFY(!settings.pendingModelChange());
        QCOMPARE(pending.count(), 2);

        settings.setContextTokens(4096);
        settings.setCpuThreads(4);
        QVERIFY(settings.pendingModelChange());
        QCOMPARE(pending.count(), 3);

        const auto applied = settings.markModelApplied();
        QVERIFY(!settings.pendingModelChange());
        QCOMPARE(pending.count(), 4);
        QCOMPARE(applied.path, default_model());
        QCOMPARE(applied.context_tokens, 4096);
        QCOMPARE(applied.cpu_threads, 4);
        QCOMPARE(settings.modelSettings(), applied);
    }

    void reset_to_defaults_restores_and_persists_every_value()
    {
        const auto backing = store();
        AppSettings settings(*backing, environment());
        QSignalSpy reset(&settings, &AppSettings::settingsReset);
        settings.setAnswerLanguage(AppSettings::AnswerLanguage::Ukrainian);
        settings.setDetail(AppSettings::Detail::Detailed);
        settings.setMaxAnswerTokens(128);
        settings.setTemperature(0.7);
        settings.setTopP(0.6);
        settings.setHistoryTurns(1);
        settings.setModelPath(QStringLiteral("D:/models/other.gguf"));
        settings.setContextTokens(4096);
        settings.setCpuThreads(2);

        settings.resetToDefaults();
        QCoreApplication::processEvents();
        QCOMPARE(reset.count(), 0); // settingsReset reports an unreadable store, not a user action
        QCOMPARE(settings.answerLanguage(), AppSettings::AnswerLanguage::Auto);
        QCOMPARE(settings.detail(), AppSettings::Detail::Balanced);
        QCOMPARE(settings.maxAnswerTokens(), 512);
        QCOMPARE(settings.temperature(), 0.2);
        QCOMPARE(settings.topP(), 0.9);
        QCOMPARE(settings.historyTurns(), 4);
        QCOMPARE(settings.modelPath(), default_model());
        QCOMPARE(settings.contextTokens(), 0);
        QCOMPARE(settings.cpuThreads(), 0);
        QVERIFY(!settings.pendingModelChange());

        const auto reread = store();
        AppSettings reloaded(*reread, environment());
        QCOMPARE(reloaded.maxAnswerTokens(), 512);
        QCOMPARE(reloaded.modelPath(), default_model());
    }

    void answer_settings_map_to_the_answer_style_and_sampling()
    {
        const auto backing = store();
        AppSettings settings(*backing, environment());
        settings.setAnswerLanguage(AppSettings::AnswerLanguage::Ukrainian);
        settings.setDetail(AppSettings::Detail::Brief);
        settings.setMaxAnswerTokens(1024);
        settings.setTemperature(0.5);
        settings.setTopP(0.75);
        settings.setHistoryTurns(2);

        const auto answer = settings.answerSettings();
        QVERIFY(answer.style.language == assistant::AnswerLanguage::Ukrainian);
        QVERIFY(answer.style.detail == assistant::Detail::Brief);
        QCOMPARE(answer.sampling.max_tokens, 1024U);
        QCOMPARE(answer.sampling.temperature, 0.5F);
        QCOMPARE(answer.sampling.top_p, 0.75F);
        QVERIFY(answer.sampling.stop_sequences == assistant::llama3_stop_sequences());
        QCOMPARE(answer.history_turns, std::size_t{2});

        settings.setAnswerLanguage(AppSettings::AnswerLanguage::English);
        settings.setDetail(AppSettings::Detail::Detailed);
        QVERIFY(settings.answerSettings().style.language == assistant::AnswerLanguage::English);
        QVERIFY(settings.answerSettings().style.detail == assistant::Detail::Detailed);
        settings.setAnswerLanguage(AppSettings::AnswerLanguage::Auto);
        settings.setDetail(AppSettings::Detail::Balanced);
        QVERIFY(settings.answerSettings().style.language == assistant::AnswerLanguage::Auto);
        QVERIFY(settings.answerSettings().style.detail == assistant::Detail::Balanced);
    }

    // E14: the file check before a model change. The GGUF architecture check comes with the model preflight.
    void validate_model_file_reports_an_inline_error()
    {
        const auto backing = store();
        AppSettings settings(*backing, environment());
        const auto check = [&settings](const QString& path)
        {
            const auto result = settings.validateModelFile(path);
            return std::pair{result.value(QStringLiteral("ok")).toBool(),
                             result.value(QStringLiteral("error")).toString()};
        };

        QCOMPARE(check(QString()), (std::pair{false, QStringLiteral("Choose a model file")}));
        QCOMPARE(check(m_dir.filePath(QStringLiteral("missing.gguf"))),
                 (std::pair{false, QStringLiteral("File not found")}));
        QCOMPARE(check(m_dir.path()), (std::pair{false, QStringLiteral("Not a file")}));
        // A network share, as the picker's URL becomes a path: the model loader refuses UNC paths, so the check does
        // too, before it touches the share.
        const auto network = std::pair{false, QStringLiteral("Network paths are not supported. Copy the model to a "
                                                             "local drive.")};
        QCOMPARE(check(settings.localPath(QUrl(QStringLiteral("file://server/share/m.gguf")))), network);
        QCOMPARE(check(QStringLiteral("\\\\server\\share\\m.gguf")), network);

        const auto text = m_dir.filePath(QStringLiteral("notes.gguf"));
        write_file(text, "not a model");
        QCOMPARE(check(text), (std::pair{false, QStringLiteral("Not a .gguf file")}));
        const auto tiny = m_dir.filePath(QStringLiteral("tiny.gguf"));
        write_file(tiny, "GG");
        QCOMPARE(check(tiny), (std::pair{false, QStringLiteral("Not a .gguf file")}));

        const auto model = m_dir.filePath(QStringLiteral("model.bin")); // the magic decides, not the extension
        write_file(model, QByteArray("GGUF\x03\x00\x00\x00", 8));
        QCOMPARE(check(model), (std::pair{true, QString()}));
    }
};
} // namespace

QTEST_GUILESS_MAIN(AppSettingsTests)
#include "AppSettingsTests.moc"
