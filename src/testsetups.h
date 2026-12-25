#pragma once

#include "testrun/testrun.h"

#include <QObject>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

#include <optional>

// What run_tests keeps (docs/run-tests.md):
// - the command the user approved for a project, in
//   ~/.local/share/plasmallm/test-setups.json. Never read from the project
//   itself: a downloaded one must not choose what runs. All worktrees of a
//   repository share one.
// - each folder's last result and its runs' whole output, in
//   ~/.cache/plasmallm/tests/. A worktree has its own, as its code differs.
class TestSetups : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    // [{key, folder, command}] of every project, for Settings > Agents.
    Q_PROPERTY(QVariantList setups READ setups NOTIFY changed)

public:
    explicit TestSetups(QObject *parent = nullptr);

    static QString filePath();
    // What a folder's setup is kept under: the folder itself, or in a
    // worktree the same place in the repository's main one. No git is run.
    static QString keyFor(const QString &folder);
    static std::optional<TestRun::Setup> setupFor(const QString &folder);
    static void approve(const QString &folder, const TestRun::Setup &setup);
    static bool forget(const QString &folder);

    // The setup's commands as a shell would write them, for the user's
    // approval and the settings.
    static QString commandText(const QString &program, const QStringList &arguments);
    static QString describe(const TestRun::Setup &setup);

    // A folder's last run.
    struct Last {
        // What's known of each test: the last whole run, with the named
        // runs since.
        std::optional<TestRun::Result> known;
        QString report; // as the agent got it
        QDateTime finishedAt;
        bool isValid() const
        {
            return finishedAt.isValid();
        }
    };
    static Last last(const QString &folder);
    static void setLast(const QString &folder, const Last &last);
    // A new file for a run's output; the folder's oldest ones go.
    static QString newLog(const QString &folder);

    QVariantList setups() const;
    Q_INVOKABLE void remove(const QString &key);
    Q_INVOKABLE QString path() const
    {
        return filePath();
    }

Q_SIGNALS:
    void changed();

private:
    struct NotifierTag {
    };
    explicit TestSetups(NotifierTag);
    static TestSetups *notifier();
};
