#include "claudehistory.h"
#include "claudesessions.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace
{
// A long chat never compacted shows only its last entries: more than this
// many would make opening it slow again.
constexpr qsizetype MaxEntries = 6000;
// A tool's output is shortened past this, as a card shows the start anyway.
constexpr qsizetype MaxOutputChars = 20000;

QString transcriptPath(const QString &cwd, const QString &sessionId)
{
    const QString folder = ClaudeSessions::projectDir(cwd);
    const QString here = folder + u'/' + sessionId + u".jsonl"_s;
    if (QFile::exists(here)) {
        return here;
    }
    // Opened from another folder than it was started in (a worktree, a
    // folder moved): the adapter looks in all of Claude's folders too.
    const QDir projects = QFileInfo(folder).dir();
    for (const QString &dir : projects.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QString path = projects.filePath(dir + u'/' + sessionId + u".jsonl"_s);
        if (QFile::exists(path)) {
            return path;
        }
    }
    return {};
}

// The lines after the last compaction (all of them when there was none),
// oldest first. The file is read from its end, as a long chat's transcript
// can be hundreds of megabytes and only its end is wanted.
QList<QByteArray> linesAfterLastCompaction(const QString &path, bool &compacted)
{
    QList<QByteArray> lines;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return lines;
    }
    const qint64 size = file.size();
    uchar *mapped = size > 0 ? file.map(0, size) : nullptr;
    const QByteArray read = mapped ? QByteArray() : file.readAll();
    const char *const begin = mapped ? reinterpret_cast<const char *>(mapped) : read.constData();
    const char *end = begin + (mapped ? size : read.size());
    while (end > begin) {
        const char *start = end;
        while (start > begin && start[-1] != '\n') {
            --start;
        }
        const QByteArrayView line(start, end - start);
        end = start > begin ? start - 1 : begin;
        if (line.isEmpty()) {
            continue;
        }
        if (line.contains("\"compact_boundary\"") && line.contains("\"type\":\"system\"") && !line.contains("\"isSidechain\":true")) {
            compacted = true;
            break;
        }
        // Only the entries shown: the rest (titles, modes, attachments,
        // request copies) can be big and are skipped without parsing.
        if (line.contains("\"type\":\"user\"") || line.contains("\"type\":\"assistant\"")) {
            lines.append(line.toByteArray());
        }
    }
    if (mapped) {
        file.unmap(mapped);
    }
    std::reverse(lines.begin(), lines.end());
    return lines;
}

QJsonObject textBlock(const QString &text)
{
    return {{u"type"_s, u"text"_s}, {u"text"_s, text}};
}

// An image block of Claude's API as ACP's, or nothing.
QJsonObject imageBlock(const QJsonObject &block)
{
    const QJsonObject source = block.value(u"source").toObject();
    if (source.value(u"type").toString() != u"base64"_s) {
        return {};
    }
    return {{u"type"_s, u"image"_s}, {u"data"_s, source.value(u"data")}, {u"mimeType"_s, source.value(u"media_type")}};
}

QString displayPath(const QString &path, const QString &cwd)
{
    if (path.isEmpty() || cwd.isEmpty()) {
        return path;
    }
    const QString relative = QDir(cwd).relativeFilePath(path);
    return relative.startsWith(u".."_s) ? path : relative;
}

QJsonObject diff(const QString &path, const QJsonValue &oldText, const QString &newText)
{
    return {{u"type"_s, u"diff"_s}, {u"path"_s, path}, {u"oldText"_s, oldText}, {u"newText"_s, newText}};
}

// A tool_use as the tool_call Claude's adapter sends for it: its titles,
// kinds and diffs for the common tools, the tool's name for the others.
QJsonObject toolCall(const QJsonObject &use, const QString &cwd)
{
    const QString name = use.value(u"name").toString();
    const QJsonObject input = use.value(u"input").toObject();
    const QString file = input.value(u"file_path").toString();
    const QString shown = displayPath(file, cwd);
    QString title = name;
    QString kind = u"other"_s;
    QJsonArray content;
    QJsonArray locations;
    if (name == u"Bash"_s) {
        title = input.value(u"command").toString();
        title = title.isEmpty() ? u"Terminal"_s : title;
        kind = u"execute"_s;
    } else if (name == u"Read"_s) {
        const int offset = input.value(u"offset").toInt();
        const int limit = input.value(u"limit").toInt();
        QString range;
        if (limit > 0) {
            range = u" (%1 - %2)"_s.arg(qMax(offset, 1)).arg(qMax(offset, 1) + limit - 1);
        } else if (offset > 0) {
            range = u" (from line %1)"_s.arg(offset);
        }
        title = u"Read "_s + (shown.isEmpty() ? u"File"_s : shown) + range;
        kind = u"read"_s;
        if (!file.isEmpty()) {
            locations.append(QJsonObject{{u"path"_s, file}, {u"line"_s, qMax(offset, 1)}});
        }
    } else if (name == u"Edit"_s || name == u"MultiEdit"_s) {
        title = shown.isEmpty() ? u"Edit"_s : u"Edit "_s + shown;
        kind = u"edit"_s;
        const QJsonArray edits = name == u"Edit"_s ? QJsonArray{input} : input.value(u"edits").toArray();
        for (const QJsonValue &edit : edits) {
            const QJsonObject e = edit.toObject();
            content.append(diff(file, e.value(u"old_string").toString(), e.value(u"new_string").toString()));
        }
        if (!file.isEmpty()) {
            locations.append(QJsonObject{{u"path"_s, file}});
        }
    } else if (name == u"Write"_s) {
        title = shown.isEmpty() ? u"Write"_s : u"Write "_s + shown;
        kind = u"edit"_s;
        content.append(diff(file, QJsonValue::Null, input.value(u"content").toString()));
        if (!file.isEmpty()) {
            locations.append(QJsonObject{{u"path"_s, file}});
        }
    } else if (name == u"Grep"_s) {
        title = u"grep \"%1\""_s.arg(input.value(u"pattern").toString());
        if (input.contains(u"path"_s)) {
            title += u' ' + displayPath(input.value(u"path").toString(), cwd);
        }
        kind = u"search"_s;
    } else if (name == u"Glob"_s) {
        title = u"Find `%1`"_s.arg(input.value(u"pattern").toString());
        kind = u"search"_s;
    } else if (name == u"WebFetch"_s) {
        title = u"Fetch "_s + input.value(u"url").toString();
        kind = u"fetch"_s;
    } else if (name == u"WebSearch"_s) {
        title = u"Search \"%1\""_s.arg(input.value(u"query").toString());
        kind = u"fetch"_s;
    } else if (name == u"Task"_s || name == u"Agent"_s) {
        const QString description = input.value(u"description").toString();
        title = description.isEmpty() ? u"Task"_s : description;
        kind = u"think"_s;
    } else if (name == u"TodoWrite"_s) {
        title = u"Update TODOs"_s;
        kind = u"think"_s;
    }
    QJsonObject update{{u"sessionUpdate"_s, u"tool_call"_s},
                       {u"toolCallId"_s, use.value(u"id")},
                       {u"title"_s, title},
                       {u"kind"_s, kind},
                       {u"status"_s, u"pending"_s},
                       {u"rawInput"_s, input},
                       {u"_meta"_s, QJsonObject{{u"claudeCode"_s, QJsonObject{{u"toolName"_s, name}}}}}};
    if (!content.isEmpty()) {
        update.insert(u"content"_s, content);
    }
    if (!locations.isEmpty()) {
        update.insert(u"locations"_s, locations);
    }
    return update;
}

// A tool_result as the tool_call_update that ends its card. An edit's card
// keeps its diff, so only a failed one gets the result's text.
QJsonObject toolResult(const QJsonObject &result, const QHash<QString, QString> &toolNames)
{
    const QString id = result.value(u"tool_use_id").toString();
    const QString name = toolNames.value(id);
    const bool failed = result.value(u"is_error").toBool();
    QJsonObject update{{u"sessionUpdate"_s, u"tool_call_update"_s},
                       {u"toolCallId"_s, id},
                       {u"status"_s, failed ? u"failed"_s : u"completed"_s},
                       {u"_meta"_s, QJsonObject{{u"claudeCode"_s, QJsonObject{{u"toolName"_s, name}}}}}};
    const bool edit = name == u"Edit"_s || name == u"MultiEdit"_s || name == u"Write"_s;
    if (edit && !failed) {
        return update;
    }
    QJsonArray content;
    const QJsonValue body = result.value(u"content");
    const QJsonArray blocks = body.isString() ? QJsonArray{textBlock(body.toString())} : body.toArray();
    for (const QJsonValue &v : blocks) {
        const QJsonObject block = v.toObject();
        const QString type = block.value(u"type").toString();
        if (type == u"text"_s) {
            // Without the reminders Claude Code added for the model, which
            // the adapter leaves out too.
            static const QRegularExpression reminder(u"<system-reminder>.*?</system-reminder>"_s,
                                                     QRegularExpression::DotMatchesEverythingOption);
            QString text = block.value(u"text").toString().remove(reminder).trimmed();
            if (text.isEmpty()) {
                continue;
            }
            if (text.size() > MaxOutputChars) {
                text = text.left(MaxOutputChars) + u"\n…"_s;
            }
            content.append(QJsonObject{{u"type"_s, u"content"_s}, {u"content"_s, textBlock(text)}});
        } else if (type == u"image"_s) {
            const QJsonObject image = imageBlock(block);
            if (!image.isEmpty()) {
                content.append(QJsonObject{{u"type"_s, u"content"_s}, {u"content"_s, image}});
            }
        }
    }
    if (!content.isEmpty()) {
        update.insert(u"content"_s, content);
    }
    return update;
}

QJsonObject chunk(const QString &kind, const QJsonObject &content)
{
    return {{u"sessionUpdate"_s, kind}, {u"content"_s, content}};
}
}

namespace ClaudeHistory
{
Replay afterLastCompaction(const QString &cwd, const QString &sessionId)
{
    Replay replay;
    const QString path = sessionId.isEmpty() ? QString() : transcriptPath(cwd, sessionId);
    if (path.isEmpty()) {
        return replay;
    }
    replay.found = true;
    QList<QByteArray> lines = linesAfterLastCompaction(path, replay.compacted);
    if (lines.size() > MaxEntries) {
        lines = lines.mid(lines.size() - MaxEntries);
        replay.trimmed = true;
    }
    QHash<QString, QString> toolNames; // tool_use id -> tool name
    QSet<QString> seen; // an entry written twice (a retried write) shows once
    for (const QByteArray &line : std::as_const(lines)) {
        const QJsonObject entry = QJsonDocument::fromJson(line).object();
        const QString type = entry.value(u"type").toString();
        if ((type != u"user"_s && type != u"assistant"_s) || entry.value(u"isSidechain").toBool() || entry.value(u"isMeta").toBool()
            || entry.value(u"isCompactSummary").toBool()) {
            continue;
        }
        const QString uuid = entry.value(u"uuid").toString();
        if (!uuid.isEmpty()) {
            if (seen.contains(uuid)) {
                continue;
            }
            seen.insert(uuid);
        }
        const QJsonValue content = entry.value(u"message").toObject().value(u"content");
        if (content.isString()) {
            if (type == u"user"_s) {
                replay.updates.append(chunk(u"user_message_chunk"_s, textBlock(content.toString())));
            } else {
                replay.updates.append(chunk(u"agent_message_chunk"_s, textBlock(content.toString())));
            }
            continue;
        }
        for (const QJsonValue &v : content.toArray()) {
            const QJsonObject block = v.toObject();
            const QString kind = block.value(u"type").toString();
            if (kind == u"text"_s) {
                const QString text = block.value(u"text").toString();
                if (!text.isEmpty()) {
                    replay.updates.append(chunk(type == u"user"_s ? u"user_message_chunk"_s : u"agent_message_chunk"_s, textBlock(text)));
                }
            } else if (kind == u"image"_s && type == u"user"_s) {
                const QJsonObject image = imageBlock(block);
                if (!image.isEmpty()) {
                    replay.updates.append(chunk(u"user_message_chunk"_s, image));
                }
            } else if (kind == u"thinking"_s) {
                const QString text = block.value(u"thinking").toString();
                if (!text.isEmpty()) {
                    replay.updates.append(chunk(u"agent_thought_chunk"_s, textBlock(text)));
                }
            } else if (kind == u"tool_use"_s) {
                toolNames.insert(block.value(u"id").toString(), block.value(u"name").toString());
                replay.updates.append(toolCall(block, cwd));
            } else if (kind == u"tool_result"_s) {
                replay.updates.append(toolResult(block, toolNames));
            }
        }
    }
    return replay;
}
}
