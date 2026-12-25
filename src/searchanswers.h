#pragma once

#include <QJsonObject>
#include <QObject>
#include <QStringList>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

#include <optional>

// The code map's answer to a repeated search (TASKLIST item 56): what an
// agent's search or read was, from its tool call, and the file of answers
// sent and what came of them, which Settings → Tools and the usage script
// (codemap-usage.py) count. AgentSession sends the answers
// (src/agentsearchanswer.cpp); the code map writes them (CodeMap::
// briefAboutName).
class SearchAnswers : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

public:
    explicit SearchAnswers(QObject *parent = nullptr);

    // A search of the code: its pattern and the paths it names (none: the
    // folder it runs in).
    struct Search {
        QString pattern;
        QStringList paths;
    };
    // The first search in a shell command: grep, egrep, fgrep, rg, ag, ack
    // or git grep, after `cd …&&`, `VAR=…`, `rtk`, `timeout N`; a grep
    // after a pipe only filters output and isn't one. The pattern as the
    // shell hands it over (quotes gone); options skipped, `-e` read.
    static std::optional<Search> fromCommand(const QString &command);

    // A part of a file an agent read: lines `from` to `to` (1-based; `to`
    // 0 for the rest of the file).
    struct Read {
        QString path;
        int from = 1;
        int to = 0;
    };
    // `sed -n 'A,Bp' FILE`, `cat FILE`, `head [-n N] FILE` in a shell
    // command (its first one of them), as a Read tool's would be.
    static std::optional<Read> readFromCommand(const QString &command);

    // How many reads and searches a shell command makes, when it does
    // nothing else (`sed -n 1,9p a.py; grep -rn x src` is 2); 0 when it does,
    // or when that isn't plain (a loop, a here-document, a file written).
    static int looksIn(const QString &command);

    // A line a search's output names: `path:line:text` (or `path-line-`
    // for context), `line:text` when one file was searched, a bare path
    // for `grep -l` (line 0).
    struct Hit {
        QString path;
        int line = 0;
        QString text;
    };
    static QList<Hit> hitsIn(const QString &output, const QStringList &searchedPaths);

    // The file: ~/.local/share/plasmallm/codemap-answers.jsonl, one JSON
    // object per line: {"kind": "answer", …} for each answer sent, with what
    // came of it, and {"kind": "turn", …} for each turn's searches and
    // code_map calls. Written by every tab, read by Settings and the usage
    // script.
    static QString filePath();
    static void append(const QJsonObject &line);

    // The counts for Settings → Tools, over the last `days` days and every
    // tab: answers, followed, searchedAgain, notUsed, searchAgrees,
    // searchMore, lspAgrees, lspDisagrees, codeMap (the agents' own
    // calls), searches (by hand).
    Q_INVOKABLE QVariantMap counts(int days = 7) const;
};
