// What the agent is doing, in one word, for the devices' pixel people
// (companion protocol 9: _plasmallm/state's `tabs`). Phone access sends it
// for every tab, at most once a second.

#include "agentsession.h"
#include "pixelpeople.h"
#include "pixelsprites.h"
#include "toolnames.h"

#include <QFileInfo>
#include <QJsonArray>
#include <QRegularExpression>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace
{
constexpr int MaxDetail = 80;

// MCP tools ("mcp__<server>__<tool>", Claude's adapter from 0.119 "<server>:
// <tool>", or Antigravity's "Run mcp_<server>_<tool>"): "tool · server" reads better.
QString readableTitle(const QString &title)
{
    QString text = title.simplified();
    static const QRegularExpression named(u"^([A-Za-z0-9_.-]+): ([A-Za-z0-9_-]+)$"_s);
    if (const auto [server, tool] = ToolNames::splitMcpToolName(text); !server.isEmpty()) {
        text = QString(tool).replace(u'_', u' ') + u" · "_s + server;
    } else if (const QRegularExpressionMatch m = named.match(text); m.hasMatch()) {
        text = m.captured(2).replace(u'_', u' ') + u" · "_s + m.captured(1);
    }
    return text.size() > MaxDetail ? text.left(MaxDetail - 1) + u'…' : text;
}

// Whether a tool, by the agent's name for it or its title, is `name` (an MCP
// tool's "mcp__<server>__<name>" or "mcp_<server>_<name>" included).
bool isToolName(const QString &toolName, const QString &title, const QString &name)
{
    if (toolName == name || toolName.endsWith(u"__"_s + name) || title.endsWith(u"__"_s + name)) {
        return true;
    }
    return ToolNames::splitMcpToolName(toolName).second == name || ToolNames::splitMcpToolName(title).second == name;
}

// ACP's tool kinds that say what a tool does.
const QStringList &toolKinds()
{
    static const QStringList kinds{u"read"_s, u"edit"_s, u"delete"_s, u"move"_s, u"search"_s, u"execute"_s, u"fetch"_s, u"think"_s};
    return kinds;
}

// Whether a path is a picture, or the pixel people's sprite file.
bool isPicture(const QString &path)
{
    static const QStringList pictures{u"png"_s, u"jpg"_s, u"jpeg"_s, u"gif"_s, u"webp"_s, u"svg"_s, u"bmp"_s, u"ico"_s};
    QString name = path.mid(std::max(path.lastIndexOf(u'/'), path.lastIndexOf(u'\\')) + 1).toLower();
    const qsizetype dot = name.lastIndexOf(u'.');
    return name == u"sprites.txt"_s || (dot >= 0 && pictures.contains(name.mid(dot + 1)));
}

// Whether a tool call is making art, by DroidACP's rule (Activity.isArt), so
// every screen draws it alike: an edit of a picture or of a sprites.txt (in
// its paths or its title), a tool whose kind says nothing named for making
// pictures, or pixel_person. Reading a picture isn't, and "Edit image.py"
// stays an edit.
bool isArt(const QString &toolName, const QString &title, const QString &kind, const QStringList &paths)
{
    if (kind == u"edit"_s) {
        QStringList files = paths;
        for (const QString &word : title.split(u' ', Qt::SkipEmptyParts)) {
            QString file = word;
            while (!file.isEmpty() && QStringView(u"`\"'").contains(file.front())) {
                file.remove(0, 1);
            }
            while (!file.isEmpty() && QStringView(u"`\"'").contains(file.back())) {
                file.chop(1);
            }
            files.append(file);
        }
        return std::any_of(files.cbegin(), files.cend(), isPicture);
    }
    if (toolKinds().contains(kind)) {
        return false;
    }
    // The MCP tool's own part of "mcp__<server>__<tool>" or "mcp_<server>_<tool>",
    // else the whole name.
    QString tool = toolName.isEmpty() ? title.trimmed() : toolName;
    if (const auto [server, mcpTool] = ToolNames::splitMcpToolName(tool); !mcpTool.isEmpty()) {
        tool = mcpTool;
    }
    if (tool.compare(u"pixel_person"_s, Qt::CaseInsensitive) == 0) {
        return true;
    }
    QString name;
    for (const QChar c : tool.toLower()) {
        if (c.isLetterOrNumber()) {
            name.append(c);
        }
    }
    static const QStringList pictureTools{u"generateimage"_s, u"imagegen"_s, u"createimage"_s, u"texttoimage"_s, u"editimage"_s};
    return std::any_of(pictureTools.cbegin(), pictureTools.cend(), [&name](const QString &word) {
        return name.contains(word);
    });
}
}

void AgentSession::trackTool(const QJsonObject &update, bool isNew)
{
    const QString id = update.value(u"toolCallId").toString();
    const QString status = update.value(u"status").toString();
    auto it = std::find_if(m_activeTools.begin(), m_activeTools.end(), [&id](const ActiveTool &tool) {
        return tool.id == id;
    });
    if (status == u"completed"_s || status == u"failed"_s) {
        if (it != m_activeTools.end()) {
            m_activeTools.erase(it);
        }
    } else if (m_status == Prompting) {
        if (it == m_activeTools.end()) {
            if (!isNew && status.isEmpty()) {
                return; // an update to a tool that already finished
            }
            m_activeTools.append(ActiveTool{id, {}, {}, {}, {}});
            it = std::prev(m_activeTools.end());
        }
        if (update.value(u"kind").isString()) {
            it->kind = update.value(u"kind").toString();
        }
        if (update.value(u"title").isString()) {
            it->title = update.value(u"title").toString();
        }
        const QString name = ToolNames::toolCallName(update);
        if (!name.isEmpty()) {
            it->name = name;
        }
        if (update.value(u"locations").isArray() || update.value(u"rawInput").isObject()) {
            QStringList paths;
            for (const QJsonValue &location : update.value(u"locations").toArray()) {
                paths.append(location.toObject().value(u"path").toString());
            }
            const QJsonObject input = update.value(u"rawInput").toObject();
            for (const QString &key : {u"file_path"_s, u"path"_s, u"filePath"_s, u"Path"_s}) {
                if (input.value(key).isString()) {
                    paths.append(input.value(key).toString());
                }
            }
            paths.removeAll(QString());
            if (!paths.isEmpty()) {
                it->paths = paths;
            }
        }
    }
    updateActivity();
}

QString AgentSession::activity() const
{
    switch (m_status) {
    case Stopped:
        return u"stopped"_s;
    case Error:
        return u"error"_s;
    case AuthRequired:
        return u"signin"_s;
    case Starting:
    case Initializing:
    case CreatingSession:
        return u"starting"_s;
    case Ready:
        return m_wake ? u"waiting"_s : u"idle"_s;
    case Prompting:
        break;
    }
    if (m_statusMessage == u"Stopping…"_s) {
        return u"stopping"_s;
    }
    if (pendingPermissionCount() > 0) {
        return u"permission"_s;
    }
    if (!m_activeTools.isEmpty()) {
        const ActiveTool &tool = m_activeTools.last();
        if (tool.name == u"Task"_s || tool.name == u"Agent"_s || tool.name == u"invoke_subagent"_s) {
            return u"subagent"_s;
        }
        if (isToolName(tool.name, tool.title, u"note_send"_s)) {
            return u"note"_s; // only that a note went out, never what it says
        }
        if (ToolNames::splitMcpToolName(tool.name).first == u"tablet"_s || ToolNames::splitMcpToolName(tool.title).first == u"tablet"_s) {
            return u"tablet"_s;
        }
        if (isArt(tool.name, tool.title, tool.kind, tool.paths)) {
            return u"art"_s;
        }
        return toolKinds().contains(tool.kind) ? tool.kind : u"tool"_s;
    }
    return m_lastChunk == u"message"_s ? u"replying"_s : u"thinking"_s;
}

QString AgentSession::activityDetail() const
{
    if (m_status != Prompting || m_activeTools.isEmpty() || m_statusMessage == u"Stopping…"_s) {
        return {};
    }
    const ActiveTool &tool = m_activeTools.last();
    if (isToolName(tool.name, tool.title, u"note_send"_s)) {
        return {}; // the note's own words stay the agents'
    }
    return readableTitle(tool.title);
}

void AgentSession::updateActivity()
{
    const QString now = activity();
    const QString detail = activityDetail();
    if (now != m_shownActivity || detail != m_shownDetail) {
        m_shownActivity = now;
        m_shownDetail = detail;
        Q_EMIT activityChanged();
    }
}

QString AgentSession::modelName() const
{
    for (const QJsonValue &value : m_configOptionsJson) {
        const QJsonObject option = value.toObject();
        if (option.value(u"category").toString() != u"model"_s && option.value(u"id").toString() != u"model"_s) {
            continue;
        }
        const QString current = option.value(u"currentValue").toString();
        // The choice's name ("Opus 5.5"), looking into groups too.
        QJsonArray choices = option.value(u"options").toArray();
        for (qsizetype i = 0; i < choices.size(); ++i) {
            const QJsonObject choice = choices.at(i).toObject();
            if (choice.value(u"options").isArray()) {
                for (const QJsonValue &inner : choice.value(u"options").toArray()) {
                    choices.append(inner);
                }
            } else if (choice.value(u"value").toString() == current) {
                const QString name = choice.value(u"name").toString();
                return (name.isEmpty() ? current : name).left(MaxDetail);
            }
        }
        return current.left(MaxDetail);
    }
    return {};
}

QJsonObject AgentSession::pixelPerson() const
{
    return PixelPeople::person(pixelPersonAgent(), effectiveCwd());
}

QString AgentSession::activityText() const
{
    return PixelSprites::describe(activity());
}

QVariantMap AgentSession::pixelLook() const
{
    // As DroidACP's Strip.kt makes it, so both draw the same person.
    const PixelSprites &sprites = PixelSprites::instance();
    const QString folder = effectiveCwd();
    const QString name = QFileInfo(folder).fileName();
    const QString agentName = pixelPersonAgent();
    const PixelSprites::Look base = sprites.defaultLook(folder, sprites.agentFor(agentName), name.isEmpty() ? QChar() : name.at(0));
    const QJsonObject person = pixelPerson();
    QVariantMap look = PixelSprites::toMap(person.isEmpty() ? base : sprites.chosen(base, person));
    look.insert(u"name"_s, name.isEmpty() ? u"Agent"_s : name);
    look.insert(u"agentLabel"_s, agentName.isEmpty() ? QString() : PixelSprites::agentLabel(agentName));
    return look;
}
