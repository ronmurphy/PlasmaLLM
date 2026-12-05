#include "agentcatalog.h"

#include "agentsession.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>
#include <QSysInfo>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace
{
const auto RegistryUrl = u"https://cdn.agentclientprotocol.com/registry/v1/latest/registry.json"_s;
constexpr qint64 FetchEveryMs = 24 * 60 * 60 * 1000;
constexpr qint64 MaxRegistryBytes = 4 * 1024 * 1024;
constexpr int FetchTimeoutMs = 20000;

// The agents this app is being made to work with, in this order after
// Claude; the rest of the registry follows by name.
const QStringList Featured{u"codex-acp"_s, u"github-copilot-cli"_s, u"antigravity-acp"_s};
// Tried with a real account: the sign-in, the app's tools, reopening chats
// (Codex on 2026-11-27, with a ChatGPT account; Antigravity on 2026-11-28,
// its tools through plasmallm-mcp-bridge).
const QStringList Tested{u"claude-acp"_s, u"codex-acp"_s, u"antigravity-acp"_s};

// Agents whose download differs from the program the user installs, which
// speaks ACP as well: Antigravity's download is an ACP server of its own, its
// CLI has `agy acp` (as Zed and JetBrains run it).
const QHash<QString, QStringList> InstalledInstead{
    {u"antigravity-acp"_s, {u"agy"_s, u"acp"_s}},
};

// The registry's name for this computer: "linux-x86_64", "darwin-aarch64",
// "windows-x86_64".
QString platformKey()
{
    const QString kernel = QSysInfo::kernelType();
    const QString os = kernel == u"winnt"_s ? u"windows"_s : kernel;
    const QString cpu = QSysInfo::currentCpuArchitecture();
    return os + u'-' + (cpu == u"arm64"_s ? u"aarch64"_s : cpu);
}

bool plainId(const QString &id)
{
    static const QRegularExpression pattern(u"^[A-Za-z0-9][A-Za-z0-9._-]{0,63}$"_s);
    return pattern.match(id).hasMatch();
}

// A word for QProcess::splitCommand, which AgentSession uses.
QString word(QString text)
{
    if (!text.isEmpty() && !text.contains(QRegularExpression(u"[\\s\"]"_s))) {
        return text;
    }
    return u"\""_s + text.replace(u"\""_s, u"\"\"\""_s) + u"\""_s;
}

QString localPath()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + u"/plasmallm/agents.json"_s;
}
}

QString AgentCatalog::defaultId()
{
    return u"claude-acp"_s;
}

AgentCatalog::AgentCatalog(QObject *parent)
    : QObject(parent)
{
    // No network here: the registry is fetched only when the list is wanted.
    load();
}

AgentCatalog::~AgentCatalog() = default;

QString AgentCatalog::cachePath()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + u"/plasmallm/acp-registry.json"_s;
}

void AgentCatalog::setDefaultCommand(const QString &command)
{
    if (command == m_defaultCommand) {
        return;
    }
    m_defaultCommand = command;
    Q_EMIT defaultCommandChanged();
}

void AgentCatalog::load()
{
    m_agents.clear();
    const QString override = qEnvironmentVariable("PLASMALLM_AGENT_REGISTRY");
    QStringList sources;
    if (!override.isEmpty()) {
        sources << override;
    } else {
        sources << cachePath() << u":/plasmallm/agents/registry.json"_s;
    }
    for (const QString &path : std::as_const(sources)) {
        QFile file(path);
        if (file.open(QIODevice::ReadOnly)) {
            readRegistry(file.read(MaxRegistryBytes));
        }
        if (!m_agents.isEmpty()) {
            break;
        }
    }

    // Claude is the default, run by the setting's command, not the registry's.
    auto claude = std::find_if(m_agents.begin(), m_agents.end(), [](const Agent &a) {
        return a.id == defaultId();
    });
    if (claude == m_agents.end()) {
        Agent agent;
        agent.id = defaultId();
        agent.name = u"Claude Agent"_s;
        agent.description = u"Anthropic's Claude Code"_s;
        m_agents.prepend(agent);
        claude = m_agents.begin();
    }
    claude->kind = u"default"_s;
    claude->package.clear();
    claude->args.clear();

    readLocal(localPath());

    std::stable_sort(m_agents.begin(), m_agents.end(), [this](const Agent &a, const Agent &b) {
        const int ra = rank(a);
        const int rb = rank(b);
        return ra != rb ? ra < rb : a.name.compare(b.name, Qt::CaseInsensitive) < 0;
    });
    Q_EMIT agentsChanged();
}

void AgentCatalog::readRegistry(const QByteArray &json)
{
    const QJsonArray list = QJsonDocument::fromJson(json).object().value(u"agents").toArray();
    for (const QJsonValue &value : list) {
        const QJsonObject entry = value.toObject();
        Agent agent;
        agent.id = entry.value(u"id").toString();
        agent.name = entry.value(u"name").toString().simplified().left(80);
        if (!plainId(agent.id) || agent.name.isEmpty() || find(agent.id)) {
            continue;
        }
        agent.version = entry.value(u"version").toString().left(40);
        agent.description = entry.value(u"description").toString().simplified().left(300);
        agent.website = entry.value(u"website").toString(entry.value(u"repository").toString());
        agent.icon = entry.value(u"icon").toString();
        const QJsonObject distribution = entry.value(u"distribution").toObject();
        for (const QString &kind : {u"npx"_s, u"uvx"_s}) {
            const QJsonObject how = distribution.value(kind).toObject();
            if (!how.value(u"package").toString().isEmpty()) {
                agent.kind = kind;
                agent.package = how.value(u"package").toString();
                for (const QJsonValue &arg : how.value(u"args").toArray()) {
                    agent.args.append(arg.toString());
                }
                break;
            }
        }
        if (agent.kind.isEmpty() && distribution.contains(u"binary")) {
            agent.kind = u"binary"_s;
            // Its program for this computer, by name, in case the user has it
            // installed: "./dist-package/cursor-agent" → cursor-agent.
            const QJsonObject here = distribution.value(u"binary").toObject().value(platformKey()).toObject();
            QString program = QFileInfo(here.value(u"cmd").toString()).fileName();
            if (program.endsWith(u".exe"_s, Qt::CaseInsensitive)) {
                program.chop(4);
            }
            agent.program = plainId(program) ? program : QString();
            for (const QJsonValue &arg : here.value(u"args").toArray()) {
                agent.args.append(arg.toString());
            }
        }
        if (!agent.kind.isEmpty()) {
            m_agents.append(agent);
        }
    }
}

// {"agents": [{"id": "my-agent", "name": "My agent", "description": "…",
// "command": "my-agent --acp"}]}: the user's own agents, or another way to
// run one of the registry's (the same id replaces it).
void AgentCatalog::readLocal(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return;
    }
    const QJsonArray list = QJsonDocument::fromJson(file.read(MaxRegistryBytes)).object().value(u"agents").toArray();
    for (const QJsonValue &value : list) {
        const QJsonObject entry = value.toObject();
        Agent agent;
        agent.id = entry.value(u"id").toString();
        agent.commandLine = entry.value(u"command").toString().trimmed();
        if (!plainId(agent.id) || agent.id == defaultId() || agent.commandLine.isEmpty()) {
            continue;
        }
        agent.name = entry.value(u"name").toString(agent.id).simplified().left(80);
        agent.description = entry.value(u"description").toString().simplified().left(300);
        agent.kind = u"command"_s;
        agent.local = true;
        m_agents.removeIf([&agent](const Agent &a) {
            return a.id == agent.id;
        });
        m_agents.append(agent);
    }
}

const AgentCatalog::Agent *AgentCatalog::find(const QString &id) const
{
    for (const Agent &agent : m_agents) {
        if (agent.id == id) {
            return &agent;
        }
    }
    return nullptr;
}

int AgentCatalog::rank(const Agent &agent) const
{
    if (agent.kind == u"default"_s) {
        return 0;
    }
    if (const qsizetype at = Featured.indexOf(agent.id); at >= 0) {
        return 1 + int(at);
    }
    return agent.local ? 10 : 100;
}

bool AgentCatalog::ready(const Agent &agent, QString *why) const
{
    QString problem;
    if (agent.kind == u"npx"_s && AgentSession::findProgram(u"npx"_s).isEmpty()) {
        problem = u"%1 needs Node.js (its npx command), which isn't installed."_s.arg(agent.name);
    } else if (agent.kind == u"uvx"_s && AgentSession::findProgram(u"uvx"_s).isEmpty()) {
        problem = u"%1 needs uv (its uvx command), which isn't installed."_s.arg(agent.name);
    } else if (agent.kind == u"binary"_s && installedCommand(agent).isEmpty()) {
        const QString own = InstalledInstead.contains(agent.id) ? InstalledInstead.value(agent.id).first() : agent.program;
        problem = own.isEmpty() ? u"%1 is a download of its own, which Plasma LLM can't install yet."_s.arg(agent.name)
                                : u"%1 is a download of its own, which Plasma LLM can't install yet. Installing its own “%2” "
                                  "command works too: Plasma LLM then runs that."_s.arg(agent.name, own);
    } else if (agent.kind == u"command"_s) {
        const QStringList parts = QProcess::splitCommand(agent.commandLine);
        if (parts.isEmpty() || AgentSession::findProgram(parts.first()).isEmpty()) {
            problem = u"%1's command, “%2”, isn't installed."_s.arg(agent.name, parts.value(0));
        }
    }
    if (why) {
        *why = problem;
    }
    return problem.isEmpty();
}

QString AgentCatalog::commandOf(const Agent &agent) const
{
    QStringList parts;
    if (agent.kind == u"default"_s) {
        return m_defaultCommand;
    }
    if (agent.kind == u"command"_s) {
        return agent.commandLine;
    }
    if (agent.kind == u"npx"_s) {
        // -y: npx would ask before installing, with no terminal to answer.
        parts << u"npx"_s << u"-y"_s << word(agent.package);
    } else if (agent.kind == u"uvx"_s) {
        parts << u"uvx"_s << word(agent.package);
    } else if (agent.kind == u"binary"_s) {
        return installedCommand(agent);
    } else {
        return {};
    }
    for (const QString &arg : agent.args) {
        parts << word(arg);
    }
    return parts.join(u' ');
}

QString AgentCatalog::installedCommand(const Agent &agent) const
{
    QStringList parts;
    if (const auto known = InstalledInstead.constFind(agent.id); known != InstalledInstead.cend()) {
        parts = *known;
    } else if (!agent.program.isEmpty()) {
        parts = QStringList{agent.program} + agent.args;
    }
    if (parts.isEmpty() || AgentSession::findProgram(parts.first()).isEmpty()) {
        return {};
    }
    for (QString &part : parts) {
        part = word(part);
    }
    return parts.join(u' ');
}

QJsonObject AgentCatalog::json(const Agent &agent) const
{
    QString why;
    QJsonObject out{
        {u"id"_s, agent.id},
        {u"name"_s, agent.name},
        {u"kind"_s, agent.kind},
        {u"ready"_s, ready(agent, &why)},
        {u"tested"_s, Tested.contains(agent.id)},
        {u"featured"_s, rank(agent) < 10},
        {u"isDefault"_s, agent.kind == u"default"_s},
    };
    const auto add = [&out](const QString &key, const QString &value) {
        if (!value.isEmpty()) {
            out.insert(key, value);
        }
    };
    add(u"version"_s, agent.version);
    add(u"description"_s, agent.description);
    add(u"website"_s, agent.website);
    add(u"icon"_s, agent.icon);
    add(u"why"_s, why);
    return out;
}

QVariantList AgentCatalog::agents() const
{
    QVariantList out;
    for (const Agent &agent : m_agents) {
        out.append(json(agent).toVariantMap());
    }
    return out;
}

QJsonArray AgentCatalog::agentsJson() const
{
    QJsonArray out;
    for (const Agent &agent : m_agents) {
        out.append(json(agent));
    }
    return out;
}

bool AgentCatalog::has(const QString &id) const
{
    return find(id) != nullptr;
}

QString AgentCatalog::name(const QString &id) const
{
    const Agent *agent = find(id);
    return agent ? agent->name : QString();
}

QString AgentCatalog::command(const QString &id) const
{
    const Agent *agent = find(id);
    return agent ? commandOf(*agent) : QString();
}

QString AgentCatalog::problem(const QString &id) const
{
    const Agent *agent = find(id);
    if (!agent) {
        return u"Plasma LLM doesn't know the agent “%1”."_s.arg(id);
    }
    QString why;
    ready(*agent, &why);
    return why;
}

void AgentCatalog::refresh(bool force)
{
    load();
    if (!qEnvironmentVariableIsEmpty("PLASMALLM_AGENT_REGISTRY") || m_reply) {
        return;
    }
    const QFileInfo cache(cachePath());
    if (!force && cache.exists() && cache.lastModified().msecsTo(QDateTime::currentDateTime()) < FetchEveryMs) {
        return;
    }
    if (!m_network) {
        m_network = new QNetworkAccessManager(this);
    }
    QNetworkRequest request{QUrl(RegistryUrl)};
    request.setTransferTimeout(FetchTimeoutMs);
    request.setHeader(QNetworkRequest::UserAgentHeader, u"PlasmaLLM"_s);
    m_reply = m_network->get(request);
    QNetworkReply *reply = m_reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        fetched(reply);
    });
}

void AgentCatalog::fetched(QNetworkReply *reply)
{
    reply->deleteLater();
    if (reply->error() != QNetworkReply::NoError) {
        return; // the copy we have stays
    }
    const QByteArray body = reply->read(MaxRegistryBytes + 1);
    if (body.size() > MaxRegistryBytes || QJsonDocument::fromJson(body).object().value(u"agents").toArray().isEmpty()) {
        return;
    }
    QDir().mkpath(QFileInfo(cachePath()).absolutePath());
    QSaveFile file(cachePath());
    if (file.open(QIODevice::WriteOnly) && file.write(body) == body.size()) {
        file.commit();
    }
    load();
}
