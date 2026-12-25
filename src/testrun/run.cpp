// One test run: the build when the setup has one, then the tests, each a
// program and its arguments (no shell), in a session of its own so that a
// stop or the time limit ends what the runner started too.

#include "testrun.h"

#include <QFile>
#include <QProcess>
#include <QThread>
#include <QTimer>

#include <csignal>
#include <unistd.h>

using namespace Qt::StringLiterals;

namespace TestRun
{

namespace
{

// The output kept for the readers: its last 8 MiB (the log file has it all).
constexpr qsizetype MostOutput = 8 * 1024 * 1024;
// After asking the runner to stop, how long before it's made to.
constexpr int GraceMs = 3000;

}

Run::Run(const Setup &s, const QString &f, QObject *parent)
    : QObject(parent)
    , setup(s)
    , folder(f)
    , limit(new QTimer(this))
    , hardStop(new QTimer(this))
{
    limit->setSingleShot(true);
    hardStop->setSingleShot(true);
    connect(limit, &QTimer::timeout, this, [this] {
        result.timedOut = true;
        endGroup(SIGTERM);
        hardStop->start(GraceMs);
    });
    connect(hardStop, &QTimer::timeout, this, [this] {
        endGroup(SIGKILL);
    });
}

Run::~Run()
{
    if (process && process->state() != QProcess::NotRunning) {
        endGroup(SIGKILL);
        process->waitForFinished(1000);
    }
    if (reading) {
        reading->disconnect(this);
        reading->wait();
        delete reading;
    }
}

void Run::setLogFile(const QString &path)
{
    logPath = path;
}

bool Run::running() const
{
    return process != nullptr || reading != nullptr;
}

bool Run::start(const QStringList &names, QString *why, bool prepare)
{
    if (running()) {
        if (why) {
            *why = u"A run is going already."_s;
        }
        return false;
    }
    const QString wrong = problem(setup);
    if (!wrong.isEmpty()) {
        if (why) {
            *why = wrong;
        }
        return false;
    }
    const std::optional<QStringList> arguments = argumentsFor(setup, names, why);
    if (!arguments) {
        return false;
    }
    testArguments = *arguments;
    result = Result();
    result.names = names;
    result.startedAt = QDateTime::currentDateTime();
    output.clear();
    partLine.clear();
    marks = LineMarks();
    done = 0;
    failed = 0;
    delete log;
    log = nullptr;
    if (!logPath.isEmpty()) {
        log = new QFile(logPath);
        if (!log->open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            delete log;
            log = nullptr;
        }
    }
    limit->start(setup.timeoutSeconds * 1000);
    if (prepare && !setup.prepareProgram.isEmpty()) {
        step = Step::Prepare;
        startStep(setup.prepareProgram, setup.prepareArguments);
    } else {
        startBuildOrTests();
    }
    return true;
}

void Run::startBuildOrTests()
{
    if (!setup.buildProgram.isEmpty()) {
        step = Step::Build;
        startStep(setup.buildProgram, setup.buildArguments);
    } else {
        step = Step::Tests;
        startStep(setup.program, testArguments);
    }
}

void Run::stop()
{
    // While the output is being read, the runner has ended already.
    if (!process) {
        return;
    }
    result.stopped = true;
    endGroup(SIGTERM);
    hardStop->start(GraceMs);
}

void Run::startStep(const QString &program, const QStringList &arguments)
{
    process = new QProcess(this);
    process->setProcessChannelMode(QProcess::MergedChannels);
    process->setWorkingDirectory(folder);
    // A session of its own: the runner's children are in its group, and
    // a stop reaches them all (runners start workers, ctest, Gradle's
    // daemon's clients).
    process->setChildProcessModifier([] {
        ::setsid();
    });
    connect(process, &QProcess::readyRead, this, [this] {
        const QByteArray got = process->readAll();
        if (log) {
            log->write(got);
            log->flush();
        }
        output += got;
        if (step == Step::Tests) {
            countLines(got);
        }
        if (output.size() > MostOutput) {
            output.remove(0, output.size() - MostOutput);
        }
    });
    connect(process, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) {
            return;
        }
        result.couldNotStart = true;
        result.error = u"%1 (%2)."_s.arg(process->errorString(), process->program());
        finish();
    });
    connect(process, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        stepEnded(code, status == QProcess::CrashExit);
    });
    process->start(program, arguments);
    groupId = process->processId();
}

void Run::stepEnded(int exitCode, bool crashed)
{
    const QString shown = asShown(QString::fromUtf8(output));
    if (step != Step::Tests) {
        if (result.timedOut || result.stopped || exitCode != 0 || crashed) {
            const bool failed = !result.timedOut && !result.stopped;
            (step == Step::Prepare ? result.prepareFailed : result.buildFailed) = failed;
            result.exitCode = exitCode;
            result.crashed = crashed;
            result.tail = shown.section(u'\n', -41);
            finish();
            return;
        }
        const Step ended = step;
        output.clear();
        process->disconnect(this);
        process->deleteLater();
        process = nullptr;
        if (ended == Step::Prepare) {
            startBuildOrTests();
        } else {
            step = Step::Tests;
            startStep(setup.program, testArguments);
        }
        return;
    }
    result.exitCode = exitCode;
    // A stop's signal isn't the runner crashing.
    result.crashed = crashed && !result.timedOut && !result.stopped;
    process->disconnect(this);
    process->deleteLater();
    process = nullptr;
    groupId = 0;
    limit->stop();
    hardStop->stop();
    // A big output or XML folder takes a while to read: not in the
    // window's thread, which has the chats too. The thread gets copies;
    // `result` is only touched again once it has ended.
    reading = QThread::create([this, text = QString::fromUtf8(output), s = setup, f = folder] {
        read(result, text, s, f);
    });
    output.clear();
    connect(reading, &QThread::finished, this, [this] {
        // `finished` is sent from the thread just before it returns.
        reading->wait();
        delete reading;
        reading = nullptr;
        finish();
    });
    reading->start();
}

void Run::countLines(const QByteArray &got)
{
    partLine += got;
    qsizetype start = 0;
    for (qsizetype end; (end = partLine.indexOf('\n', start)) >= 0; start = end + 1) {
        const LineMark mark = marks.next(QString::fromUtf8(partLine.constData() + start, end - start));
        if (mark == LineMark::None) {
            continue;
        }
        ++done;
        if (mark == LineMark::Failed) {
            ++failed;
        }
        Q_EMIT progress(done, failed);
    }
    partLine.remove(0, start);
    // A runner's progress bar may never end its line: keep only so much.
    if (partLine.size() > 64 * 1024) {
        partLine.clear();
    }
}

void Run::finish()
{
    limit->stop();
    hardStop->stop();
    result.ms = result.startedAt.msecsTo(QDateTime::currentDateTime());
    if (log) {
        log->close();
        delete log;
        log = nullptr;
    }
    if (process) {
        process->disconnect(this);
        process->deleteLater();
        process = nullptr;
    }
    groupId = 0;
    Q_EMIT finished(result);
}

void Run::endGroup(int signal)
{
    if (groupId > 0) {
        ::kill(pid_t(-groupId), signal);
    }
}

}
