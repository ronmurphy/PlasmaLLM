#pragma once

#include <QDateTime>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QStringList>
#include <QtQml/qqmlregistration.h>

class AgentSession;

// Notes between the agents in the window's tabs (each tab's AgentSession
// joins through its noteBoard property; see AgentSession's note_send and
// notes_read tools). An agent is addressed by its tab's name: the project
// folder's name, with " 2", " 3"… for more tabs on folders of that name, so
// it stays the same across restarts. Notes are kept in a file until they
// are old, so one sent just before a restart still arrives.
//
// The board also carries the user's message to every tab (/all in the
// message box) or to the tabs it names (/msg) to the tabs that were working
// when it was sent: that one is the user's own message, never a note.
class NoteBoard : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    // A note to an idle agent starts a turn for it, marked as sent
    // automatically. Off: it waits until the agent reads its notes, waits
    // for them with wake_me, or the user writes to it.
    Q_PROPERTY(bool startTurns READ startTurns WRITE setStartTurns NOTIFY startTurnsChanged)
    // The file the notes are kept in; by default in the app's data folder.
    Q_PROPERTY(QString storePath READ storePath WRITE setStorePath NOTIFY storePathChanged)

public:
    struct Note {
        QString id;
        QString from; // the sender's name then
        QString to; // the recipient's name
        QString text;
        QDateTime sentAt;
        bool delivered = false;
        bool toAll = false; // one of a note to every other agent
        bool fromUser = false; // the user's message to tabs (/all, /msg), not a note
        QStringList attachments; // the user's message's
        QStringList toTabs; // the tabs the user's message named (/msg); empty: every tab (/all)
    };

    // note_send's name for every other agent.
    static constexpr QLatin1StringView AllAgents{"all"};

    explicit NoteBoard(QObject *parent = nullptr);

    bool startTurns() const
    {
        return m_startTurns;
    }
    void setStartTurns(bool start);
    QString storePath() const;
    void setStorePath(const QString &path);

    void join(AgentSession *agent);
    void leave(AgentSession *agent);
    // The agents in the window's tabs, in the tabs' order of opening.
    QList<AgentSession *> agents() const;
    QString nameOf(const AgentSession *agent) const;
    AgentSession *agentNamed(const QString &name) const;

    // Leaves a note for `to` (a name, any case, or "all" for every other
    // agent). Empty when sent, else why not, for the sender. `toNames` gets
    // the recipients' names as the board spells them.
    QString send(AgentSession *from, const QString &to, const QString &text, QStringList *toNames = nullptr);
    // Keeps the user's message to every tab (or to the tabs `toTabs` names)
    // for `to`, which is working: it gets it when its turn ends.
    void keepFromUser(const AgentSession *to, const QString &text, const QStringList &attachments, const QStringList &toTabs = {});
    // Notes not yet delivered to `agent`, oldest first.
    QList<Note> pendingFor(const AgentSession *agent) const;
    // The user's messages to every tab still waiting for `agent`, oldest
    // first; a day later they are dropped, as no longer meant.
    QList<Note> pendingFromUser(const AgentSession *agent) const;
    void markDelivered(const QStringList &ids);
    // The user closed `agent`'s tab (an AgentSession): the user's messages
    // still waiting for it are dropped, so a new tab given its name doesn't
    // get them.
    Q_INVOKABLE void dropFromUser(QObject *agent);
    // The latest `count` notes `agent` sent, oldest first.
    QList<Note> sentBy(const AgentSession *agent, int count) const;

    static constexpr int MaxNoteLength = 20000;

Q_SIGNALS:
    void startTurnsChanged();
    void storePathChanged();
    // A note was sent or delivered, or an agent joined or left (names may change).
    void notesChanged();

private:
    void load();
    void save() const;
    QList<QPointer<AgentSession>> m_agents;
    QList<Note> m_notes;
    bool m_startTurns = true;
    QString m_storePath;
    bool m_loaded = false;
};
