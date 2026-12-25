#pragma once

#include "testrun/testrun.h"

#include <QDateTime>
#include <QObject>
#include <QStringList>

#include <functional>

// What to run, and where.
struct TestPlan {
    // Whose it is, for the other tabs' agents: the tab's name.
    QString tab;
    TestRun::Setup setup;
    QString folder;
    QStringList names; // empty: all the tests
    QString logPath;
    // For TestJob::changedBefore; not looked for when invalid.
    QDateTime changedSince;

    // For a run in the copy of a commit (docs/run-tests.md, "Did I break
    // it?"): what makes that copy, which can take a while. Called off the
    // window's thread once the run's turn has come, and nothing else is read
    // from git then: nobody edits there.
    struct Ready {
        QString error; // why there's nothing to run in
        bool prepare = false; // the setup's prepare command goes first
        int moreSeconds = 0; // on top of the setup's time limit
    };
    std::function<Ready()> before;

    // Takes its turn among the tabs' whole runs: one, or a build from
    // nothing.
    bool takesTurn() const
    {
        return names.isEmpty() || before;
    }
};

// One tab's run of its tests, waiting for its turn or running (TestQueue).
class TestJob : public QObject
{
    Q_OBJECT
public:
    const TestPlan plan;

    bool waiting() const
    {
        return !m_startedAt.isValid();
    }
    QDateTime startedAt() const
    {
        return m_startedAt;
    }
    // Ends it; finished() follows, with what was read until then.
    void stop();

    // The files changed since then and before this run started; and those
    // git keeps that changed while it ran. Read when finished() comes.
    QStringList changedBefore() const
    {
        return m_changedBefore;
    }
    QStringList changedMeanwhile() const
    {
        return m_changedMeanwhile;
    }

Q_SIGNALS:
    void started();
    void progress(int done, int failed);
    void finished(const TestRun::Result &result);

private:
    friend class TestQueue;
    TestJob(const TestPlan &plan, QObject *parent);
    void begin();
    void run(const TestPlan::Ready &ready);
    void ended(const TestRun::Result &result);
    void maybeDone();

    QDateTime m_startedAt;
    TestRun::Run *m_run = nullptr;
    TestRun::Result m_result;
    QString m_head;
    QStringList m_changedBefore;
    QStringList m_changedMeanwhile;
    // What git said at the start and at the end, read off the window's thread.
    bool m_startRead = false;
    bool m_endRead = false;
    bool m_done = false;
    bool m_stopAsked = false; // while `before` still worked
};

// Whose tests run now (docs/run-tests.md, "Taking turns"). Whole runs go one
// at a time across the window's tabs, as two together take the computer from
// each other and from the user, and fail each other's time limits. Runs of
// named tests start at once, since most take seconds; but one folder has
// one run at a time, as its build and its ports are shared. A run in a
// commit's copy takes its turn like a whole one: it may build everything.
class TestQueue : public QObject
{
    Q_OBJECT
public:
    static TestQueue *instance();

    // A run, started when its turn comes: at the earliest from the event
    // loop, so the caller can follow its signals first. It's the queue's and
    // goes after finished().
    TestJob *add(const TestPlan &plan);
    // Ends it without a word (its tab is closed, or another chat opened).
    void drop(TestJob *job);
    // Those running, in the order they started.
    QList<const TestJob *> running() const;
    // Why a job still waits: "the tests of the tab alpha (running for 2 min)".
    QString aheadOf(const TestJob *job) const;

    // "alpha (running for 2 min)", for each running one.
    QStringList describeRunning() const;

Q_SIGNALS:
    void changed();

private:
    using QObject::QObject;
    const TestJob *blocking(const TestJob *job) const;
    void startNext();

    QList<TestJob *> m_jobs;
};
