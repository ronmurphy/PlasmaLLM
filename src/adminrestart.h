#pragma once

#include <QDateTime>
#include <QList>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QtQml/qqmlregistration.h>

#include "noteboard.h"

class AgentSession;
class QProcess;
class QTimer;

// The user's scheduled restart of the window (/restart in the message box,
// or the restart button): Plasma LLM rebuilds itself (when it runs from a
// build folder), tells every tab's agent that it restarts in a few minutes,
// so each can get to a safe place to stop and note down its work, warns
// again near the end, and when the time is up asks the window to restart
// (due), whether the agents have finished or not. The window stops the turns
// still running and tells those agents to carry on once it's back.
//
// A working agent gets each warning in the middle of its turn when its
// adapter takes that (AgentSession::sendUrgent), else when the turn ends; an
// idle one gets the first warning as a new turn, and later ones only should
// it be working again, so as not to start turns the restart would cut.
class AdminRestart : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    // The window's tabs' agents.
    Q_PROPERTY(NoteBoard *noteBoard READ noteBoard WRITE setNoteBoard NOTIFY noteBoardChanged)
    // A restart is on its way (counting down, or building at the end).
    Q_PROPERTY(bool active READ isActive NOTIFY activeChanged)
    // When it restarts, and the seconds until then (0 while the last build runs).
    Q_PROPERTY(QDateTime restartAt READ restartAt NOTIFY activeChanged)
    Q_PROPERTY(int secondsLeft READ secondsLeft NOTIFY secondsLeftChanged)
    // Plasma LLM is being rebuilt.
    Q_PROPERTY(bool building READ isBuilding NOTIFY buildingChanged)
    // The build failed, so the restart was called off: the end of its output.
    Q_PROPERTY(QString failure READ failure NOTIFY failureChanged)

public:
    explicit AdminRestart(QObject *parent = nullptr);
    ~AdminRestart() override;

    NoteBoard *noteBoard() const;
    void setNoteBoard(NoteBoard *board);
    bool isActive() const
    {
        return m_active;
    }
    QDateTime restartAt() const
    {
        return m_restartAt;
    }
    int secondsLeft() const
    {
        return m_secondsLeft;
    }
    bool isBuilding() const
    {
        return m_build != nullptr;
    }
    QString failure() const
    {
        return m_failure;
    }

    // Restart in `minutes` (1 to 60). False when one is already on its way.
    Q_INVOKABLE bool start(int minutes = 5);
    // Calls it off; the agents told about it hear so.
    Q_INVOKABLE void cancel();
    // Now, without waiting out the time (after the build, if one runs).
    Q_INVOKABLE void restartNow();
    Q_INVOKABLE void clearFailure();

Q_SIGNALS:
    void noteBoardChanged();
    void activeChanged();
    void secondsLeftChanged();
    void buildingChanged();
    void failureChanged();
    // Time to restart: the window stops the turns, saves its tabs and quits,
    // and main.cpp starts it again.
    void due();

private:
    void tick();
    void warn(int seconds);
    void tell(const QString &text, bool onlyWorking);
    void callOff(const QString &why);
    void build(bool atTheEnd);
    void finish();
    void setSecondsLeft(int seconds);
    QString clockText() const;

    QPointer<NoteBoard> m_noteBoard;
    bool m_active = false;
    bool m_finishing = false; // the time is up: building, then due
    QDateTime m_restartAt;
    qint64 m_dueMs = 0; // on the monotonic clock
    int m_secondsLeft = 0;
    QList<int> m_warnings; // still to send, seconds before the restart
    QSet<AgentSession *> m_told;
    QTimer *m_timer = nullptr;
    QPointer<QProcess> m_build;
    bool m_buildAtTheEnd = false;
    QString m_failure;
    // Tests: the time runs this many times faster (PLASMALLM_ADMIN_RESTART_SPEED).
    double m_speed = 1;
};
