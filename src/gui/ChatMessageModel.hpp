#pragma once

#include <QAbstractListModel>
#include <QHash>
#include <QString>
#include <QVariant>

#include <optional>
#include <vector>

namespace f1_pulse::gui
{
/// The chat's messages for QML (TASK-008 K6): the user's questions and the assistant's answers, in order.
/// Lives on the GUI thread; only ChatBridge changes it. Not final: the QML registration of its enums
/// (QmlTypes.hpp) instantiates a wrapper type that derives from it, even though QML cannot create one.
class ChatMessageModel : public QAbstractListModel
{
    Q_OBJECT

  public:
    enum class Role
    {
        User,
        Assistant,
    };
    Q_ENUM(Role)

    /// An answer that ended without usable text, shown as an inline card.
    enum class ErrorKind
    {
        None,
        Overflow,         // the prompt does not fit the context (E9)
        GenerationFailed, // the engine reported an error (E10)
        Empty,            // the model answered nothing (E12)
    };
    Q_ENUM(ErrorKind)

    enum Roles
    {
        RoleRole = Qt::UserRole + 1, // Role
        TextRole,                    // string
        StreamingRole,               // bool: the answer is still arriving
        StoppedRole,                 // bool: the user stopped it; the partial text is kept
        DurationRole,                // seconds as a number, or null until the answer ends
        ErrorKindRole,               // ErrorKind
        ErrorDetailRole,             // string: the engine's message for GenerationFailed
    };

    explicit ChatMessageModel(QObject* parent = nullptr);

    auto rowCount(const QModelIndex& parent = {}) const -> int override;
    auto data(const QModelIndex& index, int role) const -> QVariant override;
    auto roleNames() const -> QHash<int, QByteArray> override;

    void appendUser(const QString& text);
    /// Appends an empty, streaming assistant message and returns its row.
    auto appendAssistant() -> int;
    void appendText(int row, const QString& text);
    /// Ends a streaming answer: not streaming any more, with its duration.
    void finish(int row, double seconds, bool stopped = false);
    /// Ends an answer as an inline error card; its text is cleared.
    void fail(int row, ErrorKind kind, const QString& detail = {});
    /// Turns an error card back into an empty streaming answer (retry).
    void restart(int row);
    /// The last row's error kind; None when the model is empty or the last row is fine.
    auto lastErrorKind() const -> ErrorKind;
    void clear();

  private:
    struct Message
    {
        Role role{Role::User};
        QString text;
        bool streaming{false};
        bool stopped{false};
        std::optional<double> duration;
        ErrorKind error{ErrorKind::None};
        QString error_detail;
    };

    void changed(int row, const QList<int>& roles);

    std::vector<Message> m_messages;
};
} // namespace f1_pulse::gui
