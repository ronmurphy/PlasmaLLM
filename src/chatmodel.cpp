#include "chatmodel.h"

#include <QFileInfo>

#include <QVariantMap>

using namespace Qt::StringLiterals;

ChatModel::ChatModel(QObject *parent)
    : QAbstractListModel(parent)
{
    // Streaming chunks arrive many times per second; coalesce repaints.
    m_flushTimer.setSingleShot(true);
    m_flushTimer.setInterval(40);
    connect(&m_flushTimer, &QTimer::timeout, this, &ChatModel::flush);
}

int ChatModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_items.size());
}

QVariant ChatModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_items.size()) {
        return {};
    }
    const Item &item = m_items.at(index.row());
    switch (role) {
    case KindRole:
        return item.kind;
    case Qt::DisplayRole:
    case TextRole:
        return item.text;
    case ImagesRole:
        return item.images;
    case AttachmentsRole:
        return item.attachments;
    case ToolCallIdRole:
        return item.toolCallId;
    case ToolKindRole:
        return item.toolKind;
    case ToolStatusRole:
        return item.toolStatus;
    case TitleRole:
        return item.title;
    case LocationsRole:
        return item.locations;
    case ContentRole:
        return item.content;
    case RawInputRole:
        return item.rawInput;
    case RawOutputRole:
        return item.rawOutput;
    case RequestKeyRole:
        return item.requestKey;
    case OptionsRole:
        return item.options;
    case ResolvedRole:
        return item.resolved;
    case OutcomeRole:
        return item.outcome;
    case OutcomeKindRole:
        return item.outcomeKind;
    case SeverityRole:
        return item.severity;
    case AddedRole:
        return item.added;
    case RemovedRole:
        return item.removed;
    case TimestampRole:
        return item.timestamp;
    case StartedAtRole:
        return item.startedAt;
    case FinishedAtRole:
        return item.finishedAt;
    case RemoteRole:
        return item.remote;
    case SteeredRole:
        return item.steered;
    case MessageIdRole:
        return item.messageId;
    }
    return {};
}

QHash<int, QByteArray> ChatModel::roleNames() const
{
    return {
        {KindRole, "kind"},
        {TextRole, "text"},
        {ImagesRole, "images"},
        {AttachmentsRole, "attachments"},
        {ToolCallIdRole, "toolCallId"},
        {ToolKindRole, "toolKind"},
        {ToolStatusRole, "toolStatus"},
        {TitleRole, "title"},
        {LocationsRole, "locations"},
        {ContentRole, "content"},
        {RawInputRole, "rawInput"},
        {RawOutputRole, "rawOutput"},
        {RequestKeyRole, "requestKey"},
        {OptionsRole, "options"},
        {ResolvedRole, "resolved"},
        {OutcomeRole, "outcome"},
        {OutcomeKindRole, "outcomeKind"},
        {SeverityRole, "severity"},
        {AddedRole, "added"},
        {RemovedRole, "removed"},
        {TimestampRole, "timestamp"},
        {StartedAtRole, "startedAt"},
        {FinishedAtRole, "finishedAt"},
        {RemoteRole, "remote"},
        {SteeredRole, "steered"},
        {MessageIdRole, "messageId"},
    };
}

void ChatModel::clear()
{
    m_flushTimer.stop();
    m_dirty.clear();
    beginResetModel();
    m_items.clear();
    m_toolRows.clear();
    endResetModel();
    Q_EMIT countChanged();
}

void ChatModel::append(Item item)
{
    item.timestamp = QDateTime::currentDateTime();
    const int row = int(m_items.size());
    beginInsertRows(QModelIndex(), row, row);
    if (!item.toolCallId.isEmpty() && item.kind == u"tool"_s) {
        m_toolRows.insert(item.toolCallId, row);
    }
    m_items.append(std::move(item));
    endInsertRows();
    Q_EMIT countChanged();
}

void ChatModel::markDirty(int row)
{
    m_dirty.insert(row);
    if (!m_flushTimer.isActive()) {
        m_flushTimer.start();
    }
}

void ChatModel::flush()
{
    const auto rows = std::exchange(m_dirty, {});
    for (int row : rows) {
        if (row >= 0 && row < m_items.size()) {
            const QModelIndex idx = index(row);
            Q_EMIT dataChanged(idx, idx);
        }
    }
}

void ChatModel::appendUser(const QString &text, const QVariantList &attachments, bool steered, const QString &messageId)
{
    Item item;
    item.kind = u"user"_s;
    item.text = text;
    item.attachments = attachments;
    item.steered = steered;
    item.messageId = messageId;
    append(std::move(item));
}

void ChatModel::markSteered(const QString &messageId)
{
    for (qsizetype row = m_items.size() - 1; row >= 0 && !messageId.isEmpty(); --row) {
        Item &item = m_items[row];
        if (item.kind == u"user"_s && item.messageId == messageId) {
            item.steered = true;
            markDirty(int(row));
            return;
        }
    }
}

void ChatModel::setUserOutcome(const QString &messageId, const QString &outcome)
{
    for (qsizetype row = m_items.size() - 1; row >= 0 && !messageId.isEmpty(); --row) {
        Item &item = m_items[row];
        if (item.kind == u"user"_s && item.messageId == messageId) {
            if (item.outcome != outcome) {
                item.outcome = outcome;
                markDirty(int(row));
            }
            return;
        }
    }
}

void ChatModel::removeUser(const QString &messageId)
{
    for (qsizetype row = m_items.size() - 1; row >= 0 && !messageId.isEmpty(); --row) {
        if (m_items.at(row).kind == u"user"_s && m_items.at(row).messageId == messageId) {
            flushPending(); // row numbers waiting to be updated move up
            beginRemoveRows(QModelIndex(), int(row), int(row));
            m_items.removeAt(row);
            endRemoveRows();
            m_toolRows.clear();
            for (qsizetype i = 0; i < m_items.size(); ++i) {
                if (m_items.at(i).kind == u"tool"_s && !m_items.at(i).toolCallId.isEmpty()) {
                    m_toolRows.insert(m_items.at(i).toolCallId, int(i));
                }
            }
            Q_EMIT countChanged();
            return;
        }
    }
}

void ChatModel::markLastSteered()
{
    if (!m_items.isEmpty() && m_items.constLast().kind == u"user"_s) {
        m_items.last().steered = true;
        markDirty(int(m_items.size()) - 1);
    }
}

void ChatModel::appendStreamText(const QString &kind, const QString &text, bool remote, const QString &messageId)
{
    if (text.isEmpty()) {
        return;
    }
    // Chunks of one message go into one row. A message from elsewhere gets
    // its own row, also right after another message.
    if (!m_items.isEmpty() && m_items.constLast().kind == kind && m_items.constLast().remote == remote
        && (messageId.isEmpty() || m_items.constLast().messageId == messageId)
        && (!m_items.constLast().steered || (!messageId.isEmpty() && m_items.constLast().messageId == messageId))) {
        const int row = int(m_items.size()) - 1;
        m_items[row].text += text;
        markDirty(row);
        return;
    }
    Item item;
    item.kind = kind;
    item.text = text;
    item.remote = remote;
    item.messageId = messageId;
    append(std::move(item));
}

void ChatModel::appendAgentImage(const QString &url)
{
    if (!m_items.isEmpty() && m_items.constLast().kind == u"agent"_s) {
        const int row = int(m_items.size()) - 1;
        m_items[row].images.append(url);
        markDirty(row);
        return;
    }
    Item item;
    item.kind = u"agent"_s;
    item.images.append(url);
    append(std::move(item));
}

void ChatModel::appendUserImage(const QString &path, bool remote, const QString &messageId)
{
    const QVariantMap attachment{
        {u"name"_s, QFileInfo(path).fileName()},
        {u"path"_s, path},
        {u"isImage"_s, true},
        {u"isDir"_s, false},
    };
    // Into the message its text went to (the same test as appendStreamText).
    if (!m_items.isEmpty() && m_items.constLast().kind == u"user"_s && m_items.constLast().remote == remote
        && (messageId.isEmpty() || m_items.constLast().messageId == messageId)
        && (!m_items.constLast().steered || (!messageId.isEmpty() && m_items.constLast().messageId == messageId))) {
        const int row = int(m_items.size()) - 1;
        m_items[row].attachments.append(attachment);
        markDirty(row);
        return;
    }
    Item item;
    item.kind = u"user"_s;
    item.attachments.append(attachment);
    item.remote = remote;
    item.messageId = messageId;
    append(std::move(item));
}

void ChatModel::appendNotice(const QString &severity, const QString &text, const QString &action)
{
    Item item;
    item.kind = u"notice"_s;
    item.severity = severity;
    item.text = text;
    item.outcome = action;
    append(std::move(item));
}

void ChatModel::appendBlast(const QString &text, const QVariantList &findings, const QString &told)
{
    Item item;
    item.kind = u"blast"_s;
    item.text = text;
    item.content = findings;
    item.outcome = told;
    append(std::move(item));
}

void ChatModel::markBlast(const QString &key, bool notAProblem)
{
    for (int row = 0; row < m_items.size(); ++row) {
        Item &item = m_items[row];
        if (item.kind != u"blast"_s) {
            continue;
        }
        bool changed = false;
        for (QVariant &finding : item.content) {
            QVariantMap map = finding.toMap();
            if (map.value(u"key"_s).toString() == key && map.value(u"notAProblem"_s).toBool() != notAProblem) {
                map.insert(u"notAProblem"_s, notAProblem);
                finding = map;
                changed = true;
            }
        }
        if (changed) {
            markDirty(row);
        }
    }
}

void ChatModel::appendSwitch(const QString &key, const QString &agent, const QVariantMap &details)
{
    Item item;
    item.kind = u"switch"_s;
    item.requestKey = key;
    item.title = agent;
    item.text = details.value(u"why"_s).toString();
    item.content = QVariantList{details};
    item.severity = u"ask"_s;
    append(std::move(item));
}

void ChatModel::setSwitchState(const QString &key, const QString &state, const QString &outcome)
{
    for (int row = int(m_items.size()) - 1; row >= 0; --row) {
        Item &item = m_items[row];
        if (item.kind == u"switch"_s && item.requestKey == key) {
            item.severity = state;
            item.outcome = outcome;
            item.resolved = state == u"done"_s || state == u"kept"_s || state == u"replaced"_s || state == u"failed"_s;
            markDirty(row);
            return;
        }
    }
}

void ChatModel::appendTests(const QString &key, const QVariantMap &details)
{
    Item item;
    item.kind = u"tests"_s;
    item.requestKey = key;
    item.content = QVariantList{details};
    append(std::move(item));
}

void ChatModel::updateTests(const QString &key, const QVariantMap &details)
{
    for (int row = int(m_items.size()) - 1; row >= 0; --row) {
        Item &item = m_items[row];
        if (item.kind == u"tests"_s && item.requestKey == key) {
            item.content = QVariantList{details};
            item.text = details.value(u"text"_s).toString();
            item.outcome = details.value(u"state"_s).toString();
            markDirty(row);
            return;
        }
    }
}

void ChatModel::upsertTool(const QString &toolCallId, const QVariantMap &patch)
{
    int row = m_toolRows.value(toolCallId, -1);
    if (row < 0) {
        Item item;
        item.kind = u"tool"_s;
        item.toolCallId = toolCallId;
        item.toolStatus = u"pending"_s;
        item.toolKind = u"other"_s;
        append(std::move(item));
        row = int(m_items.size()) - 1;
    }
    Item &item = m_items[row];
    for (auto it = patch.cbegin(); it != patch.cend(); ++it) {
        const QString &key = it.key();
        const QVariant &value = it.value();
        if (key == u"title"_s) {
            item.title = value.toString();
        } else if (key == u"toolKind"_s) {
            item.toolKind = value.toString();
        } else if (key == u"toolStatus"_s) {
            item.toolStatus = value.toString();
        } else if (key == u"content"_s) {
            item.content = value.toList();
        } else if (key == u"locations"_s) {
            item.locations = value.toList();
        } else if (key == u"rawInput"_s) {
            item.rawInput = value.toString();
        } else if (key == u"rawOutput"_s) {
            item.rawOutput = value.toString();
        } else if (key == u"added"_s) {
            item.added = value.toInt();
        } else if (key == u"removed"_s) {
            item.removed = value.toInt();
        } else if (key == u"startedAt"_s) {
            item.startedAt = value.toLongLong();
        } else if (key == u"finishedAt"_s) {
            item.finishedAt = value.toLongLong();
        }
    }
    markDirty(row);
}

bool ChatModel::hasTool(const QString &toolCallId) const
{
    return m_toolRows.contains(toolCallId);
}

QString ChatModel::toolTitle(const QString &toolCallId) const
{
    const int row = m_toolRows.value(toolCallId, -1);
    return row >= 0 ? m_items.at(row).title : QString();
}

QString ChatModel::toolKind(const QString &toolCallId) const
{
    const int row = m_toolRows.value(toolCallId, -1);
    return row >= 0 ? m_items.at(row).toolKind : QString();
}

QVariantList ChatModel::toolContent(const QString &toolCallId) const
{
    const int row = m_toolRows.value(toolCallId, -1);
    return row >= 0 ? m_items.at(row).content : QVariantList();
}

void ChatModel::addPermission(const QString &requestKey,
                              const QString &toolCallId,
                              const QString &title,
                              const QString &toolKind,
                              const QVariantList &content,
                              const QString &rawInput,
                              const QVariantList &options)
{
    Item item;
    item.kind = u"permission"_s;
    item.requestKey = requestKey;
    item.toolCallId = toolCallId;
    item.title = title;
    item.toolKind = toolKind;
    item.content = content;
    item.rawInput = rawInput;
    item.options = options;
    append(std::move(item));
}

int ChatModel::findPermission(const QString &requestKey) const
{
    for (int row = int(m_items.size()) - 1; row >= 0; --row) {
        const Item &item = m_items.at(row);
        if (item.kind == u"permission"_s && item.requestKey == requestKey) {
            return row;
        }
    }
    return -1;
}

QString ChatModel::resolvePermission(const QString &requestKey, const QString &optionId)
{
    const int row = findPermission(requestKey);
    if (row < 0) {
        return {};
    }
    Item &item = m_items[row];
    QString name = optionId;
    QString kind;
    for (const QVariant &v : std::as_const(item.options)) {
        const QVariantMap option = v.toMap();
        if (option.value(u"optionId"_s).toString() == optionId) {
            name = option.value(u"name"_s).toString();
            kind = option.value(u"kind"_s).toString();
            break;
        }
    }
    item.resolved = true;
    item.outcome = name;
    item.outcomeKind = kind;
    markDirty(row);
    return name;
}

void ChatModel::resolvePermissionWithText(const QString &requestKey, const QString &outcome)
{
    const int row = findPermission(requestKey);
    if (row < 0) {
        return;
    }
    Item &item = m_items[row];
    item.resolved = true;
    item.outcome = outcome;
    item.outcomeKind = u"cancelled"_s;
    markDirty(row);
}

void ChatModel::updateTerminal(const QString &terminalId, const QString &output, int exitCode, bool exited)
{
    for (int row = int(m_items.size()) - 1; row >= 0; --row) {
        Item &item = m_items[row];
        if (item.kind != u"tool"_s && item.kind != u"permission"_s) {
            continue;
        }
        bool changed = false;
        for (QVariant &entry : item.content) {
            QVariantMap map = entry.toMap();
            if (map.value(u"type"_s).toString() == u"terminal"_s && map.value(u"terminalId"_s).toString() == terminalId) {
                map.insert(u"output"_s, output);
                map.insert(u"exitCode"_s, exitCode);
                map.insert(u"exited"_s, exited);
                entry = map;
                changed = true;
            }
        }
        if (changed) {
            markDirty(row);
        }
    }
}

QString ChatModel::textAt(int row) const
{
    if (row < 0 || row >= m_items.size()) {
        return {};
    }
    return m_items.at(row).text;
}

QString ChatModel::transcript() const
{
    QStringList parts;
    for (const Item &item : m_items) {
        if (item.kind == u"user"_s) {
            QStringList attached;
            for (const QVariant &attachment : item.attachments) {
                attached << attachment.toMap().value(u"name"_s).toString();
            }
            parts << (item.remote    ? u"## You (remote message)\n\n"_s
                      : item.steered ? u"## You (while it worked)\n\n"_s
                                     : u"## You\n\n"_s)
                    + item.text
                    + (attached.isEmpty() ? QString() : QString((item.text.isEmpty() ? u""_s : u"\n\n"_s) + u"Attached: "_s + attached.join(u", "_s)));
        } else if (item.kind == u"agent"_s) {
            parts << u"## Agent\n\n"_s + item.text;
        } else if (item.kind == u"tool"_s) {
            parts << u"> Tool (%1, %2): %3"_s.arg(item.toolKind, item.toolStatus, item.title);
        } else if (item.kind == u"permission"_s) {
            parts << u"> Permission: %1 -> %2"_s.arg(item.title, item.resolved ? item.outcome : u"pending"_s);
        } else if (item.kind == u"notice"_s) {
            parts << u"> %1: %2"_s.arg(item.severity, item.text);
        } else if (item.kind == u"blast"_s) {
            QStringList marked;
            for (const QVariant &finding : item.content) {
                if (finding.toMap().value(u"notAProblem"_s).toBool()) {
                    marked << finding.toMap().value(u"rel"_s).toString() + u" > "_s + finding.toMap().value(u"name"_s).toString();
                }
            }
            parts << u"> blast (%1): %2"_s.arg(item.outcome, item.text)
                    + (marked.isEmpty() ? QString() : QString(u"\nNot a problem: "_s + marked.join(u", "_s)));
        } else if (item.kind == u"tests"_s) {
            parts << u"> tests (%1): %2"_s.arg(item.outcome, item.text);
        } else if (item.kind == u"switch"_s) {
            const QVariantMap details = item.content.value(0).toMap();
            parts << u"> switch (%1): %2 suggests %3 (now %4): %5%6"_s.arg(item.severity,
                                                                         item.title,
                                                                         details.value(u"target"_s).toString(),
                                                                         details.value(u"current"_s).toString(),
                                                                         item.text,
                                                                         item.outcome.isEmpty() ? QString() : QString(u" -> "_s + item.outcome));
        }
    }
    return parts.join(u"\n\n"_s);
}
