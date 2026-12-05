// Helpers for tests that need the event loop: waiting for something to
// happen, starting the fake server, and telling whether a process is gone.

#pragma once

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QProcess>
#include <QStandardPaths>
#include <QString>
#include <QStringList>
#include <QThread>

#include <functional>

namespace Wait
{

// Runs the event loop until done() is true, or for at most ms. Returns
// whether it became true.
inline bool until(const std::function<bool()> &done, int ms = 5000)
{
    QElapsedTimer timer;
    timer.start();
    while (!done()) {
        if (timer.elapsed() > ms) {
            return false;
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(2);
    }
    return true;
}

// Lets the event loop run for ms, for checking that something did NOT
// happen.
inline void forMs(int ms)
{
    until([] { return false; }, ms);
}

inline QString python()
{
    return QStandardPaths::findExecutable(QStringLiteral("python3"));
}

// The arguments that start tests/fake_lsp.py, then the extra ones.
inline QStringList fakeArguments(const QStringList &extra = {})
{
    return QStringList{QStringLiteral(FAKE_LSP)} + extra;
}

// Whether a process has ended (or ended and waits to be reaped, which
// counts as ended).
inline bool gone(qint64 pid)
{
#ifdef Q_OS_LINUX
    QFile stat(QStringLiteral("/proc/%1/stat").arg(pid));
    if (!stat.open(QIODevice::ReadOnly)) {
        return true;
    }
    const QByteArray line = stat.readAll();
    // "pid (name) S …": the state follows the name's closing bracket.
    const qsizetype bracket = line.lastIndexOf(')');
    return bracket >= 0 && line.mid(bracket + 2, 1) == "Z";
#else
    Q_UNUSED(pid);
    return true;
#endif
}

// The fake playing Godot: listening on a port the system picks, in a
// process of the test's own.
// The computer's memory as findServer() sees it (PLASMALLM_LSP_MEMORY_MB),
// for as long as this lives; then as it was.
struct Memory {
    bool wasSet = qEnvironmentVariableIsSet("PLASMALLM_LSP_MEMORY_MB");
    QByteArray was = qgetenv("PLASMALLM_LSP_MEMORY_MB");
    explicit Memory(int mb)
    {
        qputenv("PLASMALLM_LSP_MEMORY_MB", QByteArray::number(mb));
    }
    ~Memory()
    {
        if (wasSet) {
            qputenv("PLASMALLM_LSP_MEMORY_MB", was);
        } else {
            qunsetenv("PLASMALLM_LSP_MEMORY_MB");
        }
    }
    Memory(const Memory &) = delete;
    Memory &operator=(const Memory &) = delete;
};

struct FakeGodot {
    QProcess process;
    quint16 port = 0;
    explicit FakeGodot(const QString &project)
    {
        process.start(python(), fakeArguments({QStringLiteral("--port"), QStringLiteral("0"), QStringLiteral("--project"), project}));
        // It prints the port once it listens.
        until([this] {
            return process.canReadLine();
        });
        port = process.readLine().trimmed().toUShort();
    }
    ~FakeGodot()
    {
        process.kill();
        process.waitForFinished(1000);
    }
};

}
