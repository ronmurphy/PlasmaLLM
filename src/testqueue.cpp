#include "testqueue.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QPointer>
#include <QProcess>
#include <QStandardPaths>
#include <QThreadPool>
#include <QTimer>

using namespace Qt::StringLiterals;

namespace
{
constexpr int GitTimeoutMs = 5000;

QByteArray git(const QString &folder, const QStringList &arguments)
{
    static const QString program = QStandardPaths::findExecutable(u"git"_s);
    if (program.isEmpty()) {
        return {};
    }
    QProcess process;
    process.setWorkingDirectory(folder);
    process.setStandardErrorFile(QProcess::nullDevice());
    process.start(program, arguments, QIODevice::ReadOnly);
    if (!process.waitForFinished(GitTimeoutMs)) {
        process.kill();
        process.waitForFinished(1000);
        return {};
    }
    return process.exitCode() == 0 ? process.readAllStandardOutput() : QByteArray();
}

// The project's files written after `since`, by the time on the file: that
// also finds what was changed and committed. A deleted file isn't found.
QStringList changedAfter(const QString &folder, const QDateTime &since, bool untracked)
{
    QStringList arguments{u"ls-files"_s, u"-z"_s, u"--cached"_s};
    if (untracked) {
        arguments << u"--others"_s << u"--exclude-standard"_s;
    }
    QStringList changed;
    const QDir dir(folder);
    for (const QByteArray &name : git(folder, arguments).split('\0')) {
        if (name.isEmpty()) {
            continue;
        }
        const QString rel = QString::fromUtf8(name);
        const QFileInfo info(dir.filePath(rel));
        if (info.isFile() && info.lastModified() > since && !changed.contains(rel)) {
            changed.append(rel);
        }
    }
    return changed;
}

QString runningFor(const TestJob *job)
{
    const qint64 seconds = job->startedAt().secsTo(QDateTime::currentDateTime());
    return seconds < 60 ? u"running for %1 s"_s.arg(seconds) : u"running for %1 min"_s.arg(seconds / 60);
}
}

TestJob::TestJob(const TestPlan &plan, QObject *parent)
    : QObject(parent)
    , plan(plan)
{
}

void TestJob::begin()
{
    m_startedAt = QDateTime::currentDateTime();
    const QPointer<TestJob> self(this);
    if (plan.before) {
        m_startRead = m_endRead = true;
        QThreadPool::globalInstance()->start([self, before = plan.before] {
            const TestPlan::Ready ready = before();
            QMetaObject::invokeMethod(
                QCoreApplication::instance(),
                [self, ready] {
                    if (self) {
                        self->run(ready);
                    }
                },
                Qt::QueuedConnection);
        });
        Q_EMIT started();
        return;
    }

    // The commit, and what changed since the last run: before the tests
    // write files of their own.
    QThreadPool::globalInstance()->start([self, folder = plan.folder, since = plan.changedSince] {
        const QString head = QString::fromUtf8(git(folder, {u"rev-parse"_s, u"--short"_s, u"HEAD"_s})).trimmed();
        const QStringList changed = since.isValid() ? changedAfter(folder, since, true) : QStringList();
        QMetaObject::invokeMethod(
            QCoreApplication::instance(),
            [self, head, changed] {
                if (self) {
                    self->m_head = head;
                    self->m_changedBefore = changed;
                    self->m_startRead = true;
                    self->maybeDone();
                }
            },
            Qt::QueuedConnection);
    });
    Q_EMIT started();
    run({});
}

void TestJob::run(const TestPlan::Ready &ready)
{
    TestRun::Result result;
    result.names = plan.names;
    result.startedAt = m_startedAt;
    if (m_stopAsked) {
        result.stopped = true;
        ended(result);
        return;
    }
    if (!ready.error.isEmpty()) {
        result.couldNotStart = true;
        result.error = ready.error;
        ended(result);
        return;
    }
    TestRun::Setup setup = plan.setup;
    setup.timeoutSeconds = qMin(setup.timeoutSeconds + ready.moreSeconds, TestRun::MostTimeout);
    m_run = new TestRun::Run(setup, plan.folder, this);
    m_run->setLogFile(plan.logPath);
    connect(m_run, &TestRun::Run::finished, this, &TestJob::ended);
    connect(m_run, &TestRun::Run::progress, this, &TestJob::progress);
    QString why;
    if (!m_run->start(plan.names, &why, ready.prepare)) {
        result.couldNotStart = true;
        result.error = why;
        ended(result);
    }
}

void TestJob::stop()
{
    if (m_done) {
        return;
    }
    if (m_run) {
        m_run->stop();
        return;
    }
    if (!waiting()) {
        // The copy is being made: git isn't cut off halfway, run() ends it.
        m_stopAsked = true;
        return;
    }
    // Its turn hadn't come.
    TestRun::Result result;
    result.stopped = true;
    result.names = plan.names;
    result.startedAt = QDateTime::currentDateTime();
    m_result = result;
    m_done = m_startRead = m_endRead = true;
    Q_EMIT finished(m_result);
}

void TestJob::ended(const TestRun::Result &result)
{
    if (m_done) {
        return;
    }
    m_done = true;
    m_result = result;
    if (plan.before) {
        maybeDone();
        return;
    }
    // What was edited while they ran: the result may be of a mix. Only files
    // git keeps, as tests write others themselves.
    const QPointer<TestJob> self(this);
    QThreadPool::globalInstance()->start([self, folder = plan.folder, since = m_startedAt] {
        const QStringList changed = changedAfter(folder, since, false);
        QMetaObject::invokeMethod(
            QCoreApplication::instance(),
            [self, changed] {
                if (self) {
                    self->m_changedMeanwhile = changed;
                    self->m_endRead = true;
                    self->maybeDone();
                }
            },
            Qt::QueuedConnection);
    });
}

void TestJob::maybeDone()
{
    if (m_done && m_startRead && m_endRead) {
        m_result.head = m_head;
        Q_EMIT finished(m_result);
    }
}

TestQueue *TestQueue::instance()
{
    // The application's, so a run still going ends with it (~Run).
    static QPointer<TestQueue> queue;
    if (!queue) {
        queue = new TestQueue(QCoreApplication::instance());
    }
    return queue;
}

TestJob *TestQueue::add(const TestPlan &plan)
{
    auto *job = new TestJob(plan, this);
    m_jobs.append(job);
    connect(job, &TestJob::finished, this, [this, job] {
        m_jobs.removeOne(job);
        job->deleteLater();
        startNext();
        Q_EMIT changed();
    });
    QTimer::singleShot(0, this, &TestQueue::startNext);
    return job;
}

void TestQueue::drop(TestJob *job)
{
    if (job && m_jobs.removeOne(job)) {
        delete job; // and its run, with the processes it started
        startNext();
        Q_EMIT changed();
    }
}

const TestJob *TestQueue::blocking(const TestJob *job) const
{
    for (const TestJob *other : m_jobs) {
        if (other != job && !other->waiting() && (other->plan.folder == job->plan.folder || (other->plan.takesTurn() && job->plan.takesTurn()))) {
            return other;
        }
    }
    return nullptr;
}

void TestQueue::startNext()
{
    const QList<TestJob *> jobs = m_jobs; // begin() can end one at once
    for (TestJob *job : jobs) {
        if (m_jobs.contains(job) && job->waiting() && !blocking(job)) {
            job->begin();
            Q_EMIT changed();
        }
    }
}

QList<const TestJob *> TestQueue::running() const
{
    QList<const TestJob *> out;
    for (const TestJob *job : m_jobs) {
        if (!job->waiting()) {
            out.append(job);
        }
    }
    return out;
}

QString TestQueue::aheadOf(const TestJob *job) const
{
    const TestJob *other = blocking(job);
    if (!other) {
        // Another waiting one goes first, or its turn is just coming.
        return {};
    }
    return u"the tests of the tab %1 (%2)"_s.arg(other->plan.tab, runningFor(other));
}

QStringList TestQueue::describeRunning() const
{
    QStringList out;
    for (const TestJob *job : running()) {
        out.append(u"%1 (%2)"_s.arg(job->plan.tab, runningFor(job)));
    }
    return out;
}
