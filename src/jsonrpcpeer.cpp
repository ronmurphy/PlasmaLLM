#include "jsonrpcpeer.h"

#include <QJsonDocument>
#include <QMetaObject>

#include <csignal>
#include <sys/types.h>

using namespace Qt::StringLiterals;

namespace
{
constexpr int ProcessExitedCode = -32099;
}

JsonRpcPeer::JsonRpcPeer(QObject *parent)
    : QObject(parent)
{
}

JsonRpcPeer::~JsonRpcPeer()
{
    stop();
}

void JsonRpcPeer::start(const QString &program, const QStringList &arguments, const QString &workingDirectory, const QProcessEnvironment &environment)
{
    stop();
    m_stopping = false;
    m_stdoutBuffer.clear();
    m_stderrBuffer.clear();

    auto *proc = new QProcess(this);
    m_process = proc;
    proc->setProgram(program);
    proc->setArguments(arguments);
    proc->setWorkingDirectory(workingDirectory);
    proc->setProcessEnvironment(environment);
    proc->setProcessChannelMode(QProcess::SeparateChannels);

    // New session => the agent is a process-group leader we can signal as a whole.
    // Signal handlers are reset to defaults (they are inherited by the shell commands
    // the agent runs), and the app's file descriptors are not inherited.
    QProcess::UnixProcessParameters params;
    params.flags = QProcess::UnixProcessFlag::CreateNewSession | QProcess::UnixProcessFlag::ResetSignalHandlers
        | QProcess::UnixProcessFlag::CloseFileDescriptors;
    proc->setUnixProcessParameters(params);

    connect(proc, &QProcess::started, this, [this, proc]() {
        if (proc == m_process) {
            Q_EMIT started();
        }
    });
    connect(proc, &QProcess::readyReadStandardOutput, this, [this, proc]() {
        if (proc == m_process) {
            readStdout();
        }
    });
    connect(proc, &QProcess::readyReadStandardError, this, [this, proc]() {
        if (proc == m_process) {
            readStderr();
        }
    });
    connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError error) {
        if (proc != m_process || error != QProcess::FailedToStart) {
            return;
        }
        const QString message = proc->errorString();
        m_process = nullptr;
        proc->deleteLater();
        failPending(message);
        Q_EMIT startFailed(message);
    });
    connect(proc, &QProcess::finished, this, [this, proc](int exitCode, QProcess::ExitStatus status) {
        if (proc != m_process) {
            return;
        }
        readStdout();
        readStderr();
        if (!m_stderrBuffer.trimmed().isEmpty()) {
            Q_EMIT stderrLine(QString::fromUtf8(m_stderrBuffer.trimmed()));
        }
        m_stderrBuffer.clear();
        m_process = nullptr;
        proc->deleteLater();
        const bool intentional = m_stopping;
        if (!intentional) {
            failPending(u"The agent process exited"_s);
            Q_EMIT exited(exitCode, status == QProcess::CrashExit);
        } else {
            m_pending.clear();
        }
    });

    proc->start();
}

void JsonRpcPeer::stop()
{
    if (!m_process) {
        return;
    }
    QProcess *proc = m_process;
    m_stopping = true;
    m_pending.clear();
    if (proc->state() != QProcess::NotRunning) {
        proc->closeWriteChannel();
        signalProcessGroup(SIGTERM);
        if (!proc->waitForFinished(1500)) {
            signalProcessGroup(SIGKILL);
            proc->kill();
            proc->waitForFinished(500);
        }
    }
    if (m_process == proc) {
        m_process = nullptr;
        proc->disconnect(this);
        proc->deleteLater();
    }
    m_stopping = false;
    m_stdoutBuffer.clear();
    m_stderrBuffer.clear();
}

bool JsonRpcPeer::isRunning() const
{
    return m_process && m_process->state() != QProcess::NotRunning;
}

qint64 JsonRpcPeer::processId() const
{
    return m_process ? m_process->processId() : 0;
}

void JsonRpcPeer::signalProcessGroup(int signal)
{
    if (!m_process) {
        return;
    }
    const qint64 pid = m_process->processId();
    // The child called setsid(), so its process group id equals its pid.
    // Never signal pid <= 1: kill(0)/kill(-1) would hit the app itself or everything.
    if (pid > 1) {
        ::kill(static_cast<pid_t>(-pid), signal);
    }
}

void JsonRpcPeer::readStdout()
{
    if (!m_process) {
        return;
    }
    m_stdoutBuffer += m_process->readAllStandardOutput();
    qsizetype start = 0;
    while (true) {
        const qsizetype newline = m_stdoutBuffer.indexOf('\n', start);
        if (newline < 0) {
            break;
        }
        const QByteArray line = m_stdoutBuffer.mid(start, newline - start).trimmed();
        start = newline + 1;
        if (!line.isEmpty()) {
            handleMessage(line);
            if (!m_process) {
                return; // a handler stopped us; buffers were cleared
            }
        }
    }
    m_stdoutBuffer.remove(0, start);
}

void JsonRpcPeer::readStderr()
{
    if (!m_process) {
        return;
    }
    m_stderrBuffer += m_process->readAllStandardError();
    qsizetype start = 0;
    while (true) {
        const qsizetype newline = m_stderrBuffer.indexOf('\n', start);
        if (newline < 0) {
            break;
        }
        const QByteArray line = m_stderrBuffer.mid(start, newline - start).trimmed();
        start = newline + 1;
        if (!line.isEmpty()) {
            Q_EMIT stderrLine(QString::fromUtf8(line));
        }
    }
    m_stderrBuffer.remove(0, start);
}

void JsonRpcPeer::handleMessage(const QByteArray &line)
{
    Q_EMIT traffic(false, QString::fromUtf8(line));

    QJsonParseError parseError;
    const QJsonDocument doc = QJsonDocument::fromJson(line, &parseError);
    if (parseError.error != QJsonParseError::NoError || !doc.isObject()) {
        Q_EMIT stderrLine(u"[stdout, not JSON-RPC] "_s + QString::fromUtf8(line));
        return;
    }

    const QJsonObject message = doc.object();
    const QString method = message.value(u"method").toString();
    const QJsonValue id = message.value(u"id");
    const bool hasId = message.contains(u"id") && !id.isNull() && !id.isUndefined();

    if (!method.isEmpty()) {
        const QJsonObject params = message.value(u"params").toObject();
        if (hasId) {
            Q_EMIT requestReceived(id, method, params);
        } else {
            Q_EMIT notificationReceived(method, params);
        }
        return;
    }

    if (!hasId) {
        return;
    }
    const qint64 key = id.isString() ? id.toString().toLongLong() : id.toInteger();
    auto it = m_pending.find(key);
    if (it == m_pending.end()) {
        return;
    }
    Pending pending = std::move(it.value());
    m_pending.erase(it);

    if (message.contains(u"error")) {
        const QJsonObject error = message.value(u"error").toObject();
        if (pending.onError) {
            pending.onError(error.value(u"code").toInt(), error.value(u"message").toString(), error.value(u"data"));
        }
    } else if (pending.onResult) {
        pending.onResult(message.value(u"result"));
    }
}

qint64 JsonRpcPeer::sendRequest(const QString &method, const QJsonObject &params, ResultHandler onResult, ErrorHandler onError)
{
    const qint64 id = m_nextId++;
    if (!isRunning()) {
        if (onError) {
            QMetaObject::invokeMethod(
                this,
                [onError]() {
                    onError(ProcessExitedCode, u"The agent is not running"_s, QJsonValue());
                },
                Qt::QueuedConnection);
        }
        return id;
    }
    m_pending.insert(id, Pending{method, std::move(onResult), std::move(onError)});
    write(QJsonObject{
        {u"jsonrpc"_s, u"2.0"_s},
        {u"id"_s, id},
        {u"method"_s, method},
        {u"params"_s, params},
    });
    return id;
}

void JsonRpcPeer::sendNotification(const QString &method, const QJsonObject &params)
{
    write(QJsonObject{
        {u"jsonrpc"_s, u"2.0"_s},
        {u"method"_s, method},
        {u"params"_s, params},
    });
}

void JsonRpcPeer::sendResult(const QJsonValue &id, const QJsonValue &result)
{
    write(QJsonObject{
        {u"jsonrpc"_s, u"2.0"_s},
        {u"id"_s, id},
        {u"result"_s, result.isUndefined() ? QJsonValue(QJsonObject()) : result},
    });
}

void JsonRpcPeer::sendError(const QJsonValue &id, int code, const QString &message)
{
    write(QJsonObject{
        {u"jsonrpc"_s, u"2.0"_s},
        {u"id"_s, id},
        {u"error"_s, QJsonObject{{u"code"_s, code}, {u"message"_s, message}}},
    });
}

void JsonRpcPeer::write(const QJsonObject &message)
{
    if (!m_process || m_process->state() != QProcess::Running) {
        return;
    }
    QByteArray data = QJsonDocument(message).toJson(QJsonDocument::Compact);
    Q_EMIT traffic(true, QString::fromUtf8(data));
    data.append('\n');
    m_process->write(data);
}

void JsonRpcPeer::failPending(const QString &reason)
{
    const auto pending = std::exchange(m_pending, {});
    for (const Pending &p : pending) {
        if (p.onError) {
            p.onError(ProcessExitedCode, reason, QJsonValue());
        }
    }
}
