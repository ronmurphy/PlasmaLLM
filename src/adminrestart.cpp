#include "adminrestart.h"

#include "agentsession.h"
#include "appstatus.h"
#include "noteboard.h"

#include <QProcess>
#include <QStandardPaths>
#include <QThread>
#include <QTimer>

#include <cmath>

using namespace Qt::StringLiterals;

namespace
{
// The warnings near the end, in seconds before the restart; the first one
// goes when the countdown starts. Each says a second less than is left (39,
// 19), for the time it takes to arrive.
const QList<int> Warnings{60, 40, 20};
constexpr int BuildTimeoutMs = 10 * 60 * 1000;
constexpr int FailureLines = 40;

const QString Prefix = u"[From Plasma LLM] "_s;
const QString SafePlace = u"Please get to a safe place to stop and make any needed memory or recordings of your work."_s;

qint64 nowMs()
{
    return QDateTime::currentMSecsSinceEpoch();
}

QString minutesText(int minutes)
{
    return minutes == 1 ? u"1 minute"_s : u"%1 minutes"_s.arg(minutes);
}

QString warningsText(const QList<int> &warnings)
{
    QStringList parts;
    for (int seconds : warnings) {
        parts.append(seconds == 60 ? u"1 minute"_s : u"%1"_s.arg(seconds));
    }
    if (parts.isEmpty()) {
        return {};
    }
    const QString last = parts.takeLast();
    const bool secondsLast = warnings.last() != 60;
    QString text = parts.isEmpty() ? last : parts.join(u", "_s) + u" and "_s + last;
    if (secondsLast) {
        text += u" seconds"_s;
    }
    return text;
}
}

AdminRestart::AdminRestart(QObject *parent)
    : QObject(parent)
    , m_timer(new QTimer(this))
{
    bool ok = false;
    const double speed = qEnvironmentVariable("PLASMALLM_ADMIN_RESTART_SPEED").toDouble(&ok);
    if (ok && speed > 0) {
        m_speed = speed;
    }
    m_timer->setInterval(qMax(50, int(250 / m_speed)));
    connect(m_timer, &QTimer::timeout, this, &AdminRestart::tick);
}

AdminRestart::~AdminRestart()
{
    if (m_build) {
        m_build->disconnect(this);
        m_build->kill();
        m_build->waitForFinished(1000);
    }
}

NoteBoard *AdminRestart::noteBoard() const
{
    return m_noteBoard;
}

void AdminRestart::setNoteBoard(NoteBoard *board)
{
    if (m_noteBoard == board) {
        return;
    }
    m_noteBoard = board;
    Q_EMIT noteBoardChanged();
}

bool AdminRestart::start(int minutes)
{
    if (m_active) {
        return false;
    }
    minutes = qBound(1, minutes, 60);
    m_active = true;
    m_finishing = false;
    m_told.clear();
    m_dueMs = nowMs() + qint64(minutes * 60000 / m_speed);
    m_restartAt = QDateTime::fromMSecsSinceEpoch(m_dueMs);
    m_warnings.clear();
    for (int seconds : Warnings) {
        if (seconds < minutes * 60) {
            m_warnings.append(seconds);
        }
    }
    clearFailure();
    setSecondsLeft(minutes * 60);
    Q_EMIT activeChanged();

    const QString more = warningsText(m_warnings);
    tell(Prefix
             + u"Plasma LLM restarts in %1, at %2: the user scheduled it (this message was sent automatically). A turn still running "
               "then is cut, and every chat reopens after the restart. %3 If the restart cuts your turn, you're told to carry on "
               "once the chat is back.%4"_s.arg(minutesText(minutes),
                                                 clockText(),
                                                 SafePlace,
                                                 more.isEmpty() ? QString() : u" More warnings come %1 before."_s.arg(more)),
         true);
    m_timer->start();
    // Now, so a build that fails is known early, and the one at the end is quick.
    build(false);
    return true;
}

void AdminRestart::cancel()
{
    if (m_active) {
        callOff(u"the user called it off"_s);
    }
}

void AdminRestart::restartNow()
{
    if (!m_active) {
        m_active = true;
        m_told.clear();
        m_restartAt = QDateTime::currentDateTime();
        clearFailure();
        Q_EMIT activeChanged();
    }
    finish();
}

void AdminRestart::clearFailure()
{
    if (!m_failure.isEmpty()) {
        m_failure.clear();
        Q_EMIT failureChanged();
    }
}

void AdminRestart::tick()
{
    if (!m_active || m_finishing) {
        return;
    }
    const double left = (m_dueMs - nowMs()) * m_speed / 1000.0;
    if (left <= 0) {
        finish();
        return;
    }
    setSecondsLeft(int(std::ceil(left)));
    // The latest warning whose time has come: only that one, should the
    // computer have slept through several.
    int seconds = -1;
    while (!m_warnings.isEmpty() && left <= m_warnings.first()) {
        seconds = m_warnings.takeFirst();
    }
    if (seconds > 0) {
        warn(seconds);
    }
}

void AdminRestart::warn(int seconds)
{
    const QString when = seconds >= 60 ? u"soon: in %1"_s.arg(minutesText(seconds / 60)) : u"in %1 seconds"_s.arg(seconds - 1);
    tell(Prefix
             + u"Plasma LLM restarts %1, at %2 (the user's scheduled restart; this message was sent automatically). %3"_s.arg(when,
                                                                                                                            clockText(),
                                                                                                                            SafePlace),
         false);
}

void AdminRestart::tell(const QString &text, bool startTurns)
{
    if (!m_noteBoard) {
        return;
    }
    for (AgentSession *agent : m_noteBoard->agents()) {
        // Later warnings start no turn: a turn begun this close to the
        // restart would only be cut.
        if (!agent->sendUrgent(text, startTurns).isEmpty()) {
            m_told.insert(agent);
        }
    }
}

void AdminRestart::callOff(const QString &why)
{
    m_timer->stop();
    if (m_build) {
        m_build->disconnect(this);
        m_build->kill();
        m_build->deleteLater();
        m_build = nullptr;
        Q_EMIT buildingChanged();
    }
    // Only to the agents told, and only now to those at work: an idle one
    // hears it with its next message.
    if (m_noteBoard) {
        const QString text = Prefix + u"The restart of Plasma LLM is called off: %1 (this message was sent automatically). Carry on as before."_s.arg(why);
        for (AgentSession *agent : m_noteBoard->agents()) {
            if (m_told.contains(agent)) {
                agent->sendUrgent(text, false);
            }
        }
    }
    m_told.clear();
    m_warnings.clear();
    m_finishing = false;
    m_active = false;
    setSecondsLeft(0);
    Q_EMIT activeChanged();
}

void AdminRestart::build(bool atTheEnd)
{
    if (m_build) {
        return; // finishes first (see finished below)
    }
    const QString buildDir = AppStatus::buildDir();
    const QString cmake = buildDir.isEmpty() ? QString() : QStandardPaths::findExecutable(u"cmake"_s);
    if (cmake.isEmpty()) {
        // Not run from a build folder (or no cmake): restart as it is.
        if (atTheEnd) {
            Q_EMIT due();
        }
        return;
    }
    m_buildAtTheEnd = atTheEnd;
    auto *process = new QProcess(this);
    m_build = process;
    process->setProcessChannelMode(QProcess::MergedChannels);
    process->setWorkingDirectory(buildDir);
    connect(process, &QProcess::finished, this, [this, process](int exitCode, QProcess::ExitStatus status) {
        const QString output = QString::fromLocal8Bit(process->readAll());
        process->deleteLater();
        m_build = nullptr;
        Q_EMIT buildingChanged();
        if (status != QProcess::NormalExit || exitCode != 0) {
            QStringList lines = output.trimmed().split(u'\n');
            if (lines.size() > FailureLines) {
                lines = lines.mid(lines.size() - FailureLines);
            }
            m_failure = lines.join(u'\n');
            if (m_failure.isEmpty()) {
                m_failure = status == QProcess::NormalExit ? u"cmake --build ended with exit code %1."_s.arg(exitCode) : u"The build was stopped."_s;
            }
            Q_EMIT failureChanged();
            callOff(u"Plasma LLM's build failed"_s);
            return;
        }
        if (m_finishing) {
            // The time is up: built again now if this was the first build,
            // for what changed meanwhile (quick when nothing did).
            if (m_buildAtTheEnd) {
                Q_EMIT due();
            } else {
                build(true);
            }
        }
    });
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            process->deleteLater();
            m_build = nullptr;
            Q_EMIT buildingChanged();
            m_failure = u"Couldn't run cmake to rebuild Plasma LLM."_s;
            Q_EMIT failureChanged();
            callOff(u"Plasma LLM couldn't be rebuilt"_s);
        }
    });
    QTimer::singleShot(BuildTimeoutMs, process, [process] {
        process->kill();
    });
    // Two threads left free, so the user's computer stays usable meanwhile.
    process->start(cmake, {u"--build"_s, buildDir, u"-j"_s, QString::number(qMax(1, QThread::idealThreadCount() - 2))});
    Q_EMIT buildingChanged();
}

void AdminRestart::finish()
{
    if (m_finishing) {
        return;
    }
    m_finishing = true;
    m_timer->stop();
    m_warnings.clear();
    setSecondsLeft(0);
    if (!m_build) {
        build(true);
    }
    // else: the build that runs goes on to the end one (see build).
}

void AdminRestart::setSecondsLeft(int seconds)
{
    if (m_secondsLeft != seconds) {
        m_secondsLeft = seconds;
        Q_EMIT secondsLeftChanged();
    }
}

QString AdminRestart::clockText() const
{
    return m_restartAt.time().toString(u"HH:mm:ss"_s);
}
