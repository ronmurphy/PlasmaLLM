#include "tokenlog.h"
#include "toolnames.h"

#include <QBuffer>
#include <QDate>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QStandardPaths>

using namespace Qt::StringLiterals;

namespace
{
// Day files older than this go when a new day's file starts.
constexpr int KeepDays = 400;

// A result's text and pictures: a string, an array of content blocks (the
// API's tool_result, ACP's content), or anything else by its JSON's size.
void measure(const QJsonValue &value, qint64 *chars, int *images, qint64 *imageTokens)
{
    if (value.isString()) {
        *chars += value.toString().size();
        return;
    }
    if (value.isArray()) {
        for (const QJsonValue &item : value.toArray()) {
            measure(item, chars, images, imageTokens);
        }
        return;
    }
    if (!value.isObject()) {
        return;
    }
    const QJsonObject block = value.toObject();
    const QString type = block.value(u"type").toString();
    if (type == u"text"_s) {
        *chars += block.value(u"text").toString().size();
    } else if (type == u"image"_s) {
        // The API's {source: {data}}, ACP's {data}.
        const QString data = block.contains(u"source"_s) ? block.value(u"source").toObject().value(u"data").toString()
                                                         : block.value(u"data").toString();
        ++*images;
        *imageTokens += TokenLog::imageTokens(data.toLatin1());
    } else if (type == u"content"_s) {
        measure(block.value(u"content"), chars, images, imageTokens); // ACP's wrapper
    } else if (type == u"diff"_s || type == u"terminal"_s) {
        // What a card shows (a diff; a terminal, measured by its output),
        // not what the model got.
    } else {
        *chars += QJsonDocument(block).toJson(QJsonDocument::Compact).size();
    }
}

QString dayFile(const QDate &day)
{
    return TokenLog::folder() + u'/' + day.toString(Qt::ISODate) + u".jsonl"_s;
}

void pruneOldDays()
{
    const QDate oldest = QDate::currentDate().addDays(-KeepDays);
    const QDir dir(TokenLog::folder());
    for (const QString &name : dir.entryList({u"*.jsonl"_s}, QDir::Files)) {
        const QDate day = QDate::fromString(name.chopped(6), Qt::ISODate);
        if (day.isValid() && day < oldest) {
            QFile::remove(dir.filePath(name));
        }
    }
}

QJsonObject countsOf(const QJsonObject &usage)
{
    // ACP's usage: inputTokens leaves out the cache's (the API's way), and
    // thoughtTokens is kept separate from outputTokens as the agent reports it.
    // The adapter's `_meta.quota` counts name cache reads as codex-acp does,
    // cachedInputTokens.
    QJsonObject out;
    for (const auto &[from, to] : {std::pair{u"inputTokens"_s, u"input"_s},
                                   std::pair{u"outputTokens"_s, u"output"_s},
                                   std::pair{u"thoughtTokens"_s, u"thought"_s},
                                   std::pair{u"cachedReadTokens"_s, u"cacheRead"_s},
                                   std::pair{u"cachedInputTokens"_s, u"cacheRead"_s},
                                   std::pair{u"cachedWriteTokens"_s, u"cacheWrite"_s}}) {
        if (usage.value(from).isDouble()) {
            out.insert(to, usage.value(from).toInteger());
        }
    }
    return out;
}
} // namespace

QString TokenLog::folder()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + u"/plasmallm/tokens"_s;
}

qint64 TokenLog::imageTokens(const QByteArray &base64)
{
    QByteArray data = QByteArray::fromBase64(base64);
    QBuffer buffer(&data);
    buffer.open(QIODevice::ReadOnly);
    const QSize size = QImageReader(&buffer).size();
    if (size.isEmpty()) {
        return 0;
    }
    // Anthropic's rule of thumb: width × height / 750, once the picture is
    // scaled to fit 1568 pixels on its long side.
    const double scale = std::min(1.0, 1568.0 / std::max(size.width(), size.height()));
    return qRound64(size.width() * scale * size.height() * scale / 750.0);
}

void TokenLog::chatOpened(bool fresh)
{
    m_cost = fresh ? 0 : -1;
    m_costAtStart = m_cost;
    m_compactionUnpaid = false;
}

void TokenLog::turnStarted(const QString &by, const QString &command)
{
    m_by = by;
    m_command = command;
    m_timer.start();
    m_calls.clear();
    m_tools.clear();
    m_toolsAfter.clear();
    m_subagentTools.clear();
    m_compactedInTurn = false;
    m_compaction = {};
    m_costAtStart = m_cost;
}

void TokenLog::addToTurn(const Call &call, qint64 chars, int images, qint64 imageTokens, int calls)
{
    for (Tools *tools : {&m_tools, &m_toolsAfter, &m_subagentTools}) {
        if ((tools == &m_subagentTools) != call.subagent || (tools == &m_toolsAfter && !m_compactedInTurn)) {
            continue;
        }
        ToolUse &use = (*tools)[call.name];
        use.calls += calls;
        use.chars += chars;
        use.images += images;
        use.imageTokens += imageTokens;
    }
}

void TokenLog::toolUpdate(const QJsonObject &update)
{
    const QString id = update.value(u"toolCallId").toString();
    if (id.isEmpty()) {
        return;
    }
    const QJsonObject meta = update.value(u"_meta").toObject();
    const QJsonObject claude = meta.value(u"claudeCode").toObject();
    const QString name = ToolNames::toolCallName(update);
    // Claude's compaction: the context starts over, so what tools added
    // before it is gone from it.
    if (name == u"compact"_s) {
        const QJsonObject facts = update.value(u"rawOutput").toObject();
        if (facts.value(u"preTokens").isDouble()) {
            const QString trigger = facts.value(u"trigger").toString();
            m_compaction = QJsonObject{
                {u"by"_s, trigger == u"automatic"_s || trigger == u"idle"_s ? u"agent"_s : m_by == u"compaction"_s ? u"app"_s : u"command"_s},
                {u"before"_s, facts.value(u"preTokens").toInteger()},
                {u"after"_s, facts.value(u"postTokens").toInteger()},
                {u"ms"_s, facts.value(u"durationMs").toInteger()},
            };
            m_compactedInTurn = true;
            m_toolsAfter.clear();
        }
        return;
    }
    const bool isNew = !m_calls.contains(id);
    Call &call = m_calls[id];
    call.subagent = call.subagent || !claude.value(u"parentToolUseId").toString().isEmpty();
    if (!name.isEmpty()) {
        call.name = name;
    } else if (call.name.isEmpty()) {
        // Other agents without a tool name: the kind of tool (read, edit, execute…).
        call.name = update.value(u"kind").toString(u"other"_s);
    }
    if (update.contains(u"rawOutput"_s)) {
        call.raw = 0;
        call.rawImages = 0;
        call.rawImageTokens = 0;
        measure(update.value(u"rawOutput"), &call.raw, &call.rawImages, &call.rawImageTokens);
    }
    if (update.value(u"content").isArray()) {
        call.content = 0;
        call.contentImages = 0;
        call.contentImageTokens = 0;
        measure(update.value(u"content"), &call.content, &call.contentImages, &call.contentImageTokens);
    }
    // A command's output, all of it or what's new.
    if (const QJsonObject output = meta.value(u"terminal_output").toObject(); !output.isEmpty()) {
        call.terminal = output.value(u"data").toString().size();
    }
    if (const QJsonObject delta = meta.value(u"terminal_output_delta").toObject(); !delta.isEmpty()) {
        call.terminal += delta.value(u"data").toString().size();
    }
    // The raw result, as the model got it, when the agent sends it; else
    // what it shows.
    const bool raw = call.raw >= 0;
    const qint64 chars = (raw ? call.raw : std::max<qint64>(call.content, 0)) + call.terminal;
    const int images = raw ? call.rawImages : call.contentImages;
    const qint64 imageTokens = raw ? call.rawImageTokens : call.contentImageTokens;
    addToTurn(call, chars - call.addedChars, images - call.addedImages, imageTokens - call.addedImageTokens, isNew ? 1 : 0);
    call.addedChars = chars;
    call.addedImages = images;
    call.addedImageTokens = imageTokens;
}

void TokenLog::recordCompaction(const QString &by, qint64 before, qint64 after, qint64 ms)
{
    if (!m_compaction.isEmpty()) {
        return; // already recorded from a compact tool call
    }
    m_compaction = QJsonObject{
        {u"by"_s, by},
        {u"before"_s, before},
        {u"after"_s, after},
        {u"ms"_s, ms},
    };
    m_compactedInTurn = true;
    m_toolsAfter.clear();
}

void TokenLog::costReported(double amount)
{
    m_cost = amount;
}

void TokenLog::turnEnded(const QString &project, const QString &chat, const QString &agent, const QString &stopReason,
                         qint64 context, const QJsonObject &result)
{
    if (chat.isEmpty()) {
        return;
    }
    QJsonObject line{
        {u"at"_s, QDateTime::currentDateTime().toString(Qt::ISODate)},
        {u"project"_s, project},
        {u"chat"_s, chat},
        {u"agent"_s, agent},
        {u"by"_s, m_by.isEmpty() ? u"person"_s : m_by},
        {u"stop"_s, stopReason},
    };
    // A command the agent may answer by itself, without the model (Remote
    // Control's, turned back on after a restart).
    if (!m_command.isEmpty()) {
        line.insert(u"command"_s, m_command);
    }
    if (m_timer.isValid()) {
        line.insert(u"ms"_s, m_timer.elapsed());
    }
    if (context > 0) {
        line.insert(u"context"_s, context);
    }
    const QJsonObject counts = countsOf(result.value(u"usage").toObject());
    for (auto it = counts.begin(); it != counts.end(); ++it) {
        line.insert(it.key(), it.value());
    }
    // Claude's split by model: subagents, compaction and Claude Code's own
    // small calls too, so the models can add up to more than the turn's
    // counts (which are the main loop's).
    QJsonObject models;
    for (const QJsonValue &entry : result.value(u"_meta").toObject().value(u"quota").toObject().value(u"model_usage").toArray()) {
        const QJsonObject model = entry.toObject();
        if (!model.value(u"model").toString().isEmpty()) {
            models.insert(model.value(u"model").toString(), countsOf(model.value(u"token_count").toObject()));
        }
    }
    if (!models.isEmpty()) {
        line.insert(u"models"_s, models);
    }
    // The turn's cost, as the change in the chat's running total. Without a
    // total from before the turn (the first turn of a reopened chat), only the
    // chat's total so far, under its own name.
    if (m_cost >= 0) {
        if (m_costAtStart >= 0 && m_cost >= m_costAtStart) {
            const double cost = std::round((m_cost - m_costAtStart) * 10000) / 10000;
            line.insert(u"cost"_s, cost);
            // A compaction's cost comes with the next turn that costs
            // anything: that turn's line says so, so a chart can move it back.
            if (m_compactionUnpaid && cost > 0) {
                line.insert(u"costIncludesCompaction"_s, true);
                m_compactionUnpaid = false;
            }
            if (m_by == u"compaction"_s && cost == 0) {
                m_compactionUnpaid = true;
            }
        } else {
            line.insert(u"costTotal"_s, std::round(m_cost * 10000) / 10000);
        }
        m_costAtStart = m_cost;
    }
    if (!m_compaction.isEmpty()) {
        line.insert(u"compaction"_s, m_compaction);
    }
    if (!m_tools.isEmpty()) {
        line.insert(u"tools"_s, toJson(m_tools));
    }
    if (m_compactedInTurn && !m_toolsAfter.isEmpty()) {
        line.insert(u"toolsAfter"_s, toJson(m_toolsAfter));
    }
    if (!m_subagentTools.isEmpty()) {
        line.insert(u"subagentTools"_s, toJson(m_subagentTools));
    }
    m_by.clear();
    m_command.clear();
    m_timer.invalidate();
    m_calls.clear();
    m_tools.clear();
    m_toolsAfter.clear();
    m_subagentTools.clear();
    m_compactedInTurn = false;
    m_compaction = {};

    if (!QDir().mkpath(folder())) {
        return;
    }
    QFile file(dayFile(QDate::currentDate()));
    const bool fresh = !file.exists();
    if (file.open(QIODevice::Append | QIODevice::Text)) {
        file.write(QJsonDocument(line).toJson(QJsonDocument::Compact) + '\n');
    }
    if (fresh) {
        pruneOldDays();
    }
}

QList<QJsonObject> TokenLog::chatLines(const QString &chat, int days)
{
    QList<QJsonObject> lines;
    if (chat.isEmpty()) {
        return lines;
    }
    const QDate today = QDate::currentDate();
    for (int back = days - 1; back >= 0; --back) {
        QFile file(dayFile(today.addDays(-back)));
        if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
            continue;
        }
        while (!file.atEnd()) {
            const QByteArray text = file.readLine();
            // Cheap first: most lines are other chats'.
            if (!text.contains(chat.toUtf8())) {
                continue;
            }
            const QJsonObject line = QJsonDocument::fromJson(text).object();
            if (line.value(u"chat").toString() == chat) {
                lines.append(line);
            }
        }
    }
    return lines;
}

TokenLog::Tools TokenLog::toolsSinceCompaction(const QList<QJsonObject> &lines, bool *compactionFound)
{
    Tools tools;
    bool found = false;
    for (auto it = lines.crbegin(); it != lines.crend() && !found; ++it) {
        found = it->contains(u"compaction"_s);
        add(tools, fromJson(it->value(found ? u"toolsAfter" : u"tools").toObject()));
    }
    if (compactionFound) {
        *compactionFound = found;
    }
    return tools;
}

void TokenLog::add(Tools &into, const Tools &from)
{
    for (auto it = from.cbegin(); it != from.cend(); ++it) {
        ToolUse &use = into[it.key()];
        use.calls += it->calls;
        use.chars += it->chars;
        use.images += it->images;
        use.imageTokens += it->imageTokens;
    }
}

QJsonObject TokenLog::toJson(const Tools &tools)
{
    QJsonObject out;
    for (auto it = tools.cbegin(); it != tools.cend(); ++it) {
        QJsonObject use{{u"calls"_s, it->calls}, {u"chars"_s, it->chars}};
        if (it->images > 0) {
            use.insert(u"images"_s, it->images);
            use.insert(u"imageTokens"_s, it->imageTokens);
        }
        out.insert(it.key(), use);
    }
    return out;
}

TokenLog::Tools TokenLog::fromJson(const QJsonObject &json)
{
    Tools tools;
    for (auto it = json.begin(); it != json.end(); ++it) {
        const QJsonObject use = it.value().toObject();
        tools.insert(it.key(),
                     ToolUse{use.value(u"calls").toInt(), use.value(u"chars").toInteger(), use.value(u"images").toInt(),
                             use.value(u"imageTokens").toInteger()});
    }
    return tools;
}
