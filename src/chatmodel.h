#pragma once

#include <QAbstractListModel>
#include <QDateTime>
#include <QHash>
#include <QSet>
#include <QTimer>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

// The conversation as a flat list of items: user and agent messages, thoughts,
// tool calls, permission requests and notices. Rows are only ever appended
// (or all cleared), so row indices are stable for the lifetime of a session.
class ChatModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT
    QML_UNCREATABLE("ChatModel is owned by AgentSession")

    Q_PROPERTY(int count READ count NOTIFY countChanged)

public:
    enum Roles {
        KindRole = Qt::UserRole + 1,
        TextRole,
        ImagesRole,
        AttachmentsRole,
        ToolCallIdRole,
        ToolKindRole,
        ToolStatusRole,
        TitleRole,
        LocationsRole,
        ContentRole,
        RawInputRole,
        RawOutputRole,
        RequestKeyRole,
        OptionsRole,
        ResolvedRole,
        OutcomeRole,
        OutcomeKindRole,
        SeverityRole,
        AddedRole,
        RemovedRole,
        TimestampRole,
        StartedAtRole, // tool calls: ms since epoch, 0 when unknown (e.g. replayed)
        FinishedAtRole,
        RemoteRole, // user rows: typed elsewhere (the Claude app over Remote Control)
        SteeredRole, // user rows: sent while the agent worked, into its turn
        MessageIdRole,
    };
    Q_ENUM(Roles)

    explicit ChatModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;
    int count() const
    {
        return int(m_items.size());
    }

    void clear();
    // `steered`: sent while the agent worked, into its turn. `messageId`
    // finds it again.
    void appendUser(const QString &text, const QVariantList &attachments, bool steered = false, const QString &messageId = {});
    // The user row with this messageId was sent into the agent's turn (a
    // device's, whose blocks came one by one), or it is taken out of the
    // chat (the agent couldn't take it: it waits for the turn to end).
    void markSteered(const QString &messageId);
    // What came of a message from the app (the code map's answer to a
    // search: "followed,searchAgrees"), shown on its folded line.
    void setUserOutcome(const QString &messageId, const QString &outcome);
    void removeUser(const QString &messageId);
    // The last row, a user's message from a replay, was sent into a turn.
    void markLastSteered();
    // Streaming text for "agent" or "thought" items; merges into the last item of the same kind.
    // `remote`: a message typed elsewhere (the Claude app over Remote
    // Control). A user row takes only chunks of its own message (`messageId`).
    void appendStreamText(const QString &kind, const QString &text, bool remote = false, const QString &messageId = {});
    void appendAgentImage(const QString &url);
    // A picture in the user's message (from a phone, or a replay): an
    // attachment of that message, as the window's own attachments show.
    void appendUserImage(const QString &path, bool remote = false, const QString &messageId = QString());
    // `action`: what a link under it does, "new-chat" (starts one) or none.
    void appendNotice(const QString &severity, const QString &text, const QString &action = {});
    // What blast_radius found after a turn (src/agentblast.cpp), as a card:
    // `text` is the report, `findings` one map each (path, rel, line, name,
    // reason, how, key, notAProblem), `told` whether the agent was told, or
    // why not ("told", "me", "once", "known").
    void appendBlast(const QString &text, const QVariantList &findings, const QString &told);
    // The user marked a finding (by its key) as not a problem, or took that back.
    void markBlast(const QString &key, bool notAProblem);
    // The agent's suggested switch of model and effort (src/agentswitch.cpp):
    // `details` holds model, effort, current, why and tokens; `state` is
    // ask, compacting, waiting, switching, done, kept, replaced or failed.
    void appendSwitch(const QString &key, const QString &agent, const QVariantMap &details);
    void setSwitchState(const QString &key, const QString &state, const QString &outcome);

    // A run of the project's tests (src/agenttests.cpp), as a card found again
    // by its key: `details` holds its state and counts, and once it has ended
    // the lists of tests, `text` (what the agent was told) among them.
    void appendTests(const QString &key, const QVariantMap &details);
    void updateTests(const QString &key, const QVariantMap &details);

    // `patch` keys: title, toolKind, toolStatus, content, locations, rawInput, rawOutput, added, removed,
    // startedAt, finishedAt.
    void upsertTool(const QString &toolCallId, const QVariantMap &patch);
    bool hasTool(const QString &toolCallId) const;
    QString toolTitle(const QString &toolCallId) const;
    QString toolKind(const QString &toolCallId) const;
    QVariantList toolContent(const QString &toolCallId) const;

    void addPermission(const QString &requestKey,
                       const QString &toolCallId,
                       const QString &title,
                       const QString &toolKind,
                       const QVariantList &content,
                       const QString &rawInput,
                       const QVariantList &options);
    // Returns the chosen option's display name.
    QString resolvePermission(const QString &requestKey, const QString &optionId);
    void resolvePermissionWithText(const QString &requestKey, const QString &outcome);

    void updateTerminal(const QString &terminalId, const QString &output, int exitCode, bool exited);
    // Emit pending (coalesced) row updates now.
    void flushPending()
    {
        m_flushTimer.stop();
        flush();
    }

    Q_INVOKABLE QString textAt(int row) const;
    Q_INVOKABLE QString transcript() const;

Q_SIGNALS:
    void countChanged();

private:
    struct Item {
        QString kind;
        QString text;
        QVariantList images;
        QVariantList attachments;
        QString toolCallId;
        QString toolKind;
        QString toolStatus;
        QString title;
        QVariantList locations;
        QVariantList content;
        QString rawInput;
        QString rawOutput;
        QString requestKey;
        QVariantList options;
        bool resolved = false;
        QString outcome;
        QString outcomeKind;
        QString severity;
        int added = 0;
        int removed = 0;
        QDateTime timestamp;
        qint64 startedAt = 0;
        qint64 finishedAt = 0;
        bool remote = false;
        bool steered = false;
        QString messageId;
    };

    void append(Item item);
    void markDirty(int row);
    void flush();
    int findPermission(const QString &requestKey) const;

    QList<Item> m_items;
    QHash<QString, int> m_toolRows;
    QSet<int> m_dirty;
    QTimer m_flushTimer;
};
