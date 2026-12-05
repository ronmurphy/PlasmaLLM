#pragma once

#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QSet>
#include <QString>
#include <QStringList>

// A diagnostic log of one tab's chat, kept only while the user has it
// switched on (the chat's More menu), to see afterwards how the app, its
// tools and the agent did in a long session. Two files on this computer,
// in <data>/plasmallm/diagnostics/<project>/, named for when it started:
// - .jsonl: everything the app and the agent exchange, one JSON object a
//   line, each with its time: ACP messages both ways, the adapter's stderr,
//   the app's own notes (language servers, errors), and each call of the
//   app's own tools with its answer and how long it took. Strings over
//   16 KB (pictures, whole files) are cut, saying how long they were.
// - .md: a summary, rewritten after each turn and at the end: turns, every
//   tool by name with its times and failures, the app's own tools timed
//   exactly, how the language servers' questions were answered, the
//   commands run, permissions and how long they waited.
class DiagnosticLog
{
public:
    DiagnosticLog() = default;
    ~DiagnosticLog();
    DiagnosticLog(const DiagnosticLog &) = delete;
    DiagnosticLog &operator=(const DiagnosticLog &) = delete;

    // The folder the logs go in, one per project.
    static QString folder();
    // Opens new files for the project in `projectFolder`; false, with why,
    // if it can't.
    bool start(const QString &projectFolder, QString *error = nullptr);
    // Writes the summary and closes the files.
    void finish();
    bool isOpen() const
    {
        return m_file.isOpen();
    }
    QString path() const
    {
        return m_file.fileName();
    }
    QString summaryPath() const
    {
        return m_summaryPath;
    }
    QDateTime startedAt() const
    {
        return m_started;
    }

    // What the app and the agent exchange: an ACP line (as sent or
    // received), a line the adapter wrote to stderr, one of the app's notes.
    void traffic(bool outgoing, const QString &line);
    void stderrLine(const QString &line);
    void note(const QString &line);
    // The next prompt is a person's ("person"), the app's ("app") or a
    // note's ("note").
    void turnStarting(const QString &by);
    // The app's own tools: a call, and its answer (an MCP CallToolResult,
    // or a JSON-RPC error), or the agent giving up on it.
    void toolCalled(int callId, const QString &tool, const QJsonObject &arguments);
    void toolAnswered(int callId, const QJsonObject &result, bool error);
    void toolCancelled(int callId);

    void writeSummary();

    // Exposed for tests: the summary's text as it would be written now.
    QString summary() const;

private:
    struct Timings {
        int calls = 0;
        int failed = 0;
        int cancelled = 0;
        QList<qint64> ms;
    };
    struct Open {
        QString name;
        qint64 at = 0;
    };
    struct Turn {
        QString by;
        QString stop;
        qint64 ms = 0;
    };

    void write(const QJsonObject &entry);
    void incoming(const QJsonObject &message);
    void outgoing(const QJsonObject &message);
    void sessionUpdate(const QJsonObject &update);
    qint64 now() const
    {
        return m_clock.elapsed();
    }

    QFile m_file;
    QString m_summaryPath;
    QString m_project;
    QDateTime m_started;
    QElapsedTimer m_clock;
    qint64 m_bytes = 0;
    int m_lines = 0;
    int m_cut = 0;
    bool m_full = false;

    QSet<QString> m_sessions;
    QString m_nextTurnBy;
    QHash<QString, Open> m_prompts; // the prompt's JSON-RPC id → who, since
    QSet<QString> m_loads; // session/load requests unanswered, during which the agent replays the chat
    QList<Turn> m_turns;
    QHash<QString, Open> m_toolCalls; // ACP toolCallId → name, since
    QMap<QString, Timings> m_agentTools;
    QHash<int, Open> m_appCalls; // the MCP call's id → tool, since
    QMap<QString, Timings> m_appTools;
    QMap<QString, int> m_lspAnswers; // how go_to_definition, find_references and find_implementations were answered
    QMap<QString, int> m_commands; // commands run, by their first word
    QSet<QString> m_commandCalls; // the tool calls whose command was counted
    int m_commandLines = 0;
    QHash<QString, Open> m_permissions; // the request's id → the tool asked about, since
    QList<qint64> m_permissionWaits;
    QMap<QString, int> m_permissionAnswers;
    QStringList m_serverNotes; // "Language server: …", the first ones
    int m_stderrLines = 0;
    QStringList m_lastStderr;
    qint64 m_contextUsed = 0;
    qint64 m_contextMost = 0;
    qint64 m_contextSize = 0;
    double m_cost = 0;
    double m_firstCost = -1; // the first the log heard: the whole chat's until then
    QString m_costCurrency;
};
