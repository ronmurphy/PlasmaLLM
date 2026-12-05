#include "claudesessions.h"
#include "pixelpeople.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

using namespace Qt::StringLiterals;

namespace
{
// Lines worth parsing are short; tool results can run to megabytes.
constexpr qsizetype MaxParsedLine = 64 * 1024;
constexpr qsizetype MaxPromptChars = 200;

QString oneLine(const QString &text)
{
    QString line = text.simplified();
    if (line.size() > MaxPromptChars) {
        line = line.left(MaxPromptChars - 1) + u'…';
    }
    return line;
}

// The text of a user turn, if it has any (tool results are user turns too).
QString userText(const QJsonObject &line)
{
    const QJsonValue content = line.value(u"message").toObject().value(u"content");
    if (content.isString()) {
        return content.toString();
    }
    QString out;
    for (const QJsonValue &v : content.toArray()) {
        const QJsonObject block = v.toObject();
        if (block.value(u"type").toString() == u"text"_s) {
            out += block.value(u"text").toString();
        }
    }
    return out;
}

bool isUserTurn(const QJsonObject &line)
{
    return line.value(u"type").toString() == u"user"_s && !line.value(u"isMeta").toBool() && !line.value(u"isSidechain").toBool()
        && !line.value(u"isCompactSummary").toBool();
}
}

namespace ClaudeSessions
{
QString encodeCwd(const QString &cwd)
{
    QString out;
    out.reserve(cwd.size());
    for (const QChar c : cwd) {
        const bool alnum = (c >= u'a' && c <= u'z') || (c >= u'A' && c <= u'Z') || (c >= u'0' && c <= u'9');
        out.append(alnum ? c : u'-');
    }
    return out;
}

QString projectDir(const QString &cwd)
{
    return QDir::homePath() + u"/.claude/projects/"_s + encodeCwd(QDir::cleanPath(cwd));
}

QString typedText(const QString &text)
{
    // Without the new day's line, which only the agent sees.
    const QString trimmed = PixelPeople::stripNewDayLine(text).trimmed();
    static const QStringList notTyped{
        u"<command-"_s,
        u"<local-command-"_s,
        u"<task-notification>"_s,
        u"<system-reminder>"_s,
        u"Caveat: "_s,
        u"This session is being continued from a previous conversation"_s,
        u"[Request interrupted by user"_s,
    };
    for (const QString &prefix : notTyped) {
        if (trimmed.startsWith(prefix)) {
            return {};
        }
    }
    return trimmed;
}

TranscriptInfo transcriptInfo(const QString &cwd, const QString &sessionId, qint64 tailBytes)
{
    TranscriptInfo info;
    if (sessionId.isEmpty() || sessionId.contains(u'/') || sessionId.contains(u"..")) {
        return info;
    }
    const QString path = projectDir(cwd) + u'/' + sessionId + u".jsonl"_s;
    const QFileInfo fileInfo(path);
    if (!fileInfo.isFile()) {
        return info;
    }
    info.exists = true;
    info.modifiedMs = fileInfo.lastModified().toMSecsSinceEpoch();

    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return info;
    }
    // Claude Code rewrites its `last-prompt` line as a session goes on, so the
    // newest one is near the end.
    const qint64 start = qMax<qint64>(0, file.size() - tailBytes);
    file.seek(start);
    const QByteArray bytes = file.readAll();
    QList<QByteArray> lines = bytes.split('\n');
    if (start > 0 && !lines.isEmpty()) {
        lines.removeFirst(); // began mid-line
    }

    QString lastTurn;
    QString lastPromptLine;
    for (const QByteArray &line : std::as_const(lines)) {
        if (line.size() > MaxParsedLine) {
            continue;
        }
        // Cheap filter before parsing; the type is checked properly below.
        const bool maybeUser = line.contains("\"user\"");
        const bool maybeLastPrompt = line.contains("\"last-prompt\"");
        if (!maybeUser && !maybeLastPrompt) {
            continue;
        }
        const QJsonObject obj = QJsonDocument::fromJson(line).object();
        if (obj.isEmpty()) {
            continue;
        }
        // Later lines overwrite earlier ones: the newest wins.
        if (maybeUser && isUserTurn(obj)) {
            const QString typed = typedText(userText(obj));
            if (!typed.isEmpty()) {
                lastTurn = typed;
            }
        } else if (obj.value(u"type").toString() == u"last-prompt"_s) {
            const QString typed = typedText(obj.value(u"lastPrompt").toString());
            if (!typed.isEmpty()) {
                lastPromptLine = typed;
            }
        }
    }
    // A real user turn beats Claude Code's shortened `last-prompt` copy.
    info.lastPrompt = oneLine(lastTurn.isEmpty() ? lastPromptLine : lastTurn);
    return info;
}
}
