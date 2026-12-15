#include "gui/ChatMessageModel.hpp"

namespace f1_pulse::gui
{
ChatMessageModel::ChatMessageModel(QObject* parent) : QAbstractListModel(parent)
{
}

auto ChatMessageModel::rowCount(const QModelIndex& parent) const -> int
{
    return parent.isValid() ? 0 : static_cast<int>(m_messages.size());
}

auto ChatMessageModel::data(const QModelIndex& index, int role) const -> QVariant
{
    if (!index.isValid() || index.row() < 0 || index.row() >= rowCount())
    {
        return {};
    }
    const auto& message = m_messages[static_cast<std::size_t>(index.row())];
    switch (role)
    {
    case RoleRole:
        return QVariant::fromValue(message.role);
    case TextRole:
        return message.text;
    case StreamingRole:
        return message.streaming;
    case StoppedRole:
        return message.stopped;
    case DurationRole:
        return message.duration ? QVariant(*message.duration) : QVariant();
    case ErrorKindRole:
        return QVariant::fromValue(message.error);
    case ErrorDetailRole:
        return message.error_detail;
    default:
        return {};
    }
}

auto ChatMessageModel::roleNames() const -> QHash<int, QByteArray>
{
    return {{RoleRole, "role"},
            {TextRole, "text"},
            {StreamingRole, "streaming"},
            {StoppedRole, "stopped"},
            {DurationRole, "duration"},
            {ErrorKindRole, "errorKind"},
            {ErrorDetailRole, "errorDetail"}};
}

void ChatMessageModel::appendUser(const QString& text)
{
    const auto row = rowCount();
    beginInsertRows({}, row, row);
    m_messages.push_back({Role::User, text, false, false, std::nullopt, ErrorKind::None, {}});
    endInsertRows();
}

auto ChatMessageModel::appendAssistant() -> int
{
    const auto row = rowCount();
    beginInsertRows({}, row, row);
    m_messages.push_back({Role::Assistant, {}, true, false, std::nullopt, ErrorKind::None, {}});
    endInsertRows();
    return row;
}

void ChatMessageModel::appendText(int row, const QString& text)
{
    if (row < 0 || row >= rowCount() || text.isEmpty())
    {
        return;
    }
    m_messages[static_cast<std::size_t>(row)].text += text;
    changed(row, {TextRole});
}

void ChatMessageModel::finish(int row, double seconds, bool stopped)
{
    if (row < 0 || row >= rowCount())
    {
        return;
    }
    auto& message = m_messages[static_cast<std::size_t>(row)];
    message.streaming = false;
    message.stopped = stopped;
    message.duration = seconds;
    changed(row, {StreamingRole, StoppedRole, DurationRole});
}

void ChatMessageModel::fail(int row, ErrorKind kind, const QString& detail)
{
    if (row < 0 || row >= rowCount())
    {
        return;
    }
    auto& message = m_messages[static_cast<std::size_t>(row)];
    message.text.clear();
    message.streaming = false;
    message.stopped = false;
    message.duration.reset();
    message.error = kind;
    message.error_detail = detail;
    changed(row, {TextRole, StreamingRole, StoppedRole, DurationRole, ErrorKindRole, ErrorDetailRole});
}

void ChatMessageModel::restart(int row)
{
    if (row < 0 || row >= rowCount())
    {
        return;
    }
    auto& message = m_messages[static_cast<std::size_t>(row)];
    message = {Role::Assistant, {}, true, false, std::nullopt, ErrorKind::None, {}};
    changed(row, {TextRole, StreamingRole, StoppedRole, DurationRole, ErrorKindRole, ErrorDetailRole});
}

auto ChatMessageModel::lastErrorKind() const -> ErrorKind
{
    return m_messages.empty() ? ErrorKind::None : m_messages.back().error;
}

void ChatMessageModel::clear()
{
    if (m_messages.empty())
    {
        return;
    }
    beginResetModel();
    m_messages.clear();
    endResetModel();
}

void ChatMessageModel::changed(int row, const QList<int>& roles)
{
    const auto at = index(row);
    emit dataChanged(at, at, roles);
}
} // namespace f1_pulse::gui
