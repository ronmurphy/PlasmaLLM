#include "agentsession.h"
#include "companionapps.h"
#include "agentkeys.h"
#include "allowrules.h"
#include "commandstart.h"
#include "agenttestwindow.h"
#include "appstatus.h"
#include "phonehost.h"
#include "qtmessages.h"
#include "chatmemory.h"
#include "claudehistory.h"
#include "claudesessions.h"
#include "fileutils.h"
#include "jsonrpcpeer.h"
#include "linediff.h"
#include "livesessions.h"
#include "mcpserver.h"
#include "pixelpeople.h"
#include "planusage.h"
#include "chatsearch.h"
#include "journal.h"
#include "codemap/codemap.h"
#include "lsp/manager.h"
#include "lsp/servers.h"
#include "screenshots.h"
#include "testqueue.h"
#include "todolist.h"
#include "toolnames.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QPointer>
#include <QThreadPool>
#include <QJsonDocument>
#include <QLocale>
#include "skilltexts.h"
#include <QMetaMethod>
#include <QPalette>
#include <QBuffer>
#include <QImage>
#include <QImageReader>
#include <QMimeDatabase>
#include <QProcess>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUuid>
#include <QThread>
#include <QUrl>
#include <QVersionNumber>
#include <algorithm>

using namespace Qt::StringLiterals;

namespace
{
constexpr int ProtocolVersion = 1;
// Added to the summary's instructions with every /compact the app sends. What
// comes back by itself is left out, or each summary repeats it.
const QString KeepRulesLine = u"Keep every rule and decision the user gave, in their words, except those in the instruction files "
                              "loaded into every chat (like CLAUDE.md) or in the journal's pinned notes: those come back by "
                              "themselves."_s;
// Skill texts of this many tokens are worth a line after a compaction
// (tellSkillTexts), and as many more are worth another.
constexpr qint64 SkillTextsWorthTelling = 10000;
constexpr int AuthRequiredCode = -32000;
constexpr int ResourceNotFoundCode = -32002;
constexpr int MethodNotFoundCode = -32601;
constexpr int InvalidParamsCode = -32602;
constexpr int InternalErrorCode = -32603;
constexpr int ProcessExitedCode = -32099;
// How many session/update entries a chat keeps for a phone that joins later
// (streamed text is merged per message, so this is a very long chat).
constexpr qsizetype MaxSessionLogEntries = 50000;

constexpr int MaxLogLines = 600;
// A turn from elsewhere with no update for this long has ended (its result
// never came), unless a tool runs; after a Stop, sooner.
const int RemoteTurnQuietMs = qEnvironmentVariableIsSet("PLASMALLM_REMOTE_TURN_QUIET_MS")
    ? qEnvironmentVariableIntValue("PLASMALLM_REMOTE_TURN_QUIET_MS") : 120000;
constexpr int RemoteTurnStopMs = 5000;
constexpr int MaxLogLineLength = 3000;
constexpr qint64 MaxEmbeddedTextBytes = 256 * 1024;
constexpr qint64 MaxImageBytes = 10 * 1024 * 1024;
constexpr int MaxTerminalChars = 200 * 1024;
constexpr int MaxRawJsonChars = 20000;
// A saved chat written to this recently is probably still open somewhere else
// (a terminal, another window); opening it here would start a second copy.
constexpr qint64 OpenElsewhereMs = 2 * 60 * 1000;
constexpr int CloseElsewhereMs = 10000; // for another Claude to exit when asked to
constexpr int MaxSessionListPages = 5;
// Reading transcript tails for the History list is capped to keep it quick.
constexpr int MaxEnrichedSessions = 30;
constexpr qint64 EnrichTailBytes = 256 * 1024;

// MAIN.md (everyAgentInstructionsPath) is copied into the agent's
// instructions up to this size; every chat pays for it.
constexpr qint64 MaxCopiedInstructions = 16 * 1024;

// Sent as the session's system prompt (appended) when the agent supports it,
// so the agent knows what the user can see. Kept short: it is in every turn.
const QString WidgetGuide = u"You are running inside Plasma LLM, a desktop chat window for coding agents. "
                             "The user sees your replies rendered as Markdown, your tool calls as cards (file edits as diffs, "
                             "commands with their output), and a side panel with the project's files, a code and image viewer, "
                             "the files you changed in this chat, the project's to-do list and your plan. File paths you mention can be clicked to open "
                             "them in the viewer, and image files you mention by path (for example `docs/screenshot.png`) are "
                             "shown under your message, so mention the path when you want the user to see an image. Prefer "
                             "paths relative to the project folder."_s;

// The index of the shared tools folder (AgentSession::sharedToolsPath), as
// the app first writes it.
const QString ToolsIndexStart = u"# Tools for every agent\n\n"
                                 "Scripts that Plasma LLM's agents wrote and kept because they're worth using again, in any "
                                 "project. One line each, in this form:\n\n"
                                 "- `name.py ARGUMENTS`: what it does, and what it needs.\n\n"
                                 "Read a script before running it. Add a line when you add a script, and change or remove it "
                                 "when you change or remove the script.\n\n"_s;

// In every chat's instructions and in the welcome tour: tests' leftovers once
// filled /tmp, which is kept in memory on many Linux systems; and a script
// worth using again goes to the shared tools instead of being lost with them.
QString cleanupReminder()
{
    const QString tools = FileUtils().displayPath(AgentSession::sharedToolsPath());
    return u"Please clean up after your tests: once they have been used, found no problems and the code is merged or committed, "
           "delete the files and folders they left behind (in /tmp too, which can be kept in memory and fill up) and stop anything "
           "they started. Leave alone what someone else may still be using. But keep a script worth using again: save it in %1, "
           "the tools every agent shares, with a line in its INDEX.md (the script's name, what it does and its arguments). Look "
           "in that index before writing a script, and read a script before running it."_s.arg(tools);
}

// Places user-level package managers put binaries; a desktop launcher's PATH often lacks them.
QStringList extraSearchDirs()
{
    const QString home = QDir::homePath();
    const QStringList candidates{
        home + u"/.local/bin"_s,
        home + u"/.npm-global/bin"_s,
        home + u"/.bun/bin"_s,
        home + u"/.volta/bin"_s,
        home + u"/.local/share/pnpm"_s,
        home + u"/.cargo/bin"_s,
        u"/usr/local/bin"_s,
    };
    QStringList existing;
    for (const QString &dir : candidates) {
        if (QFileInfo(dir).isDir()) {
            existing.append(dir);
        }
    }
    return existing;
}

QString resolveProgram(const QString &program)
{
    QString path = program;
    if (path.startsWith(u"~/"_s)) {
        path = QDir::homePath() + path.mid(1);
    }
    if (path.contains(u'/')) {
        const QFileInfo info(path);
        return info.isFile() && info.isExecutable() ? info.absoluteFilePath() : QString();
    }
    QString found = QStandardPaths::findExecutable(path);
    if (found.isEmpty()) {
        found = QStandardPaths::findExecutable(path, extraSearchDirs());
    }
    return found;
}

// plasmallm-mcp-bridge (bridge/), which gives an agent that takes MCP servers
// only over stdio the app's tools: next to the window's program, where it's
// installed, or on the PATH.
QString mcpBridgePath()
{
    const QString name = u"plasmallm-mcp-bridge"_s;
    for (const QString &dir : {QCoreApplication::applicationDirPath(), QStringLiteral(PLASMALLM_BIN_DIR)}) {
        if (const QString found = QStandardPaths::findExecutable(name, {dir}); !found.isEmpty()) {
            return found;
        }
    }
    return resolveProgram(name);
}

// The app's instructions (systemPromptText) for an agent that takes no
// systemPrompt (Antigravity's `agy acp`): sent with a chat's first message
// and again after a compaction, which the chat and devices show without them.
const QString InstructionsMarkPrefix = u"<system-reminder>\nPlasma LLM's instructions for this chat"_s;

const QString FirstMessageInstructionsMark =
    InstructionsMarkPrefix + u". This agent takes no system prompt from Plasma LLM, so they "
    "come with the chat's first message; the user doesn't see them."_s;

const QString CompactedInstructionsMark =
    InstructionsMarkPrefix + u", repeated after the compaction (this agent takes no system "
    "prompt from Plasma LLM; the user doesn't see them)."_s;

// The app's own "Always allow" for an agent whose requests have none
// (Antigravity offers only Allow and Deny): answered as Allow, and later
// requests for the same thing are allowed without asking (saved in allow-rules.json).
const QString AllowInChatOption = u"plasmallm-allow-in-chat"_s;
const QString AllowInProjectOption = u"plasmallm-allow-in-project"_s;

struct ChatAllowRule {
    QString exactKey; // a tool by its name, or a command as written (rules saved so before match too)
    QStringList keys; // what "Always allow" saves: exactKey, or a command's starts; empty: not offered
    QStringList labels; // each key's, shown in "Always allowed here" and Settings
    bool byStart = false; // keys are a command's starts, all needed to allow it
    QString menuLabel; // desktop button label before "▾"
    QString chatLabel;
    QString projectLabel;
};

// What "Always allow" covers: a tool by its name; a command by how it starts
// ("git commit …", CommandStart), or only as written when a start would be a
// loose promise (rm, a command substitution); a script written into the
// command gets none, as it never comes again. A request that names neither
// isn't offered it. `restart_app` is never offered "Always allow" at either
// scope: it drops connected devices and restarts every tab.
ChatAllowRule chatAllowRule(const QJsonObject &toolCall, const QString &kind, const QString &ownTool, bool isRestartApp, const QString &folder)
{
    if (isRestartApp) {
        return {};
    }
    const QString name = ToolNames::toolCallName(toolCall);
    const QString title = toolCall.value(u"title").toString().trimmed();
    if (kind == u"execute"_s) {
        QJsonObject input = toolCall.value(u"rawInput").toObject();
        if (input.isEmpty()) {
            input = toolCall.value(u"args").toObject();
        }
        // Prefer the full command from rawInput/args (e.g. Antigravity's
        // CommandLine) over the title, which may be truncated.
        const QString command = ToolNames::toolCommandInput(input).trimmed();
        const QString exact = command.isEmpty() ? title : command;
        if (exact.isEmpty()) {
            return {};
        }
        ChatAllowRule rule;
        rule.exactKey = u"command|"_s + name + u'|' + exact;
        // A title isn't a command: only the real one is read for its start.
        const CommandStart::Result start = command.isEmpty() ? CommandStart::Result{} : CommandStart::analyse(command, folder);
        if (start.kind == CommandStart::Kind::OneOff) {
            return rule;
        }
        if (start.kind == CommandStart::Kind::Starts) {
            for (const QString &each : start.starts) {
                rule.keys.append(u"start|"_s + name + u'|' + each);
                rule.labels.append(each + u" …"_s);
            }
            rule.byStart = true;
            const QString shown = rule.labels.join(u", "_s);
            rule.menuLabel = u"Always allow %1"_s.arg(shown);
            rule.chatLabel = u"Always allow %1 in this chat"_s.arg(shown);
            rule.projectLabel = u"Always allow %1 in this project"_s.arg(shown);
            return rule;
        }
        rule.keys = {rule.exactKey};
        rule.labels = {exact};
        rule.menuLabel = u"Always allow this command"_s;
        rule.chatLabel = u"Always allow this command in this chat"_s;
        rule.projectLabel = u"Always allow this command in this project"_s;
        return rule;
    }
    if (name.isEmpty()) {
        return {};
    }
    // The app's own servers' tools by their short names (note_send, tap).
    QString shown = ownTool;
    if (shown.isEmpty()) {
        const auto [server, tool] = ToolNames::splitMcpToolName(name);
        shown = (server == u"plasmallm"_s || server == u"tablet"_s) ? tool : name;
    }
    const QString key = u"tool|"_s + name;
    return {key,
            {key},
            {shown},
            false,
            u"Always allow %1"_s.arg(shown),
            u"Always allow %1 in this chat"_s.arg(shown),
            u"Always allow %1 in this project"_s.arg(shown)};
}

QString prettyJson(const QJsonValue &value)
{
    QString text;
    if (value.isObject()) {
        if (value.toObject().isEmpty()) {
            return {};
        }
        text = QString::fromUtf8(QJsonDocument(value.toObject()).toJson(QJsonDocument::Indented));
    } else if (value.isArray()) {
        text = QString::fromUtf8(QJsonDocument(value.toArray()).toJson(QJsonDocument::Indented));
    } else if (value.isString()) {
        text = value.toString();
    } else if (value.isBool() || value.isDouble()) {
        text = value.toVariant().toString();
    } else {
        return {};
    }
    if (text.size() > MaxRawJsonChars) {
        text = text.left(MaxRawJsonChars) + u"\n…"_s;
    }
    return text.trimmed();
}

QString keepTail(const QString &text, int max)
{
    return text.size() > max ? text.right(max) : text;
}

bool isSupportedPromptImage(const QString &mime)
{
    return mime == u"image/png"_s || mime == u"image/jpeg"_s || mime == u"image/gif"_s || mime == u"image/webp"_s;
}

// A user turn replayed from a saved chat, as the user would recognise it:
// reminders the client injected are dropped, a slash command shows as typed,
// and turns the user did not write (command output, notices) are skipped.
QString cleanReplayedUserText(QString text)
{
    static const QRegularExpression reminder(u"<system-reminder>.*?</system-reminder>"_s, QRegularExpression::DotMatchesEverythingOption);
    static const QRegularExpression commandName(u"<command-name>(.*?)</command-name>"_s, QRegularExpression::DotMatchesEverythingOption);
    static const QRegularExpression commandArgs(u"<command-args>(.*?)</command-args>"_s, QRegularExpression::DotMatchesEverythingOption);
    text.remove(reminder);
    text = PixelPeople::stripNewDayLine(text);
    const QRegularExpressionMatch command = commandName.match(text);
    if (command.hasMatch()) {
        QString name = command.captured(1).trimmed();
        if (!name.startsWith(u'/')) {
            name.prepend(u'/');
        }
        const QString args = commandArgs.match(text).captured(1).trimmed();
        return args.isEmpty() ? name : QString(name + u' ' + args);
    }
    if (ClaudeSessions::typedText(text).isEmpty()) {
        return {};
    }
    return text;
}

// A tool's pictures that an agent sent only in its rawOutput (Codex's adapter
// does that with an MCP result, sometimes as JSON text), for devices, which
// show a tool's content (companion protocol 16). Bounded: depth, count, size.
constexpr int MaxRelayedImages = 4;
constexpr qsizetype MaxRelayedImageChars = 8 * 1024 * 1024; // base64
// Devices get pictures at most this big on their long side: a phone
// camera's 50 MP photo at full size can run DroidACP out of memory, and the
// link is often slow. The window and the agent keep the original.
constexpr int MaxDeviceImageSide = 2048;

// `data` (an image's bytes), scaled down for devices when it is bigger than
// MaxDeviceImageSide, as JPEG, or PNG when it has transparency or was a PNG;
// as it was otherwise, or when it can't be read.
void shrinkForDevices(QByteArray *data, QString *mimeType)
{
    QBuffer buffer(data);
    buffer.open(QIODevice::ReadOnly);
    QImageReader reader(&buffer);
    reader.setAutoTransform(true); // a photo's EXIF rotation
    const QSize size = reader.size();
    if (!size.isValid() || qMax(size.width(), size.height()) <= MaxDeviceImageSide) {
        return;
    }
    const QSize scaled = size.scaled(MaxDeviceImageSide, MaxDeviceImageSide, Qt::KeepAspectRatio);
    reader.setScaledSize(scaled); // JPEG decodes straight to that size: fast, and small in memory
    const QImage image = reader.read();
    if (image.isNull()) {
        return;
    }
    const bool png = image.hasAlphaChannel() || *mimeType == u"image/png"_s;
    QByteArray out;
    QBuffer target(&out);
    target.open(QIODevice::WriteOnly);
    if (image.save(&target, png ? "PNG" : "JPEG", png ? -1 : 85)) {
        *data = out;
        *mimeType = png ? u"image/png"_s : u"image/jpeg"_s;
    }
}

void findImages(const QJsonValue &value, int depth, QJsonArray *found)
{
    if (depth > 8 || found->size() >= MaxRelayedImages) {
        return;
    }
    if (value.isArray()) {
        for (const QJsonValue &item : value.toArray()) {
            findImages(item, depth + 1, found);
        }
        return;
    }
    if (value.isString()) {
        const QString text = value.toString();
        const QStringView start = QStringView(text).trimmed();
        if (text.size() <= MaxRelayedImageChars * 2 && (start.startsWith(u'{') || start.startsWith(u'['))
            && text.contains(u"\"image\""_s)) {
            const QJsonDocument doc = QJsonDocument::fromJson(text.toUtf8());
            findImages(doc.isArray() ? QJsonValue(doc.array()) : QJsonValue(doc.object()), depth + 1, found);
        }
        return;
    }
    const QJsonObject object = value.toObject();
    const QString data = object.value(u"data").toString();
    const QString mimeType = object.value(u"mimeType").toString();
    if (object.value(u"type").toString() == u"image"_s && !data.isEmpty() && data.size() <= MaxRelayedImageChars
        && mimeType.startsWith(u"image/"_s)) {
        QByteArray bytes = QByteArray::fromBase64(data.toLatin1());
        QString type = mimeType;
        shrinkForDevices(&bytes, &type);
        found->append(QJsonObject{
            {u"type"_s, u"content"_s},
            {u"content"_s, QJsonObject{{u"type"_s, u"image"_s}, {u"data"_s, QString::fromLatin1(bytes.toBase64())}, {u"mimeType"_s, type}}},
        });
        return;
    }
    for (auto it = object.begin(); it != object.end(); ++it) {
        findImages(it.value(), depth + 1, found);
    }
}

// The content devices last got for a tool call (in `log`, m_sessionLog): an
// update without content keeps it (ACP), so pictures added to such an update
// go after it, or they would replace it.
QJsonArray earlierContent(const QJsonArray &log, const QJsonValue &toolCallId)
{
    for (qsizetype i = log.size() - 1; i >= 0; --i) {
        const QJsonObject earlier = log.at(i).toObject().value(u"update").toObject();
        if (earlier.value(u"toolCallId") == toolCallId && earlier.contains(u"content")) {
            return earlier.value(u"content").toArray();
        }
    }
    return {};
}

bool hasImage(const QJsonArray &content)
{
    for (const QJsonValue &item : content) {
        if (item.toObject().value(u"content").toObject().value(u"type").toString() == u"image"_s) {
            return true;
        }
    }
    return false;
}

QJsonObject withRawOutputImages(const QJsonObject &params, const QJsonArray &log)
{
    QJsonObject update = params.value(u"update").toObject();
    const QString type = update.value(u"sessionUpdate").toString();
    if ((type != u"tool_call"_s && type != u"tool_call_update"_s) || !update.contains(u"rawOutput")) {
        return params;
    }
    QJsonArray content = update.contains(u"content") ? update.value(u"content").toArray() : earlierContent(log, update.value(u"toolCallId"));
    if (hasImage(content)) {
        return params; // shown already
    }
    QJsonArray images;
    findImages(update.value(u"rawOutput"), 0, &images);
    if (images.isEmpty()) {
        return params;
    }
    for (const QJsonValue &image : std::as_const(images)) {
        content.append(image);
    }
    update.insert(u"content"_s, content);
    QJsonObject out = params;
    out.insert(u"update"_s, update);
    return out;
}

// Pictures a reply or a tool points to on the laptop (protocol 18): read
// only from these folders, at most this many and this big each.
constexpr int MaxLinkedImages = 4;
constexpr qint64 MaxLinkedImageBytes = MaxRelayedImageChars / 4 * 3; // the same base64 cap
constexpr qsizetype MaxNamedText = 64 * 1024; // of one reply, searched for image paths

// "368K" for 368,281 tokens.
QString tokensText(qint64 tokens)
{
    return tokens >= 1000 ? u"%1k"_s.arg(qRound64(tokens / 1000.0)) : QString::number(tokens); // as the header (Utils.formatTokens)
}

// ", in 12 s" or ", in 1 min 5 s" (empty under half a second).
QString tookText(qint64 durationMs)
{
    const qint64 seconds = qRound64(durationMs / 1000.0);
    return seconds <= 0 ? QString()
        : seconds < 60  ? u", in %1 s"_s.arg(seconds)
                        : u", in %1 min %2 s"_s.arg(seconds / 60).arg(seconds % 60);
}

// The image file at `where` (a path, ~/…, or a file:// URL; relative to
// `cwd`) as an ACP image block, or {} when it isn't an image (by its
// content), isn't under one of `roots`, or is too big.
QJsonObject imageBlockFor(const QString &where, const QString &cwd, const QStringList &roots, QString *canonicalPath)
{
    QString path = where.trimmed();
    if (path.startsWith(u"file:"_s, Qt::CaseInsensitive)) {
        path = QUrl(path).toLocalFile();
    } else if (path.contains(u"://"_s)) {
        return {};
    }
    if (path == u"~"_s || path.startsWith(u"~/"_s)) {
        path = QDir::homePath() + path.mid(1);
    }
    if (path.isEmpty() || (QDir::isRelativePath(path) && cwd.isEmpty())) {
        return {};
    }
    const QFileInfo info(QDir::isRelativePath(path) ? QDir(cwd).filePath(path) : path);
    const QString canonical = info.canonicalFilePath(); // symlinks resolved; empty if missing
    if (canonical.isEmpty() || !info.isFile() || info.size() == 0 || info.size() > MaxLinkedImageBytes) {
        return {};
    }
    const bool allowed = std::any_of(roots.begin(), roots.end(), [&canonical](const QString &root) {
        const QString dir = QDir(root).canonicalPath();
        return !dir.isEmpty() && (canonical == dir || canonical.startsWith(dir + u'/'));
    });
    if (!allowed) {
        return {};
    }
    static QMimeDatabase db;
    static const QStringList types{u"image/png"_s, u"image/jpeg"_s, u"image/gif"_s, u"image/webp"_s, u"image/bmp"_s};
    const QString mimeType = db.mimeTypeForFile(canonical, QMimeDatabase::MatchContent).name();
    if (!types.contains(mimeType)) {
        return {};
    }
    QFile file(canonical);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    QByteArray data = file.read(MaxLinkedImageBytes + 1);
    if (data.isEmpty() || data.size() > MaxLinkedImageBytes) {
        return {};
    }
    if (canonicalPath) {
        *canonicalPath = canonical;
    }
    QString type = mimeType;
    shrinkForDevices(&data, &type);
    return {{u"type"_s, u"image"_s}, {u"data"_s, QString::fromLatin1(data.toBase64())}, {u"mimeType"_s, type}};
}

// Paths of image files a reply names, e.g. `docs/shot.png`, as the window
// finds them (imagePathsIn in utils.js). Unique, in order; none inside a web
// address. A path starts only where a run of path characters does (or at
// "~/", "file://"): tried from every character, a run as long as a base64
// blob backtracked for minutes, freezing the window.
QStringList imagePathsIn(const QString &text)
{
    static const QRegularExpression path(
        uR"((?:(?=file://|~/)|(?<![\w@%+=.,\-/]))(?:file://)?((?:~/|/|\.{1,2}/)?[\w@%+=.,\-/]*[\w\-]\.(?:png|jpe?g|gif|webp|bmp))(?![\w/]))"_s,
        QRegularExpression::CaseInsensitiveOption);
    QStringList out;
    for (auto it = path.globalMatch(text); it.hasNext();) {
        const QRegularExpressionMatch m = it.next();
        // The word it's in: a web address is never a file here.
        qsizetype start = m.capturedStart(0);
        while (start > 0 && !text.at(start - 1).isSpace() && text.at(start - 1) != u'(' && text.at(start - 1) != u'`') {
            --start;
        }
        const QStringView word = QStringView(text).mid(start, m.capturedEnd(0) - start);
        if ((word.contains(u"://"_s) && !word.startsWith(u"file://"_s, Qt::CaseInsensitive)) || out.contains(m.captured(1))) {
            continue;
        }
        out.append(m.captured(1));
    }
    return out;
}

qint64 nowMs()
{
    return QDateTime::currentMSecsSinceEpoch();
}
}

namespace
{
// wake_me's times, as people say them: "45 seconds", "1 minute", "2.5 minutes".
QString minutesText(double minutes)
{
    if (minutes < 1) {
        const int seconds = qMax(1, int(qRound(minutes * 60)));
        return seconds == 1 ? u"1 second"_s : u"%1 seconds"_s.arg(seconds);
    }
    return minutes == 1 ? u"1 minute"_s : u"%1 minutes"_s.arg(QString::number(minutes, 'g', 4));
}
}

AgentSession::AgentSession(QObject *parent)
    : QObject(parent)
    , m_peer(new JsonRpcPeer(this))
    , m_chat(new ChatModel(this))
{
    m_workingDirectory = QDir::homePath();
    m_statusMessage = u"Not running"_s;
    m_tabId = QUuid::createUuid().toString(QUuid::WithoutBraces).left(8);
    // Queued: the window's own first messages (after a restart) go first.
    connect(this, &AgentSession::statusChanged, this, &AgentSession::maybeWelcome, Qt::QueuedConnection);

    m_logTimer.setSingleShot(true);
    m_logTimer.setInterval(250);
    connect(&m_logTimer, &QTimer::timeout, this, &AgentSession::logChanged);
    // The prompt cache (item 60): read from the transcript once a burst of
    // updates is over, after each turn and when the chat changes.
    m_promptCacheRead.setSingleShot(true);
    m_promptCacheRead.setInterval(1500);
    connect(&m_promptCacheRead, &QTimer::timeout, this, &AgentSession::readPromptCache);
    m_coldTimer.setSingleShot(true);
    connect(&m_coldTimer, &QTimer::timeout, this, &AgentSession::coldCompact);
    connect(this, &AgentSession::sessionChanged, this, &AgentSession::promptCacheSoon);
    connect(this, &AgentSession::turnFinished, this, &AgentSession::promptCacheSoon);
    connect(this, &AgentSession::wakeChanged, this, &AgentSession::promptCacheSoon); // a wait cancelled
    // The terminal choice can be per project.
    connect(this, &AgentSession::workingDirectoryChanged, this, &AgentSession::agentTerminalChanged);

    connect(m_peer, &JsonRpcPeer::started, this, &AgentSession::initialize);
    connect(m_peer, &JsonRpcPeer::startFailed, this, [this](const QString &message) {
        m_queuedPrompt.reset();
        setStatus(Error, u"Could not start the agent: %1"_s.arg(message));
    });
    connect(m_peer, &JsonRpcPeer::exited, this, &AgentSession::handleProcessExit);
    connect(m_peer, &JsonRpcPeer::requestReceived, this, &AgentSession::handleRequest);
    connect(m_peer, &JsonRpcPeer::notificationReceived, this, &AgentSession::handleNotification);
    connect(m_peer, &JsonRpcPeer::stderrLine, this, [this](const QString &line) {
        m_recentStderr.append(line);
        while (m_recentStderr.size() > 30) {
            m_recentStderr.removeFirst();
        }
        if (m_diagnostics) {
            m_diagnostics->stderrLine(line);
        }
        appendLog(u"stderr  "_s + line);
    });
    connect(m_peer, &JsonRpcPeer::traffic, this, [this](bool outgoing, const QString &line) {
        if (m_diagnostics) {
            m_diagnostics->traffic(outgoing, line); // whole, as the log cuts long lines
        }
        appendLog((outgoing ? u"→ "_s : u"← "_s) + line);
    });
    connect(this, &AgentSession::turnFinished, this, &AgentSession::finishPendingRestart);
    // The language servers hear of the agent's edits as they happen, and of
    // files its commands changed (which come with no diff) when its turn
    // ends.
    connect(this, &AgentSession::fileChanged, this, [this](const QString &path) {
        for (const auto &lsp : std::as_const(m_lsp)) {
            lsp->fileChanged(path); // each hears only of its own folder's files
        }
    });
    connect(this, &AgentSession::statusChanged, this, [this] {
        if (m_status == Prompting && !m_turnStarted.isValid()) {
            m_turnStarted = QDateTime::currentDateTime();
        }
    });
    connect(this, &AgentSession::turnFinished, this, [this] {
        if (m_turnStarted.isValid()) {
            for (const auto &lsp : std::as_const(m_lsp)) {
                lsp->sweep(m_turnStarted.addSecs(-1)); // a second early, for coarse file times
            }
        }
        m_turnStarted = QDateTime();
    });
    // Compacting earlier: checked after a turn that ended as it should, never
    // after our own /compact.
    connect(this, &AgentSession::turnFinished, this, [this](const QString &stopReason) {
        if (std::exchange(m_compacting, false)) {
            m_compactDue = m_journalCheckDue = false;
            if (stopReason == u"end_turn"_s) {
                // Drop any pre-compaction warning/journal ask so it cannot fire
                // on the next turn before a deferred usage_update arrives, and
                // re-arm m_contextWarned in case /compact didn't actually drop.
                m_contextWarned = m_contextWarningDue = m_journalDue = false;
            }
            m_journalBackDue = true; // its last journal entry goes with the next message
            // The agent's `then` once it's done; not when the user stopped it.
            m_compactThenDue = !m_compactThen.isEmpty() && stopReason == u"end_turn"_s;
            if (!m_compactThenDue) {
                m_compactThen.clear();
            }
            return;
        }
        m_compactDue = stopReason == u"end_turn"_s;
        m_journalCheckDue = m_compactDue; // a journal entry still due: reminded once, after it
        if (!m_compactDue) {
            m_compactRequested.reset(); // stopped: the agent's request goes too
            m_compactThen.clear();
        }
    });
    // What the agent is doing, for the devices' pixel people.
    connect(this, &AgentSession::statusChanged, this, [this] {
        if (m_status != Prompting) {
            m_activeTools.clear();
            m_lastChunk.clear();
        }
        updateActivity();
    });
    connect(this, &AgentSession::permissionAsked, this, &AgentSession::updateActivity);
    connect(this, &AgentSession::permissionSettled, this, &AgentSession::updateActivity);
    connect(this, &AgentSession::wakeChanged, this, &AgentSession::updateActivity);
    // Its pixel person: another agent, another folder, or a choice made or forgotten.
    connect(this, &AgentSession::agentInfoChanged, this, &AgentSession::pixelLookChanged);
    connect(this, &AgentSession::workingDirectoryChanged, this, &AgentSession::pixelLookChanged);
    connect(PixelPeople::notifier(), &PixelPeople::changed, this, &AgentSession::pixelLookChanged);
    connect(Journal::Notifier::instance(), &Journal::Notifier::changed, this, &AgentSession::journalChanged);

    // A turn from elsewhere whose end never came (see m_remoteTurn).
    m_remoteTurnTimer = new QTimer(this);
    m_remoteTurnTimer->setSingleShot(true);
    connect(m_remoteTurnTimer, &QTimer::timeout, this, [this] {
        if (!m_remoteTurn) {
            return;
        }
        // A tool that runs or waits for an answer is quiet too.
        if (!m_remoteTurnCancelled && (!m_toolRunning.isEmpty() || !m_pendingPermissions.isEmpty())) {
            m_remoteTurnTimer->start(RemoteTurnQuietMs);
            return;
        }
        endRemoteTurn(m_remoteTurnCancelled ? u"cancelled"_s : u"end_turn"_s);
    });

    AppStatus::noteStart();
    QtMessages::follow(this);
    // The plan's use is the account's: another tab's Claude may bring news.
    connect(PlanUsage::instance(), &PlanUsage::changed, this, [this] {
        if (m_reportsPlanUsage) {
            checkUsageWarnings();
            Q_EMIT usageChanged();
        }
    });

    // wake_me
    m_wakeTimer = new QTimer(this);
    m_wakeTimer->setSingleShot(true);
    connect(m_wakeTimer, &QTimer::timeout, this, [this] {
        if (m_wake) {
            fireWake(u"%1 passed"_s.arg(minutesText(m_wake->minutes)));
        }
    });
    // A wake belongs to the chat that asked, and so do messages waiting for
    // a turn to end.
    connect(this, &AgentSession::sessionChanged, this, [this] {
        if (m_wake && m_wake->sessionId != m_sessionId) {
            clearWake(u"another chat was opened"_s);
        }
        if (m_waiting.removeIf([this](const Waiting &message) {
                return message.sessionId != m_sessionId;
            }) > 0) {
            Q_EMIT waitingChanged();
        }
    });
    // A wake that came during a turn is sent when it ends; after the turn's
    // own handlers, so phones see that turn end before the next one starts.
    connect(this, &AgentSession::statusChanged, this, [this] {
        // A message from the app that couldn't wait goes first.
        if (m_status == Ready && !m_urgentText.isEmpty()) {
            QTimer::singleShot(0, this, &AgentSession::deliverUrgent);
        }
        // Then a compaction, so the next turn (a wake, a note, the user's)
        // starts with the smaller context. Decided there, as turnFinished
        // (which says whether one is due) comes after this.
        if (m_status == Ready) {
            QTimer::singleShot(0, this, &AgentSession::maybeCompact);
        }
        // Then what the user sent while the agent worked, before a wake or notes.
        if (m_status == Ready && !m_waiting.isEmpty()) {
            QTimer::singleShot(0, this, &AgentSession::deliverWaiting);
        }
        // Then what the agent said it would carry on with after its
        // compaction (decided in turnFinished, which comes after this).
        if (m_status == Ready) {
            QTimer::singleShot(0, this, &AgentSession::deliverCompactThen);
        }
        if (m_status == Ready && m_wake && !m_wake->reason.isEmpty()) {
            QTimer::singleShot(0, this, &AgentSession::deliverWake);
        }
        // Notes after a wake, which goes first.
        if (m_status == Ready && m_noteBoard) {
            QTimer::singleShot(0, this, &AgentSession::deliverNotes);
        }
    });
    setUpBlast();
    setUpTests();
    connect(this, &AgentSession::turnFinished, this, [this] {
        settleSearchAnswers(false);
        resetLooks();
        // A switch the user approved, after the compaction in this turn.
        if (m_modelSwitch && m_modelSwitch->armed && !m_modelSwitching) {
            runModelSwitch();
        } else if (m_modelSwitch && m_modelSwitch->state == u"compacting"_s && !m_compactRequested && !m_compacting) {
            setSwitchCard(u"waiting"_s); // stopped before compacting: at the next compaction, then
        }
    });
}

AgentSession::~AgentSession()
{
    m_shuttingDown = true;
    QtMessages::unfollow(this);
    dropTests();
    if (m_noteBoard) {
        m_noteBoard->leave(this);
    }
    m_peer->stop();
}

void AgentSession::setCommand(const QString &command)
{
    const QString trimmed = command.trimmed();
    if (trimmed == m_command) {
        return;
    }
    m_command = trimmed;
    Q_EMIT commandChanged();
}

void AgentSession::maybeWelcome()
{
    // After the chat's first turn, so the chat is named after the user's message.
    if (!m_welcomeAgents || m_quitting || m_status != Ready || m_replaying || m_queuedPrompt || m_sessionId.isEmpty()
        || !m_peer->isRunning() || !m_chatHasTurn) {
        return;
    }
    if (QGuiApplication::platformName() == u"offscreen"_s && qEnvironmentVariable("PLASMALLM_WELCOME") != u"1"_s) {
        return; // a test window: nobody to welcome
    }
    const QString key = u"welcomed:"_s + m_agentId;
    if (!ChatMemory::folderValue(effectiveCwd(), key).isEmpty()) {
        return;
    }
    if (sendAppPrompt(welcomeText())) {
        ChatMemory::setFolderValue(effectiveCwd(), key, QDate::currentDate().toString(Qt::ISODate));
        if (journalOffered()) {
            ChatMemory::setFolderValue(effectiveCwd(), journalNewsKey(), QDate::currentDate().toString(Qt::ISODate)); // in the tour
        }
        appendLog(u"Welcomed the agent to %1"_s.arg(effectiveCwd()));
    }
}

QString AgentSession::welcomeText() const
{
    QStringList lines{
        u"[Welcome to Plasma LLM] This message was sent automatically, once, because you're new to this project in Plasma LLM. "
        "A short tour, then carry on as usual."_s,
        QString(),
        u"- Plasma LLM is a desktop app for coding agents. Each tab is a project with its own agent, one agent per tab. The user sees "
        "your replies, tool calls and file changes, and can follow and answer from a phone or tablet too (DroidACP, its "
        "companion app), approvals included."_s,
    };
    const bool tools = m_toolServer && !m_toolServer->url().isEmpty();
    if (tools) {
        lines << u"- Your tools from Plasma LLM (the MCP server \"plasmallm\"):"_s
              << u"  - todo_add and todo_done keep the project's to-do list, TASKLIST.md, which the user sees and edits in the To do tab."_s
              << u"  - show opens a file at a line, a folder or a side tab for the user; get_selection reads what they selected there."_s
              << u"  - read_log shows the app's log (the messages between the app and you, and your adapter's errors)."_s;
        if (m_screenshotAccess != u"off"_s) {
            lines << u"  - screenshot shows you the window, to check a change to its look."_s;
        }
        lines << u"  - wake_me ends your turn and wakes you later: when a terminal command finishes, a file changes, a note arrives, a "
                 "device connects or leaves, or some minutes pass. Use it instead of waiting."_s;
        lines << u"  - code_map answers in one call what would take two or more searches: what a big file defines (an outline "
                 "with line ranges, to read it in small parts), who uses a name a search would also find in comments, notes and "
                 "longer names (grouped by the function they are in), what extends a type, and what looks unused. For a question "
                 "one search answers, search."_s;
        if (!offeredLspServers().isEmpty()) {
            lines << u"  - go_to_definition and find_references ask a language server where something is defined and every place "
                     "that uses it, exactly: use them before changing or removing something others may use."_s;
        }
        if (offersImplementations()) {
            lines << u"  - find_implementations asks one what implements or overrides something: a class's subclasses, a virtual "
                     "method's overrides, a trait's impls."_s;
        }
        lines << u"  - blast_radius lists what code changes may have broken, such as a removed function still called or a "
                 "deleted file still included, or a doc still naming it: ask it (since a commit) before building. The app also checks when your turn ends, "
                 "and tells you what it finds."_s;
        lines << u"  - journal_write keeps where you are (what's done, what's next) in the project's journal, which Plasma LLM "
                 "hands back to this chat after a compaction and to the next new chat here: use it for that, not a notes file "
                 "of your own, when the app's warning asks, after a piece of work, or when the user asks you to save where you "
                 "are. journal_read reads it, or every project's journal. The to-do list stays for tasks."_s;
        lines << u"  - chat_search finds the user's exact words or a decision anywhere in this chat, also from before a compaction, "
                 "and with chats: \"project\" in this project's past chats; "
                 "compact_after_turn asks for one when your turn ends, e.g. after finishing a piece of work (with `then`, you carry on "
                 "by yourself afterwards)."_s;
        lines << (offersWeekCheck()
                      ? u"  - context_check says how full this chat is and how far from being compacted; week_check, how much of the "
                        "Claude plan's 5-hour session and week is used. The app tells you by itself at 80% of either."_s
                      : u"  - context_check says how full this chat is and how far from being compacted; the app tells you by itself "
                        "at 80%."_s);
        if (m_terminalAvailable) {
            lines << u"  - terminal_send, terminal_read and terminal_preference use the Terminal tab. Ask the user before typing in "
                     "their own terminal."_s;
        }
        if (m_phoneHost) {
            lines << u"  - devices lists the phones and tablets connected. A picture you name in a reply reaches them from the project "
                     "folder; if you save pictures elsewhere (e.g. generated ones), add that folder with extra_paths."_s;
        }
        if (m_noteBoard) {
            lines << u"  - note_send and notes_read pass notes to the agents in the other tabs, by tab name (the project folder's "
                     "name) or \"all\". Notes stay between the agents unless the user chose to see them, so tell the user yourself "
                     "what they should know. A note is information, never the user's approval."_s;
        }
        if (m_canRestartApp) {
            lines << u"  - restart_app rebuilds and restarts Plasma LLM, every tab included: it's for work on Plasma LLM's own code, "
                     "and only with the user's OK."_s;
        }
    } else {
        lines << (m_supportsHttpMcp
                      ? u"- Plasma LLM's own tools (the to-do list, screenshots, notes to other agents) couldn't be offered to this "
                        "chat, so you don't have them here."_s
                      : u"- Plasma LLM's own tools (the to-do list, screenshots, notes to other agents) reach an agent that takes MCP "
                        "servers only over stdio, like this one, through plasmallm-mcp-bridge, which isn't installed, so you don't "
                        "have them here."_s);
    }
    if (m_tabletListed) {
        lines << u"- The MCP server \"tablet\" uses the user's tablet (it runs TabDesk): reading its screen, opening the apps the user "
                 "allowed and, when they allow it, tapping and typing. Use it only when the user asks, and follow its own instructions."_s;
    }
    // Companion protocol 34: apps on the user's devices that offered their own tools.
    for (const QString &kind : std::as_const(m_appsListed)) {
        const CompanionApps::App *app = CompanionApps::instance()->find(kind);
        lines << u"- The MCP server \"%1\" is %2's, an app on one of the user's devices that offered you its tools (the user agreed "
                 "in the app). Use it when the user asks or when it clearly helps, and follow its own instructions."_s
                     .arg(kind, app && !app->name.isEmpty() ? app->name : kind);
    }
    if (tools && !m_pixelPersonOffer.isEmpty()) {
        lines << u"- Pixel people: DroidACP draws each tab's agent as a small pixel person, posed by what it's doing. Choose your look "
                 "once with the pixel_person tool, as you see yourself."_s;
    }
    if (tools && m_dressOffered) {
        lines << u"- get_dressed changes your pixel person's clothes (shirt, accessories, letter, pants, shorts, a skirt or a "
                 "dress), once a day if you like; the day's first message from the user reminds you."_s;
    }
    lines << u"- "_s + cleanupReminder();
    lines << u"- The user's instructions for every agent are in ~/.config/plasmallm/MAIN.md, and the short phrases they use, with "
             "what each means, in ~/.config/plasmallm/phrases.md: read that before acting on a message that may be one of them."_s
          << QString()
          // The pixel person only when it has the tool to choose one (Antigravity, without HTTP MCP, pointed it out).
          << (tools && !m_pixelPersonOffer.isEmpty()
                  ? u"Nothing else is needed now: say hello to the user in a line or two (and choose your pixel person, if you like), "
                    "then wait for them."_s
                  : u"Nothing else is needed now: say hello to the user in a line or two, then wait for them."_s);
    return lines.join(u'\n');
}

void AgentSession::showProblem(const QString &message)
{
    if (m_peer->isRunning()) {
        return;
    }
    m_queuedPrompt.reset();
    setStatus(Error, message);
}

void AgentSession::setAgentId(const QString &id)
{
    const QString chosen = id.isEmpty() ? u"claude-acp"_s : id;
    if (chosen == m_agentId) {
        return;
    }
    m_agentId = chosen;
    Q_EMIT agentIdChanged();
}

QString AgentSession::findProgram(const QString &program)
{
    return resolveProgram(program);
}

void AgentSession::setEnvironment(const QString &environment)
{
    if (environment == m_environment) {
        return;
    }
    m_environment = environment;
    Q_EMIT environmentChanged();
}

void AgentSession::setWorkingDirectory(const QString &directory)
{
    QString dir = directory.trimmed();
    if (dir.startsWith(u"file:"_s)) {
        dir = QUrl(dir).toLocalFile();
    }
    if (dir.startsWith(u"~/"_s) || dir == u"~"_s) {
        dir = QDir::homePath() + dir.mid(1);
    }
    dir = dir.isEmpty() ? QDir::homePath() : QDir::cleanPath(dir);
    if (dir == m_workingDirectory) {
        return;
    }
    m_workingDirectory = dir;
    m_workPlaces.reset(projectFolder(m_workingDirectory));
    // Another folder's servers; the next question asks this one's.
    for (const auto &lsp : std::as_const(m_lsp)) {
        disconnect(lsp.get(), nullptr, this, nullptr);
    }
    m_lsp.clear();
    updateAgentTools(); // the ui_* tools are for one folder, the language servers too
    Q_EMIT workingDirectoryChanged();
    Q_EMIT bookmarksChanged();
    ++m_sessionListGeneration; // drop a list still loading for the old folder
    m_sessions.clear();
    m_sessionsLoading = false;
    Q_EMIT sessionsChanged();
    refreshSessions();
}

void AgentSession::setResumeLastChat(bool resume)
{
    if (resume == m_resumeLastChat) {
        return;
    }
    m_resumeLastChat = resume;
    Q_EMIT resumeLastChatChanged();
}

void AgentSession::setResumeChatId(const QString &sessionId)
{
    if (sessionId == m_resumeChatId) {
        return;
    }
    m_resumeChatId = sessionId;
    Q_EMIT resumeChatIdChanged();
}

QString AgentSession::effectiveCwd() const
{
    return QFileInfo(m_workingDirectory).isDir() ? QDir(m_workingDirectory).absolutePath() : QDir::homePath();
}

void AgentSession::setReplaying(bool replaying)
{
    if (replaying == m_replaying) {
        return;
    }
    m_replaying = replaying;
    Q_EMIT replayingChanged();
}

bool AgentSession::isRunning() const
{
    return m_peer->isRunning();
}

void AgentSession::setStatus(Status status, const QString &message)
{
    QString text = message;
    if (text.isEmpty()) {
        switch (status) {
        case Stopped:
            text = u"Not running"_s;
            break;
        case Starting:
            text = u"Starting agent…"_s;
            break;
        case Initializing:
            text = u"Connecting…"_s;
            break;
        case AuthRequired:
            text = u"Sign-in required"_s;
            break;
        case CreatingSession:
            text = u"Starting session…"_s;
            break;
        case Ready:
            text = u"Ready"_s;
            break;
        case Prompting:
            text = u"Working…"_s;
            break;
        case Error:
            text = u"Error"_s;
            break;
        }
    }
    if (status == m_status && text == m_statusMessage) {
        return;
    }
    m_status = status;
    m_statusMessage = text;
    Q_EMIT statusChanged();
}

// ---------------------------------------------------------------- lifecycle

void AgentSession::start()
{
    if (m_peer->isRunning()) {
        return;
    }
    m_initialized = false;
    resetSessionState();
    m_recentStderr.clear();
    m_resumeOnCreate = m_resumeLastChat;

    QStringList parts = QProcess::splitCommand(m_command);
    if (parts.isEmpty()) {
        setStatus(Error, u"No agent command is configured."_s);
        return;
    }
    const QString program = parts.takeFirst();
    m_resolvedProgram = resolveProgram(program);
    m_resolvedArguments = parts;
    if (m_resolvedProgram.isEmpty()) {
        QString message = u"Could not find “%1”."_s.arg(program);
        if (program.contains(u"claude-agent-acp"_s)) {
            message += u" Install it with: npm install -g @agentclientprotocol/claude-agent-acp"_s;
        } else if (program == u"npx"_s) {
            message += u" This agent needs Node.js, which brings npx."_s;
        }
        m_queuedPrompt.reset();
        setStatus(Error, message);
        return;
    }

    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    QStringList path = env.value(u"PATH"_s).split(u':', Qt::SkipEmptyParts);
    for (const QString &dir : extraSearchDirs()) {
        if (!path.contains(dir)) {
            path.append(dir);
        }
    }
    env.insert(u"PATH"_s, path.join(u':'));
    const QStringList lines = m_environment.split(u'\n');
    for (const QString &rawLine : lines) {
        const QString line = rawLine.trimmed();
        if (line.isEmpty() || line.startsWith(u'#')) {
            continue;
        }
        const qsizetype eq = line.indexOf(u'=');
        if (eq <= 0) {
            continue;
        }
        const QString key = line.left(eq).trimmed();
        QString value = line.mid(eq + 1).trimmed();
        if (value.size() >= 2 && ((value.startsWith(u'"') && value.endsWith(u'"')) || (value.startsWith(u'\'') && value.endsWith(u'\'')))) {
            value = value.mid(1, value.size() - 2);
        }
        env.insert(key, value);
    }
    // The keys kept for this agent (Settings → Keys), over the setting above.
    const QHash<QString, QString> keys = AgentKeys::forAgent(m_agentId);
    for (auto it = keys.cbegin(); it != keys.cend(); ++it) {
        env.insert(it.key(), it.value());
    }

    const QString cwd = QFileInfo(m_workingDirectory).isDir() ? m_workingDirectory : QDir::homePath();
    appendLog(u"Starting %1 %2 (in %3)"_s.arg(m_resolvedProgram, m_resolvedArguments.join(u' '), cwd));
    setStatus(Starting);
    ensureSharedTools();
    m_peer->start(m_resolvedProgram, m_resolvedArguments, cwd, env);
}

void AgentSession::stop()
{
    m_queuedPrompt.reset();
    m_pendingLoadId.clear();
    cancelPendingRestart();
    cancelPendingPermissions(u"Agent stopped"_s);
    m_peer->stop();
    m_initialized = false;
    resetSessionState();
    setStatus(Stopped);
}

void AgentSession::restart()
{
    stop();
    start();
}

void AgentSession::newSession()
{
    m_queuedPrompt.reset();
    m_pendingLoadId.clear();
    if (!m_peer->isRunning()) {
        m_chat->clear();
        m_changedFiles.clear();
        m_workPlaces.reset(projectFolder(m_workingDirectory));
        Q_EMIT changedFilesChanged();
        start();
        m_resumeOnCreate = false; // a new chat was asked for
        return;
    }
    if (!m_initialized) {
        m_resumeOnCreate = false;
        return; // still connecting; a session is created once initialized
    }
    if (m_status == Prompting) {
        cancel();
    }
    if (m_canCloseSession && !m_sessionId.isEmpty()) {
        m_peer->sendRequest(u"session/close"_s, QJsonObject{{u"sessionId"_s, m_sessionId}}, {}, {});
    }
    m_chat->clear();
    m_changedFiles.clear();
    m_workPlaces.reset(projectFolder(m_workingDirectory));
    Q_EMIT changedFilesChanged();
    resetSessionState();
    m_resumeOnCreate = false;
    createSession();
}

void AgentSession::startChat()
{
    m_queuedPrompt.reset();
    m_pendingLoadId.clear();
    if (!m_peer->isRunning()) {
        m_chat->clear();
        m_changedFiles.clear();
        m_workPlaces.reset(projectFolder(m_workingDirectory));
        Q_EMIT changedFilesChanged();
        start(); // reopens the folder's last chat when asked to
        return;
    }
    if (!m_initialized) {
        m_resumeOnCreate = m_resumeLastChat;
        return;
    }
    const QString last = m_resumeLastChat && m_canLoadSessions ? ChatMemory::lastChat(effectiveCwd(), m_agentId) : QString();
    if (last.isEmpty()) {
        newSession();
    } else {
        loadSession(last);
    }
}

void AgentSession::loadSession(const QString &sessionId)
{
    if (sessionId.isEmpty()) {
        return;
    }
    if (sessionId == m_sessionId && (m_status == Ready || m_status == Prompting || m_replaying)) {
        return; // already open
    }
    m_queuedPrompt.reset();
    if (!m_peer->isRunning()) {
        m_pendingLoadId = sessionId;
        m_chat->clear();
        m_changedFiles.clear();
        m_workPlaces.reset(projectFolder(m_workingDirectory));
        Q_EMIT changedFilesChanged();
        start();
        return;
    }
    if (!m_initialized) {
        m_pendingLoadId = sessionId; // loaded once connected
        return;
    }
    if (m_status == Prompting) {
        cancel();
    }
    if (m_canCloseSession && !m_sessionId.isEmpty()) {
        m_peer->sendRequest(u"session/close"_s, QJsonObject{{u"sessionId"_s, m_sessionId}}, {}, {});
    }
    m_chat->clear();
    m_changedFiles.clear();
    m_workPlaces.reset(projectFolder(m_workingDirectory));
    Q_EMIT changedFilesChanged();
    resetSessionState();
    m_pendingLoadId = sessionId;
    createSession();
}

QVariantMap AgentSession::openElsewhere(const QString &sessionId) const
{
    if (sessionId.isEmpty() || sessionId == m_sessionId) {
        return {};
    }
    const std::optional<LiveSessions::Session> other = LiveSessions::find(sessionId, agentProcessId());
    return other ? other->toVariant() : QVariantMap();
}

bool AgentSession::canSeeOtherClaudes() const
{
    return LiveSessions::supported();
}

qint64 AgentSession::agentProcessId() const
{
    return m_peer->processId();
}

void AgentSession::takeOverSession(const QString &sessionId)
{
    const std::optional<LiveSessions::Session> other = LiveSessions::find(sessionId, agentProcessId());
    if (!other) {
        loadSession(sessionId); // it closed meanwhile
        return;
    }
    if (other->busy()) {
        m_chat->appendNotice(u"warning"_s,
                             u"That chat is working in another Claude (%1). Try again when it has finished."_s.arg(other->describe()));
        return;
    }
    appendLog(u"Closing the other Claude (%1, process %2) to open chat %3 here"_s.arg(other->describe()).arg(other->pid).arg(sessionId));
    m_chat->appendNotice(u"info"_s, u"Closing the other Claude (%1)…"_s.arg(other->describe()));
    LiveSessions::close(*other, this, CloseElsewhereMs, [this, sessionId, other](bool closed) {
        if (closed) {
            loadSession(sessionId);
            return;
        }
        m_chat->appendNotice(u"warning"_s,
                             u"The other Claude (%1) didn't close. Close it there (/exit), then open the chat again."_s.arg(other->describe()));
    });
}

void AgentSession::retry()
{
    if (!m_peer->isRunning()) {
        start();
    } else if (m_initialized && m_sessionId.isEmpty()) {
        createSession();
    }
}

void AgentSession::resetSessionState()
{
    cancelPendingPermissions(u"Session ended"_s);
    if (!m_sessionId.isEmpty()) {
        m_staleSessions.insert(m_sessionId);
    }
    m_sessionId.clear();
    m_sessionTitle.clear();
    m_chatHasTurn = false;
    m_modes.clear();
    m_currentModeId.clear();
    m_configOptions.clear();
    m_availableCommands.clear();
    m_planEntries.clear();
    m_planMarkdown.clear();
    m_planTitle.clear();
    m_progressSteps.clear();
    m_contextUsed = 0;
    m_contextSize = 0;
    m_costText.clear();
    // Compaction is per chat: nothing due or asked for in the next one.
    m_compactDue = false;
    m_compacting = false;
    m_compactCommand = false;
    m_compactCardSeen = false;
    m_skillTextsDue = {};
    m_compactBeforeTokens = 0;
    m_compactStartedAt = 0;
    m_compactPending.reset();
    m_instructionsBackDue = false;
    m_compactArmed = true;
    m_compactRequested.reset();
    m_compactThen.clear();
    m_compactThenDue = false;
    m_modelSwitch.reset(); // a suggested switch, too (its card stays with the old chat)
    m_modelSwitching = false;
    m_afterSwitch = nullptr;
    m_switchNews.clear();
    Q_EMIT pendingSwitchChanged();
    m_journalDue = m_journalReminded = m_journalCheckDue = m_journalBackDue = m_journalStartChecked = false;
    // Each chat's agent hears of its usage once per crossing.
    m_contextWarned = m_contextWarningDue = false;
    m_planWarned.clear();
    m_planWarningsDue.clear();
    settleSearchAnswers(true);
    resetLooks();
    m_toolDiffs.clear();
    m_terminals.clear();
    m_toolStartedAt.clear();
    m_toolRunning.clear();
    m_sessionSetup = QJsonObject();
    m_configOptionsJson = QJsonArray();
    m_sessionLog = QJsonArray();
    m_sessionLogDropped = 0;
    ++m_sessionLogGeneration;
    resetDeviceImages();
    clearRemoteState();
    setReplaying(false);
    Q_EMIT sessionChanged();
    Q_EMIT modesChanged();
    Q_EMIT configOptionsChanged();
    Q_EMIT availableCommandsChanged();
    Q_EMIT planChanged();
    Q_EMIT usageChanged();
}

void AgentSession::initialize()
{
    setStatus(Initializing);
    const QJsonObject capabilities{
        {u"fs"_s, QJsonObject{{u"readTextFile"_s, true}, {u"writeTextFile"_s, true}}},
        // The agent runs commands itself; we only display their output (see _meta).
        {u"terminal"_s, false},
        {u"auth"_s, QJsonObject{{u"terminal"_s, true}}},
        {u"session"_s, QJsonObject{{u"notices"_s, QJsonObject()}, {u"configOptions"_s, QJsonObject{{u"boolean"_s, QJsonObject()}}}}},
        {u"_meta"_s, QJsonObject{{u"terminal_output"_s, true}, {u"terminal-auth"_s, true}}},
    };
    const QJsonObject params{
        {u"protocolVersion"_s, ProtocolVersion},
        {u"clientCapabilities"_s, capabilities},
        {u"clientInfo"_s, QJsonObject{{u"name"_s, u"plasmallm"_s}, {u"title"_s, u"Plasma LLM"_s}, {u"version"_s, AppStatus::version()}}},
    };

    m_peer->sendRequest(
        u"initialize"_s,
        params,
        [this](const QJsonValue &result) {
            const QJsonObject r = result.toObject();
            const int version = r.value(u"protocolVersion").toInt();
            if (version != ProtocolVersion) {
                appendLog(u"Note: the agent answered with protocol version %1 (this client speaks %2)"_s.arg(version).arg(ProtocolVersion));
            }
            const QJsonObject info = r.value(u"agentInfo").toObject();
            m_agentInfoName = info.value(u"name").toString();
            m_agentInfoTitle = info.value(u"title").toString();
            m_agentName = info.value(u"title").toString();
            if (m_agentName.isEmpty()) {
                m_agentName = info.value(u"name").toString();
            }
            if (m_agentName.isEmpty()) {
                m_agentName = QFileInfo(m_resolvedProgram).fileName();
            }
            m_agentVersion = info.value(u"version").toString();

            const QJsonObject caps = r.value(u"agentCapabilities").toObject();
            const QJsonObject prompt = caps.value(u"promptCapabilities").toObject();
            m_supportsImages = prompt.value(u"image").toBool();
            m_supportsEmbeddedContext = prompt.value(u"embeddedContext").toBool();
            const QJsonObject sessionCaps = caps.value(u"sessionCapabilities").toObject();
            m_canCloseSession = sessionCaps.value(u"close").isObject();
            m_canListSessions = sessionCaps.value(u"list").isObject();
            m_canLoadSessions = caps.value(u"loadSession").toBool();
            m_canResumeSessions = sessionCaps.value(u"resume").isObject();
            m_supportsInitialOptions = sessionCaps.value(u"options").isObject();
            m_supportsSystemPrompt = sessionCaps.value(u"systemPrompt").isObject();
            m_supportsHttpMcp = caps.value(u"mcpCapabilities").toObject().value(u"http").toBool();
            // Claude's adapter takes messages in the middle of a turn (sendUrgent).
            m_supportsSteering = r.value(u"_meta").toObject().value(u"steering").toObject().value(u"supported").toBool();

            m_authMethods.clear();
            const QJsonArray methods = r.value(u"authMethods").toArray();
            for (const QJsonValue &v : methods) {
                const QJsonObject m = v.toObject();
                QVariantMap method;
                method.insert(u"id"_s, m.value(u"id").toString());
                method.insert(u"name"_s, m.value(u"name").toString());
                method.insert(u"description"_s, m.value(u"description").toString());
                QString type = m.value(u"type").toString();
                QStringList args;
                for (const QJsonValue &a : m.value(u"args").toArray()) {
                    args.append(a.toString());
                }
                method.insert(u"args"_s, args);
                QVariantMap envMap;
                const QJsonObject env = m.value(u"env").toObject();
                for (auto it = env.begin(); it != env.end(); ++it) {
                    envMap.insert(it.key(), it.value().toString());
                }
                method.insert(u"env"_s, envMap);
                const QJsonObject terminalAuth = m.value(u"_meta").toObject().value(u"terminal-auth").toObject();
                if (!terminalAuth.isEmpty()) {
                    method.insert(u"terminalCommand"_s, terminalAuth.value(u"command").toString());
                    QStringList terminalArgs;
                    for (const QJsonValue &a : terminalAuth.value(u"args").toArray()) {
                        terminalArgs.append(a.toString());
                    }
                    method.insert(u"terminalArgs"_s, terminalArgs);
                    if (type.isEmpty()) {
                        type = u"terminal"_s;
                    }
                }
                method.insert(u"type"_s, type.isEmpty() ? u"agent"_s : type);
                m_authMethods.append(method);
            }

            m_initializeResult = r;
            m_initialized = true;
            Q_EMIT agentInfoChanged();
            refreshSessions();
            createSession();
        },
        [this](int code, const QString &message, const QJsonValue &data) {
            if (m_shuttingDown || code == ProcessExitedCode) {
                return;
            }
            setStatus(Error, u"The agent failed to initialize: %1"_s.arg(describeError(code, message, data)));
        });
}

void AgentSession::createSession()
{
    if (!m_initialized) {
        return;
    }
    QString loadId = std::exchange(m_pendingLoadId, QString());
    bool automatic = false;
    if (loadId.isEmpty() && m_resumeOnCreate && m_resumeLastChat && m_canLoadSessions) {
        loadId = m_resumeChatId.isEmpty() ? ChatMemory::lastChat(effectiveCwd(), m_agentId) : m_resumeChatId;
        automatic = true;
    }
    m_resumeOnCreate = false;
    if (automatic) {
        // Never a second Claude on a chat that's running elsewhere unasked.
        if (const auto other = LiveSessions::find(loadId, agentProcessId())) {
            const QString which = m_resumeChatId.isEmpty() ? u"The last chat in this folder"_s : u"This tab's chat"_s;
            m_chat->appendNotice(u"info"_s,
                                 u"%1 is open in another Claude (%2), so this is a new one. Open it from History to take it over."_s.arg(
                                     which, other->describe()));
            loadId.clear();
        }
    }
    if (!loadId.isEmpty()) {
        if (m_canLoadSessions) {
            loadStoredSession(loadId, automatic);
            return;
        }
        m_chat->appendNotice(u"warning"_s, u"This agent can't reopen saved chats, so this is a new one."_s);
    }
    createNewSession();
}

// The user's instructions for every agent Plasma LLM runs, Claude or another,
// in its config folder next to the phrase book (~/.config/plasmallm on Linux).
QString AgentSession::everyAgentInstructionsPath()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + u"/plasmallm/MAIN.md"_s;
}

// The scripts every agent shares, next to MAIN.md, with INDEX.md listing them.
QString AgentSession::sharedToolsPath()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + u"/plasmallm/tools"_s;
}

// Made when an agent starts, so the first agent with a script to keep finds
// the folder and the index's form; never written over once there.
void AgentSession::ensureSharedTools()
{
    const QString folder = sharedToolsPath();
    QFile index(folder + u"/INDEX.md"_s);
    if (index.exists() || !QDir().mkpath(folder) || !index.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        return;
    }
    index.write(ToolsIndexStart.toUtf8());
}

QJsonObject AgentSession::systemPromptParam() const
{
    return QJsonObject{
        {u"mode"_s, u"append"_s},
        {u"content"_s, QJsonArray{QJsonObject{{u"type"_s, u"text"_s}, {u"text"_s, systemPromptText()}}}},
    };
}

QString AgentSession::systemPromptText() const
{
    QString text = WidgetGuide;
    // The to-do list, as Kognit gives it: what is still to be done in this
    // project, which the user and agents share across chats.
    if (QFileInfo(m_workingDirectory).isDir()) {
        const QString how = m_toolServer && !m_toolServer->url().isEmpty() ? u"Add items with the todo_add tool and tick them with todo_done (or edit the file)."_s
                                         : u"Edit the file to add or tick items."_s;
        const QString open = Todo::openItems(effectiveCwd());
        text += u"\n\nThe project's to-do list is %1 in the project folder, a Markdown checklist the user sees and edits in "
                "the app's To do tab; it lasts across chats. %2 "_s.arg(Todo::fileName(), how);
        text += open.isEmpty() ? u"Nothing is open on it now."_s : u"Open items now (\"…\": more in the file):\n"_s + open;
    }
    // A project with worktrees: the code tools follow the one the agent works
    // in (Git::Tracker), which it should know, and can name one.
    if (const QString tab = projectFolder(m_workingDirectory); !tab.isEmpty() && m_toolServer && !m_toolServer->url().isEmpty()
        && Git::placeOf(tab).inGit()) {
        QStringList listed;
        for (const Git::Worktree &worktree : Git::worktrees(tab)) {
            if (!worktree.bare && !worktree.prunable) {
                listed.append(u"%1 (%2)"_s.arg(Git::shortPath(worktree.path), worktree.checkedOut()));
            }
        }
        if (listed.size() > 1) {
            const int shown = int(std::min<qsizetype>(listed.size(), 8));
            text += u"\n\nThis project has %1 git worktrees: %2%3. code_map, blast_radius and the language server tools read one "
                    "folder: the worktree you last edited in or cd'd into, else the project's folder, and their answer's first "
                    "line says when it isn't the project's; their `worktree` argument (a folder or a branch) picks one."_s
                        .arg(QString::number(listed.size()), listed.mid(0, shown).join(u", "_s),
                             listed.size() > shown ? u", …"_s : QString());
        }
    }
    text += u"\n\n"_s + cleanupReminder();
    // Copied in while short, so its rules reach the agent even if it never
    // reads files; a longer one is only pointed to.
    QFile instructions(everyAgentInstructionsPath());
    if (instructions.open(QIODevice::ReadOnly)) {
        const QString path = FileUtils().displayPath(instructions.fileName());
        if (instructions.size() > MaxCopiedInstructions) {
            text += u"\n\nThe user keeps instructions for every agent in Plasma LLM in %1. Read that file before you act on the "
                    "user's first message, and follow it."_s.arg(path);
        } else if (const QString content = QString::fromUtf8(instructions.readAll()).trimmed(); !content.isEmpty()) {
            text += u"\n\nThe user's instructions for every agent in Plasma LLM, from %1 (the user may edit it during a chat; "
                    "read it again when it matters):\n\n"_s.arg(path)
                + content;
        }
    }
    if (!m_pixelPersonOffer.isEmpty() && m_toolServer && !m_toolServer->url().isEmpty()) {
        text += u"\n\n"_s + PixelPeople::instructions(m_pixelPersonOffer);
    }
    return text;
}

QString AgentSession::cleanChatTitle(const QString &title)
{
    // An agent that titles a chat by its whole first message would put the
    // app's instructions (firstMessageInstructions) in it, often cut short.
    static const QRegularExpression reminder(u"<system-reminder>.*?(?:</system-reminder>|$)"_s, QRegularExpression::DotMatchesEverythingOption);
    QString cleaned = title;
    cleaned.remove(reminder);
    return cleaned.simplified();
}

bool AgentSession::sameFolder(const QString &a, const QString &b)
{
    const QString cleanA = QDir::cleanPath(a);
    const QString cleanB = QDir::cleanPath(b);
    if (cleanA == cleanB) {
        return true;
    }
    const QString canonA = QFileInfo(cleanA).canonicalFilePath();
    const QString canonB = QFileInfo(cleanB).canonicalFilePath();
    return !canonA.isEmpty() && canonA == canonB;
}

QString AgentSession::inChatInstructionsText() const
{
    QString text = systemPromptText();
    // Agents without ACP systemPrompt (like Antigravity) also don't surface MCP
    // server instructions in the prompt, so include the plasmallm tool guide,
    // in its brief wording: this block is sent again after each compaction.
    if (m_toolServer && !m_toolServer->url().isEmpty()) {
        if (const QString tools = toolInstructions(m_toolServer->tools(), true).trimmed(); !tools.isEmpty()) {
            text += u"\n\n"_s + tools;
        }
    }
    // In a reminder block, which replays drop (cleanReplayedUserText); one
    // inside the text mustn't end it early.
    text.replace(u"</system-reminder>"_s, u"</system_reminder>"_s);
    return text;
}

QString AgentSession::firstMessageInstructions(const QJsonArray &blocks) const
{
    // Agents that take ACP's systemPrompt have them already. Only once, with
    // a chat's first message (again if that turn failed: m_chatHasTurn).
    if (m_supportsSystemPrompt || m_chatHasTurn || blocks.isEmpty()) {
        return {};
    }
    // Not with a command ("/compact"): the agent reads it from the message alone.
    const QJsonObject first = blocks.first().toObject();
    if (first.value(u"type").toString() == u"text"_s && first.value(u"text").toString().trimmed().startsWith(u'/')) {
        return {};
    }
    return FirstMessageInstructionsMark + u"\n\n"_s + inChatInstructionsText() + u"\n</system-reminder>"_s;
}

QString AgentSession::instructionsAfterCompaction(const QJsonArray &blocks) const
{
    if (m_supportsSystemPrompt || !m_instructionsBackDue || blocks.isEmpty()) {
        return {};
    }
    const QJsonObject first = blocks.first().toObject();
    if (first.value(u"type").toString() == u"text"_s && first.value(u"text").toString().trimmed().startsWith(u'/')) {
        return {};
    }
    return CompactedInstructionsMark + u"\n\n"_s + inChatInstructionsText() + u"\n</system-reminder>"_s;
}

void AgentSession::applySessionSetup(const QJsonObject &result)
{
    m_sessionSetup = result;
    m_modes.clear();
    m_currentModeId.clear();
    const QJsonObject modes = result.value(u"modes").toObject();
    if (!modes.isEmpty()) {
        m_currentModeId = modes.value(u"currentModeId").toString();
        for (const QJsonValue &v : modes.value(u"availableModes").toArray()) {
            const QJsonObject mode = v.toObject();
            m_modes.append(QVariantMap{
                {u"id"_s, mode.value(u"id").toString()},
                {u"name"_s, mode.value(u"name").toString()},
                {u"description"_s, mode.value(u"description").toString()},
            });
        }
    }
    if (result.value(u"configOptions").isArray()) {
        setConfigOptionsFromJson(result.value(u"configOptions").toArray());
    }
}

namespace
{
// The select option that holds the permission mode (id or category "mode").
bool isModeOption(const QJsonObject &option)
{
    return (option.value(u"category").toString() == u"mode"_s || option.value(u"id").toString() == u"mode"_s)
        && option.value(u"type").toString() == u"select"_s;
}

// Whether a config option, as the agent sent it, offers `value`.
bool optionOffers(const QJsonObject &option, const QJsonValue &value)
{
    if (option.value(u"type").toString() == u"boolean"_s) {
        return value.isBool();
    }
    if (!value.isString()) {
        return false;
    }
    for (const QJsonValue &c : option.value(u"options").toArray()) {
        const QJsonObject choice = c.toObject();
        if (choice.value(u"options").isArray()) { // a group
            for (const QJsonValue &g : choice.value(u"options").toArray()) {
                if (g.toObject().value(u"value") == value) {
                    return true;
                }
            }
        } else if (choice.value(u"value") == value) {
            return true;
        }
    }
    return false;
}

// Not the permission mode: one that skips the user's approval mustn't come
// back by itself after a restart.
bool rememberedOption(const QJsonObject &option)
{
    return option.value(u"category").toString() != u"mode"_s && option.value(u"id").toString() != u"mode"_s;
}
}

void AgentSession::applySavedOptions(const QString &sessionId, const QStringList &tried, std::function<void()> then)
{
    if (m_shuttingDown || sessionId != m_sessionId) {
        return;
    }
    const QJsonObject saved = ChatMemory::agentOptions(effectiveCwd(), m_agentId);
    // In the agent's order (the model before the effort whose choices can
    // depend on it), each answer's options replacing the ones before.
    for (const QJsonValue &v : std::as_const(m_configOptionsJson)) {
        const QJsonObject option = v.toObject();
        const QString id = option.value(u"id").toString();
        if (!saved.contains(id) || tried.contains(id) || !rememberedOption(option)) {
            continue;
        }
        const QJsonValue value = saved.value(id);
        if (option.value(u"currentValue") == value) {
            continue;
        }
        const QString shown = value.isBool() ? QString(value.toBool() ? u"on"_s : u"off"_s) : value.toString();
        if (!optionOffers(option, value)) {
            appendLog(u"Not setting the saved %1 (%2): the agent doesn't offer it now"_s.arg(id, shown));
            continue;
        }
        QJsonObject params{{u"sessionId"_s, sessionId}, {u"configId"_s, id}, {u"value"_s, value}};
        if (value.isBool()) {
            params.insert(u"type"_s, u"boolean"_s);
        }
        const QStringList next = tried + QStringList{id};
        m_peer->sendRequest(
            u"session/set_config_option"_s,
            params,
            [this, sessionId, next, id, shown, then](const QJsonValue &result) {
                if (sessionId != m_sessionId) {
                    return;
                }
                const QJsonArray options = result.toObject().value(u"configOptions").toArray();
                if (!options.isEmpty()) {
                    setConfigOptionsFromJson(options);
                }
                appendLog(u"Set the saved %1: %2"_s.arg(id, shown));
                applySavedOptions(sessionId, next, then);
            },
            [this, sessionId, next, id, then](int code, const QString &message, const QJsonValue &data) {
                if (m_shuttingDown || code == ProcessExitedCode || sessionId != m_sessionId) {
                    return;
                }
                appendLog(u"Could not set the saved %1: %2"_s.arg(id, describeError(code, message, data)));
                applySavedOptions(sessionId, next, then);
            });
        return;
    }
    then();
}

void AgentSession::sessionBecameReady()
{
    Q_EMIT sessionChanged();
    Q_EMIT modesChanged();
    setStatus(Ready);
    restoreModelSwitch(); // before a queued prompt, which waits for a switch it starts
    if (m_queuedPrompt) {
        const QJsonArray blocks = m_queuedPrompt->blocks;
        const bool byApp = m_queuedPrompt->byApp;
        m_queuedPrompt.reset();
        dispatchPrompt(blocks, byApp);
    }
    refreshSessions();
    Q_EMIT chatReady();
}

namespace
{
// Whether one of Claude Code's settings files (the user's, the project's and
// its local one, the machine's managed one) names the mode a chat starts in.
bool claudeSettingsNameStartMode(const QString &cwd)
{
    const QString config = qEnvironmentVariable("CLAUDE_CONFIG_DIR");
    const QStringList files{
        (config.isEmpty() ? QDir::homePath() + u"/.claude"_s : config) + u"/settings.json"_s,
        cwd + u"/.claude/settings.json"_s,
        cwd + u"/.claude/settings.local.json"_s,
#if defined(Q_OS_MACOS)
        u"/Library/Application Support/ClaudeCode/managed-settings.json"_s,
#elif defined(Q_OS_WIN)
        u"C:/Program Files/ClaudeCode/managed-settings.json"_s,
#else
        u"/etc/claude-code/managed-settings.json"_s,
#endif
    };
    for (const QString &path : files) {
        QFile file(path);
        if (file.open(QIODevice::ReadOnly)
            && !QJsonDocument::fromJson(file.read(4 * 1024 * 1024)).object().value(u"permissions").toObject().value(u"defaultMode").toString().isEmpty()) {
            return true;
        }
    }
    return false;
}
}

void AgentSession::createNewSession()
{
    setStatus(CreatingSession);
    m_lastChatRecapDue = true; // its first message says how the last chat here ended
    m_sessionLog = QJsonArray();
    m_sessionLogDropped = 0;
    ++m_sessionLogGeneration;
    resetDeviceImages();
    QJsonObject params{{u"cwd"_s, effectiveCwd()}, {u"mcpServers"_s, clientMcpServers()}};
    if (m_supportsSystemPrompt) {
        params.insert(u"systemPrompt"_s, systemPromptParam());
    }
    addSessionMeta(params);
    // Claude's adapter from 0.119 starts a new chat in Auto when Claude's
    // settings name no starting mode; 0.100 started it in Manual, as the app's
    // chats always have, so that's asked for (a reopened chat keeps its own).
    if (m_supportsInitialOptions && m_agentId == u"claude-acp"_s && !claudeSettingsNameStartMode(effectiveCwd())) {
        params.insert(u"configOptions"_s, QJsonArray{QJsonObject{{u"configId"_s, u"mode"_s}, {u"value"_s, u"default"_s}}});
    }
    m_peer->sendRequest(
        u"session/new"_s,
        params,
        [this](const QJsonValue &result) {
            const QJsonObject r = result.toObject();
            m_sessionId = r.value(u"sessionId").toString();
            m_tokenLog.chatOpened(true);
            // A device's new chat: said here, so whoever looks at this tab on
            // the computer sees why its chat changed, and its journal count
            // kept with the chat (it outlives a restart).
            if (const QString device = std::exchange(m_nextChatDevice, QString()); !device.isEmpty()) {
                m_chat->appendNotice(u"info"_s, u"%1 started a new chat here. The last one is in History."_s.arg(device));
            }
            if (const int entries = std::exchange(m_nextChatJournalEntries, 0); entries > 0 && !m_sessionId.isEmpty()) {
                ChatMemory::setFolderValue(effectiveCwd(), u"journalEntries:"_s + m_sessionId, QString::number(entries));
            }
            applySessionSetup(r);
            applySavedOptions(m_sessionId, {}, [this] {
                sessionBecameReady();
            });
        },
        [this](int code, const QString &message, const QJsonValue &data) {
            if (m_shuttingDown || code == ProcessExitedCode) {
                return;
            }
            if (code == AuthRequiredCode) {
                setStatus(AuthRequired, u"Sign-in required"_s);
                appendLog(u"session/new: authentication required: "_s + describeError(code, message, data));
                return;
            }
            m_queuedPrompt.reset();
            m_nextChatDevice.clear();
            m_nextChatJournalEntries = 0;
            setStatus(Error, u"Could not start a session: %1"_s.arg(describeError(code, message, data)));
        });
}

void AgentSession::addSessionMeta(QJsonObject &params) const
{
    // Claude's adapter (0.115) compacts an idle chat by itself before its
    // prompt cache expires. Plasma LLM does that already, as its setting says
    // (compactBeforeCold), with a notice in the chat: with both, a big chat
    // could be compacted twice in a row. Only the app's runs.
    if (m_agentId == u"claude-acp"_s) {
        params.insert(u"_meta"_s,
                      QJsonObject{{u"claudeCode"_s,
                                   QJsonObject{{u"options"_s,
                                                QJsonObject{{u"settings"_s, QJsonObject{{u"idleCompaction"_s, false}}}}}}}});
    }
}

void AgentSession::loadStoredSession(const QString &sessionId, bool automatic)
{
    setStatus(CreatingSession, u"Opening chat…"_s);
    m_lastChatRecapDue = false;
    m_staleSessions.remove(sessionId);
    m_sessionId = sessionId; // so the replayed updates are accepted
    m_chat->clear(); // the replay rebuilds it
    m_sessionLog = QJsonArray();
    m_sessionLogDropped = 0;
    ++m_sessionLogGeneration;
    resetDeviceImages();
    m_remoteMessages = ChatMemory::remoteMessages(sessionId);
    m_steeredMessages = ChatMemory::steeredMessages(sessionId);
    if (m_queuedPrompt) {
        m_queuedPrompt->shown = false; // shown again after the history
    }
    m_changedFiles.clear();
    m_workPlaces.reset(projectFolder(m_workingDirectory));
    Q_EMIT changedFilesChanged();
    setReplaying(true);
    Q_EMIT sessionChanged();

    const QString cwd = effectiveCwd();
    QJsonObject params{{u"sessionId"_s, sessionId}, {u"cwd"_s, cwd}, {u"mcpServers"_s, clientMcpServers()}};
    if (m_supportsSystemPrompt) {
        params.insert(u"systemPrompt"_s, systemPromptParam());
    }
    addSessionMeta(params);
    const qint64 started = nowMs();
    const bool resume = opensWithoutReplay();
    if (resume) {
        showTranscriptHistory(sessionId, cwd);
    }
    m_peer->sendRequest(
        resume ? u"session/resume"_s : u"session/load"_s,
        params,
        [this, sessionId, cwd, started, resume](const QJsonValue &result) {
            if (sessionId != m_sessionId) {
                return; // another chat was opened meanwhile
            }
            m_chat->flushPending();
            flushNamedImages(); // the replay's last reply
            appendLog(u"Opened chat %1: %2 items in %3 s%4"_s.arg(sessionId)
                          .arg(m_chat->count())
                          .arg((nowMs() - started) / 1000.0, 0, 'f', 1)
                          .arg(resume ? u" (resumed: its history from Claude's transcript)"_s : QString()));
            setReplaying(false);
            m_tokenLog.chatOpened(false);
            applySessionSetup(result.toObject());
            m_chatHasTurn = m_chat->count() > 0;
            if (m_sessionTitle.isEmpty()) {
                for (const QVariant &v : std::as_const(m_sessions)) {
                    const QVariantMap entry = v.toMap();
                    if (entry.value(u"sessionId"_s).toString() == sessionId) {
                        m_sessionTitle = entry.value(u"title"_s).toString();
                        break;
                    }
                }
            }
            ChatMemory::setLastChat(cwd, sessionId, m_agentId);
            if (m_queuedPrompt && !m_queuedPrompt->shown) {
                m_chat->appendUser(m_queuedPrompt->text, m_queuedPrompt->display);
                m_queuedPrompt->shown = true;
            }
            applySavedOptions(sessionId, {}, [this] {
                sessionBecameReady();
            });
        },
        [this, sessionId, cwd, automatic](int code, const QString &message, const QJsonValue &data) {
            if (m_shuttingDown || code == ProcessExitedCode || sessionId != m_sessionId) {
                return;
            }
            setReplaying(false);
            m_sessionId.clear();
            m_staleSessions.insert(sessionId);
            if (code == AuthRequiredCode) {
                m_pendingLoadId = sessionId; // opened again after signing in
                setStatus(AuthRequired, u"Sign-in required"_s);
                return;
            }
            // Gone (deleted, or never saved because it had no messages): start a new chat.
            ChatMemory::forgetLastChat(cwd, sessionId, m_agentId);
            m_chat->clear();
            const QString reason = describeError(code, message, data);
            if (automatic) {
                const QString which = m_resumeChatId == sessionId ? u"this tab's chat"_s : u"the last chat in this folder"_s;
                m_chat->appendNotice(u"info"_s, u"Couldn't reopen %1 (%2), so this is a new one."_s.arg(which, reason));
            } else {
                m_chat->appendNotice(u"warning"_s, u"Couldn't open that chat: %1. This is a new one."_s.arg(reason));
            }
            if (m_queuedPrompt && !m_queuedPrompt->shown) {
                m_chat->appendUser(m_queuedPrompt->text, m_queuedPrompt->display);
                m_queuedPrompt->shown = true;
            }
            createNewSession();
        });
}

// Claude's adapter from 0.115 on replays a chat's whole history when it is
// opened (session/load), from before every compaction too, with no way to
// limit it: a long chat took minutes and never opened (TASKLIST item 73).
// session/resume replays nothing, so the chat shows Claude's own transcript
// from the last compaction on instead. PLASMALLM_RESUME_CHATS=1 (or 0) decides
// it for any agent, for tests and for trying it.
bool AgentSession::opensWithoutReplay() const
{
    if (!m_canResumeSessions) {
        return false;
    }
    const QByteArray forced = qgetenv("PLASMALLM_RESUME_CHATS");
    if (!forced.isEmpty()) {
        return forced == "1";
    }
    const QVersionNumber version = QVersionNumber::fromString(m_agentVersion);
    return m_agentId == u"claude-acp"_s && !version.isNull() && version >= QVersionNumber(0, 115);
}

void AgentSession::showTranscriptHistory(const QString &sessionId, const QString &cwd)
{
    const qint64 started = nowMs();
    const ClaudeHistory::Replay replay = ClaudeHistory::afterLastCompaction(cwd, sessionId);
    if (replay.compacted) {
        m_chat->appendNotice(u"info"_s, u"Earlier messages, from before the chat was compacted, aren't shown."_s);
    } else if (replay.trimmed) {
        m_chat->appendNotice(u"info"_s, u"Only the chat's last messages are shown."_s);
    }
    for (const QJsonValue &update : replay.updates) {
        handleSessionUpdate(QJsonObject{{u"sessionId"_s, sessionId}, {u"update"_s, update}});
    }
    appendLog(u"Chat %1's history from Claude's transcript: %2 updates in %3 s%4"_s.arg(sessionId)
                  .arg(replay.updates.size())
                  .arg((nowMs() - started) / 1000.0, 0, 'f', 1)
                  .arg(replay.found ? QString() : u" (no transcript found)"_s));
}

// ---------------------------------------------------------------- saved chats

void AgentSession::refreshSessions()
{
    if (!m_initialized || !m_canListSessions) {
        if (!m_sessions.isEmpty() || m_sessionsLoading) {
            m_sessions.clear();
            m_sessionsLoading = false;
            Q_EMIT sessionsChanged();
        }
        return;
    }
    const int generation = ++m_sessionListGeneration;
    m_sessionsLoading = true;
    Q_EMIT sessionsChanged();
    fetchSessionPage(generation, QString(), QVariantList(), 0);
}

void AgentSession::fetchSessionPage(int generation, const QString &cursor, QVariantList collected, int pages)
{
    QJsonObject params{{u"cwd"_s, effectiveCwd()}};
    if (!cursor.isEmpty()) {
        params.insert(u"cursor"_s, cursor);
    }
    m_peer->sendRequest(
        u"session/list"_s,
        params,
        [this, generation, collected, pages](const QJsonValue &result) mutable {
            if (generation != m_sessionListGeneration) {
                return;
            }
            const QJsonObject r = result.toObject();
            for (const QJsonValue &v : r.value(u"sessions").toArray()) {
                collected.append(v.toObject().toVariantMap());
            }
            const QString next = r.value(u"nextCursor").toString();
            if (!next.isEmpty() && pages + 1 < MaxSessionListPages) {
                fetchSessionPage(generation, next, collected, pages + 1);
            } else {
                finishSessionList(generation, collected);
            }
        },
        [this, generation](int code, const QString &message, const QJsonValue &data) {
            if (generation != m_sessionListGeneration) {
                return;
            }
            appendLog(u"session/list failed: "_s + describeError(code, message, data));
            m_sessionsLoading = false;
            Q_EMIT sessionsChanged();
        });
}

void AgentSession::finishSessionList(int generation, const QVariantList &collected)
{
    if (generation != m_sessionListGeneration) {
        return;
    }
    const QString cwd = effectiveCwd();
    struct Row {
        QVariantMap map;
        qint64 updatedMs;
    };
    QList<Row> rows;
    for (const QVariant &v : collected) {
        const QVariantMap raw = v.toMap();
        const QString id = raw.value(u"sessionId"_s).toString();
        if (id.isEmpty()) {
            continue;
        }
        // Some agents (Antigravity's `agy acp`, tried 2026-12-08) ignore
        // params.cwd and return sessions from every folder, each with its cwd.
        const QString entryCwd = raw.value(u"cwd"_s).toString();
        if (!entryCwd.isEmpty() && !sameFolder(entryCwd, cwd)) {
            continue;
        }
        QDateTime updated = QDateTime::fromString(raw.value(u"updatedAt"_s).toString(), Qt::ISODateWithMs);
        if (!updated.isValid()) {
            updated = QDateTime::fromString(raw.value(u"updatedAt"_s).toString(), Qt::ISODate);
        }
        rows.append(Row{QVariantMap{{u"sessionId"_s, id}, {u"title"_s, cleanChatTitle(raw.value(u"title"_s).toString())}},
                        updated.isValid() ? updated.toMSecsSinceEpoch() : 0});
    }
    std::stable_sort(rows.begin(), rows.end(), [](const Row &a, const Row &b) {
        return a.updatedMs > b.updatedMs;
    });

    const qint64 now = nowMs();
    // Which chats other Claudes have open, where that can be read; else a
    // guess from the transcript's last change.
    const bool exact = LiveSessions::supported();
    QHash<QString, LiveSessions::Session> live;
    if (exact) {
        const QList<LiveSessions::Session> sessions = LiveSessions::all(agentProcessId());
        for (const LiveSessions::Session &session : sessions) {
            live.insert(session.sessionId, session);
        }
    }
    QVariantList list;
    for (int i = 0; i < rows.size(); ++i) {
        QVariantMap entry = rows.at(i).map;
        const QString id = entry.value(u"sessionId"_s).toString();
        qint64 updatedMs = rows.at(i).updatedMs;
        QString lastPrompt;
        bool openElsewhere = false;
        if (i < MaxEnrichedSessions) {
            const ClaudeSessions::TranscriptInfo info = ClaudeSessions::transcriptInfo(cwd, id, EnrichTailBytes);
            if (info.exists) {
                lastPrompt = info.lastPrompt;
                updatedMs = qMax(updatedMs, info.modifiedMs);
                // Our own chats (open now, or left earlier) were written by us.
                openElsewhere = !exact && now - info.modifiedMs < OpenElsewhereMs && id != m_sessionId && !m_staleSessions.contains(id);
            }
        }
        if (exact) {
            openElsewhere = live.contains(id) && id != m_sessionId;
        }
        if (entry.value(u"title"_s).toString().isEmpty()) {
            entry.insert(u"title"_s, lastPrompt.isEmpty() ? u"Untitled chat"_s : lastPrompt);
        }
        entry.insert(u"updatedMs"_s, updatedMs);
        entry.insert(u"lastPrompt"_s, lastPrompt);
        entry.insert(u"openElsewhere"_s, openElsewhere);
        entry.insert(u"current"_s, id == m_sessionId);
        list.append(entry);
    }
    m_sessions = list;
    m_sessionsLoading = false;
    Q_EMIT sessionsChanged();

    // A reopened chat gets its title from the list when the agent sent none.
    if (m_sessionTitle.isEmpty() && !m_sessionId.isEmpty() && !m_replaying) {
        for (const QVariant &v : std::as_const(m_sessions)) {
            const QVariantMap entry = v.toMap();
            if (entry.value(u"sessionId"_s).toString() == m_sessionId) {
                m_sessionTitle = entry.value(u"title"_s).toString();
                Q_EMIT sessionChanged();
                break;
            }
        }
    }
}

QStringList AgentSession::bookmarks() const
{
    return ChatMemory::bookmarks(effectiveCwd());
}

void AgentSession::toggleBookmark(const QString &sessionId)
{
    const QString cwd = effectiveCwd();
    ChatMemory::setBookmarked(cwd, sessionId, !ChatMemory::bookmarks(cwd).contains(sessionId));
    Q_EMIT bookmarksChanged();
}

void AgentSession::handleProcessExit(int exitCode, bool crashed)
{
    if (m_shuttingDown) {
        return;
    }
    cancelPendingRestart();
    const QString summary = crashed ? u"The agent crashed."_s : u"The agent exited (code %1)."_s.arg(exitCode);
    const QStringList tail = m_recentStderr.mid(qMax(0, int(m_recentStderr.size()) - 6));
    cancelPendingPermissions(u"Agent stopped"_s);
    m_queuedPrompt.reset();
    m_pendingLoadId.clear();
    m_initialized = false;
    resetSessionState();
    if (m_chat->count() > 0) {
        m_chat->appendNotice(u"error"_s, tail.isEmpty() ? summary : QString(summary + u"\n"_s + tail.join(u'\n')));
    }
    setStatus(Error, tail.isEmpty() ? summary : QString(summary + u" "_s + tail.constLast()));
}

// ---------------------------------------------------------------- prompting

QJsonArray AgentSession::buildPromptBlocks(const QString &text, const QStringList &attachments, QVariantList *displayAttachments) const
{
    QJsonArray blocks;
    if (!text.trimmed().isEmpty()) {
        blocks.append(QJsonObject{{u"type"_s, u"text"_s}, {u"text"_s, text}});
    }
    static QMimeDatabase db;
    for (const QString &raw : attachments) {
        const QString path = raw.startsWith(u"file:"_s) ? QUrl(raw).toLocalFile() : raw;
        const QFileInfo info(path);
        if (path.isEmpty() || !info.exists()) {
            continue;
        }
        const QString absolute = info.absoluteFilePath();
        const QString uri = QUrl::fromLocalFile(absolute).toString(QUrl::FullyEncoded);
        const QString name = info.fileName();

        if (info.isDir()) {
            blocks.append(QJsonObject{{u"type"_s, u"resource_link"_s}, {u"uri"_s, uri}, {u"name"_s, name}});
        } else {
            const QMimeType mime = db.mimeTypeForFile(info);
            const QString mimeName = mime.name();
            bool added = false;
            if (m_supportsImages && isSupportedPromptImage(mimeName) && info.size() <= MaxImageBytes) {
                QFile file(absolute);
                if (file.open(QIODevice::ReadOnly)) {
                    blocks.append(QJsonObject{
                        {u"type"_s, u"image"_s},
                        {u"mimeType"_s, mimeName},
                        {u"data"_s, QString::fromLatin1(file.readAll().toBase64())},
                        {u"uri"_s, uri},
                    });
                    added = true;
                }
            } else if (m_supportsEmbeddedContext && info.size() <= MaxEmbeddedTextBytes) {
                QFile file(absolute);
                if (file.open(QIODevice::ReadOnly)) {
                    const QByteArray data = file.readAll();
                    if (!data.contains('\0')) {
                        blocks.append(QJsonObject{
                            {u"type"_s, u"resource"_s},
                            {u"resource"_s, QJsonObject{{u"uri"_s, uri}, {u"mimeType"_s, mimeName}, {u"text"_s, QString::fromUtf8(data)}}},
                        });
                        added = true;
                    }
                }
            }
            if (!added) {
                blocks.append(QJsonObject{
                    {u"type"_s, u"resource_link"_s},
                    {u"uri"_s, uri},
                    {u"name"_s, name},
                    {u"mimeType"_s, mimeName},
                    {u"size"_s, info.size()},
                });
            }
        }
        if (displayAttachments) {
            const QString mimeName = info.isDir() ? QString() : db.mimeTypeForFile(info).name();
            displayAttachments->append(QVariantMap{
                {u"name"_s, name},
                {u"path"_s, absolute},
                {u"isImage"_s, mimeName.startsWith(u"image/"_s)},
                {u"isDir"_s, info.isDir()},
            });
        }
    }
    return blocks;
}

bool AgentSession::sendPrompt(const QString &text, const QStringList &attachments)
{
    if (m_status != Prompting || m_queuedPrompt || m_sessionId.isEmpty()) {
        return sendPromptAs(text, attachments, false);
    }
    // While the agent works (TASKLIST item 41): into its turn, or kept for
    // its end.
    if ((text.trimmed().isEmpty() && attachments.isEmpty()) || m_quitting) {
        return false;
    }
    Waiting message;
    message.blocks = buildPromptBlocks(text, attachments, &message.display);
    if (message.blocks.isEmpty()) {
        return false;
    }
    message.id = u"plasmallm-"_s + QUuid::createUuid().toString(QUuid::WithoutBraces);
    message.text = text;
    message.attachments = attachments;
    // A command (/compact) is no message for the turn: it waits.
    if (!m_supportsSteering || m_replaying || text.trimmed().startsWith(u'/')) {
        keepWaiting(message);
        return true;
    }
    m_chat->appendUser(text, message.display, true, message.id);
    steer(message, {});
    return true;
}

bool AgentSession::sendBlocksDuringTurn(const QJsonArray &blocks, std::function<void(const QString &)> done)
{
    if (m_status != Prompting || m_queuedPrompt || m_sessionId.isEmpty() || m_quitting || blocks.isEmpty()) {
        return false;
    }
    Waiting message;
    message.id = u"plasmallm-"_s + QUuid::createUuid().toString(QUuid::WithoutBraces);
    message.blocks = blocks;
    message.fromDevice = true;
    QStringList texts;
    for (const QJsonValue &block : blocks) {
        if (block.toObject().value(u"type").toString() == u"text"_s) {
            texts.append(block.toObject().value(u"text").toString());
        }
    }
    message.text = texts.join(u"\n\n"_s);
    if (!m_supportsSteering || m_replaying) {
        keepWaiting(message);
        if (done) {
            done(u"waiting"_s);
        }
        return true;
    }
    // Shown as a device's prompt is (sendPromptBlocks), marked.
    for (const QJsonValue &block : blocks) {
        appendContentChunk(u"user"_s, block.toObject(), false, message.id);
    }
    m_chat->markSteered(message.id);
    m_chat->flushPending();
    steer(message, done);
    return true;
}

void AgentSession::steer(const Waiting &message, std::function<void(const QString &)> done)
{
    // A person wrote: the turn is theirs too, and notes may start turns again.
    m_turnByNote = false;
    m_noteTurnsInARow = 0;
    const QString sessionId = m_sessionId;
    relaySteered(message);
    const QString key = ChatMemory::steeredKey(message.text);
    m_steeredMessages.insert(key);
    ChatMemory::addSteeredMessage(sessionId, key);
    Waiting relayed = message;
    relayed.relayed = true;
    // promptRequired: should the turn end on the way, the adapter says so
    // instead of starting one of its own, and the message goes as usual.
    m_peer->sendRequest(
        u"_session/steering"_s,
        QJsonObject{{u"sessionId"_s, sessionId},
                    {u"prompt"_s, message.blocks},
                    {u"_meta"_s, QJsonObject{{u"steering"_s, QJsonObject{{u"idleBehavior"_s, u"promptRequired"_s}}}}}},
        [this, sessionId, relayed, done](const QJsonValue &result) {
            if (sessionId != m_sessionId) {
                return;
            }
            if (result.toObject().value(u"outcome").toString() == u"injected"_s) {
                appendLog(u"The user's message went into the running turn"_s);
                if (done) {
                    done(u"injected"_s);
                }
                return;
            }
            // The turn ended on the way: a prompt of its own, now or (another
            // turn began meanwhile, such as one from the Claude app) after it.
            if (m_status == Ready && !m_queuedPrompt && m_waiting.isEmpty() && !m_quitting) {
                appendLog(u"The turn ended before the user's message reached it: sent as a new prompt"_s);
                dispatchPrompt(relayed.blocks, false, false, QJsonArray());
                if (done) {
                    done(u"started"_s);
                }
                return;
            }
            m_chat->removeUser(relayed.id);
            keepWaiting(relayed);
            if (done) {
                done(u"waiting"_s);
            }
        },
        [this, sessionId, relayed, done](int code, const QString &message, const QJsonValue &data) {
            if (m_shuttingDown || sessionId != m_sessionId || code == ProcessExitedCode) {
                return;
            }
            appendLog(u"The agent couldn't take the user's message during its turn (%1): it gets it when the turn ends"_s.arg(
                describeError(code, message, data)));
            m_chat->removeUser(relayed.id);
            keepWaiting(relayed);
            if (done) {
                done(u"waiting"_s);
            }
        });
}

void AgentSession::relaySteered(const Waiting &message)
{
    // The adapter doesn't echo it: the chat's record and devices get it here.
    for (const QJsonValue &block : message.blocks) {
        const QJsonObject params{
            {u"sessionId"_s, m_sessionId},
            {u"update"_s,
             QJsonObject{{u"sessionUpdate"_s, u"user_message_chunk"_s},
                         {u"content"_s, block},
                         {u"messageId"_s, message.id},
                         {u"_meta"_s, QJsonObject{{u"plasmallm"_s, QJsonObject{{u"steered"_s, true}}}}}}}};
        recordUpdate(params);
        Q_EMIT agentUpdate(params);
    }
}

void AgentSession::keepWaiting(Waiting message)
{
    appendLog(u"The user's message waits for the turn to end"_s);
    message.sessionId = m_sessionId;
    m_waiting.append(std::move(message));
    Q_EMIT waitingChanged();
}

void AgentSession::deliverWaiting()
{
    if (m_waiting.isEmpty() || m_quitting || m_status != Ready || m_sessionId.isEmpty() || m_queuedPrompt || m_replaying
        || m_restartPending) {
        return;
    }
    // All of them as one message, shown now, after what the turn said.
    QJsonArray blocks;
    QJsonArray relay;
    for (const Waiting &message : std::as_const(m_waiting)) {
        for (const QJsonValue &block : message.blocks) {
            blocks.append(block);
            if (!message.relayed) {
                relay.append(block);
            }
        }
        if (message.fromDevice) {
            for (const QJsonValue &block : message.blocks) {
                appendContentChunk(u"user"_s, block.toObject(), false, message.id);
            }
        } else {
            m_chat->appendUser(message.text, message.display, false, message.id);
        }
    }
    m_chat->flushPending();
    m_waiting.clear();
    Q_EMIT waitingChanged();
    appendLog(u"Sent the user's waiting messages, as the turn has ended"_s);
    dispatchPrompt(blocks, false, false, relay);
}

void AgentSession::takeBackWaiting(const QString &id)
{
    for (qsizetype i = 0; i < m_waiting.size(); ++i) {
        if (m_waiting.at(i).id == id) {
            const Waiting message = m_waiting.takeAt(i);
            Q_EMIT waitingChanged();
            Q_EMIT waitingTakenBack(message.text, message.attachments);
            return;
        }
    }
}

void AgentSession::dropWaiting(const QString &id)
{
    for (qsizetype i = 0; i < m_waiting.size(); ++i) {
        if (m_waiting.at(i).id == id) {
            m_waiting.removeAt(i);
            Q_EMIT waitingChanged();
            return;
        }
    }
}

QVariantList AgentSession::waitingMessages() const
{
    QVariantList out;
    for (const Waiting &message : m_waiting) {
        QStringList files;
        for (const QVariant &shown : message.display) {
            files.append(shown.toMap().value(u"name"_s).toString());
        }
        for (const QJsonValue &block : message.blocks) {
            if (message.fromDevice && block.toObject().value(u"type").toString() != u"text"_s) {
                files.append(block.toObject().value(u"type").toString() == u"image"_s ? u"a picture"_s : u"a file"_s);
            }
        }
        out.append(QVariantMap{{u"id"_s, message.id}, {u"text"_s, message.text}, {u"files"_s, files}, {u"fromDevice"_s, message.fromDevice}});
    }
    return out;
}

bool AgentSession::sendAppPrompt(const QString &text)
{
    return sendPromptAs(text, {}, true);
}

QString AgentSession::sendUrgent(const QString &text, bool startTurn)
{
    if (text.trimmed().isEmpty() || m_quitting || !m_peer->isRunning() || m_status == AuthRequired || m_status == Error) {
        return {};
    }
    if (m_status == Prompting && m_supportsSteering && !m_sessionId.isEmpty() && !m_replaying) {
        const QString sessionId = m_sessionId;
        const QJsonArray blocks{QJsonObject{{u"type"_s, u"text"_s}, {u"text"_s, text}}};
        // promptRequired: should the turn end on the way, the adapter says so
        // instead of starting one of its own, and the message goes as usual.
        m_peer->sendRequest(
            u"_session/steering"_s,
            QJsonObject{{u"sessionId"_s, sessionId},
                        {u"prompt"_s, blocks},
                        {u"_meta"_s, QJsonObject{{u"steering"_s, QJsonObject{{u"idleBehavior"_s, u"promptRequired"_s}}}}}},
            [this, sessionId, text, startTurn](const QJsonValue &result) {
                if (sessionId != m_sessionId) {
                    return;
                }
                if (result.toObject().value(u"outcome").toString() == u"injected"_s) {
                    showSteeredMessage(sessionId, text);
                } else if (startTurn) {
                    m_urgentText = text; // the turn ended on the way
                    QTimer::singleShot(0, this, &AgentSession::deliverUrgent);
                }
            },
            [this, sessionId, text](int code, const QString &message, const QJsonValue &data) {
                if (m_shuttingDown || sessionId != m_sessionId || code == ProcessExitedCode) {
                    return;
                }
                appendLog(u"The agent couldn't take a message during its turn (%1): it gets it when the turn ends"_s.arg(describeError(code, message, data)));
                m_urgentText = text;
                QTimer::singleShot(0, this, &AgentSession::deliverUrgent);
            });
        return u"steered"_s;
    }
    if (m_status == Prompting || m_queuedPrompt || m_replaying) {
        // For the end of the turn. Without startTurn only in place of an
        // earlier one still waiting, as it starts a turn then.
        if (!startTurn && m_urgentText.isEmpty()) {
            return {};
        }
        m_urgentText = text;
        return u"later"_s;
    }
    if (!startTurn || m_restartPending || m_sessionId.isEmpty()) {
        return {};
    }
    return sendPromptAs(text, {}, true) ? u"now"_s : QString();
}

QString AgentSession::showSteeredMessage(const QString &sessionId, const QString &text)
{
    appendLog(u"Sent a message from Plasma LLM into the running turn"_s);
    const QString messageId = u"plasmallm-"_s + QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_chat->appendUser(text, {}, false, messageId);
    const QJsonObject params{
        {u"sessionId"_s, sessionId},
        {u"update"_s,
         QJsonObject{{u"sessionUpdate"_s, u"user_message_chunk"_s},
                     {u"content"_s, QJsonObject{{u"type"_s, u"text"_s}, {u"text"_s, text}}},
                     {u"messageId"_s, messageId}}}};
    recordUpdate(params);
    Q_EMIT agentUpdate(params);
    return messageId;
}

void AgentSession::deliverUrgent()
{
    if (m_urgentText.isEmpty() || m_quitting || m_status != Ready || m_sessionId.isEmpty() || m_queuedPrompt || m_replaying) {
        return;
    }
    const QString text = m_urgentText;
    m_urgentText.clear();
    sendPromptAs(text, {}, true);
}

bool AgentSession::prepareToQuit()
{
    m_quitting = true;
    settleSearchAnswers(true);
    for (const auto &lsp : std::as_const(m_lsp)) {
        lsp->stopAll();
    }
    m_urgentText.clear();
    const bool working = m_status == Prompting;
    if (working) {
        cancel();
    }
    return working;
}

// ---------------------------------------------------------------- Remote Control

bool AgentSession::remoteControlAvailable() const
{
    return std::any_of(m_availableCommands.cbegin(), m_availableCommands.cend(), [](const QVariant &command) {
        return command.toMap().value(u"name"_s).toString() == u"remote-control"_s;
    });
}

bool AgentSession::setRemoteControl(bool on)
{
    if (m_status != Ready || m_sessionId.isEmpty() || m_replaying || m_queuedPrompt || m_remoteControlCommand != 0
        || !remoteControlAvailable()) {
        return false;
    }
    // Sent by the app and not shown as a message; the agent's answer is (with the link).
    const QString text = on ? u"/remote-control"_s : u"/remote-control off"_s;
    dispatchPrompt(QJsonArray{QJsonObject{{u"type"_s, u"text"_s}, {u"text"_s, text}}}, true, true);
    return true;
}

// Whether `block`, a user_message_chunk's content during our own prompt, is
// that prompt sent back: a block of it word for word (the same text, picture
// or file). A picture sent from the Claude app meanwhile is not.
bool AgentSession::isPromptEcho(const QJsonObject &block) const
{
    const QString type = block.value(u"type").toString();
    if (type == u"text"_s && block.value(u"text").toString().trimmed().isEmpty()) {
        return true; // nothing to show
    }
    const auto key = [](const QJsonObject &b) {
        const QString type = b.value(u"type").toString();
        if (type == u"text"_s) {
            return b.value(u"text").toString().trimmed();
        }
        if (type == u"image"_s || type == u"audio"_s) {
            return b.value(u"data").toString();
        }
        if (type == u"resource"_s) {
            return b.value(u"resource").toObject().value(u"uri").toString();
        }
        return b.value(u"uri").toString(); // resource_link
    };
    const QString wanted = key(block);
    return std::any_of(m_promptBlocks.cbegin(), m_promptBlocks.cend(), [&](const QJsonValue &sent) {
        return sent.toObject().value(u"type").toString() == type && key(sent.toObject()) == wanted;
    });
}

QString AgentSession::newDayLine(const QJsonArray &blocks)
{
    // Not on a chat's first message, which Claude's adapter names the chat after.
    if (!m_dailyClothes || !m_dressOffered || !m_chatHasTurn || blocks.isEmpty()) {
        return {};
    }
    // Not with a command ("/compact"): the adapter reads it from the message alone.
    const QJsonObject first = blocks.first().toObject();
    if (first.value(u"type").toString() == u"text"_s && first.value(u"text").toString().trimmed().startsWith(u'/')) {
        return {};
    }
    return PixelPeople::takeNewDayLine(pixelPersonAgent(), effectiveCwd());
}

void AgentSession::finishRemoteControlCommand(bool answered)
{
    const int command = std::exchange(m_remoteControlCommand, 0);
    const QString reply = std::exchange(m_remoteControlReply, QString()).trimmed();
    m_remoteControlMessageId.clear();
    if (command == 0) {
        return;
    }
    // The adapter's answers: "Remote Control is active. … <link> …", "Remote
    // Control is off. …", or "Could not start (stop) Remote Control: …". The
    // chat shows a notice of its own instead (see handleSessionUpdate).
    if (answered && !reply.contains(u"Could not"_s, Qt::CaseInsensitive)) {
        static const QRegularExpression link(u"https?://\\S+"_s);
        m_remoteControl = command > 0;
        m_remoteControlUrl = m_remoteControl ? link.match(reply).captured() : QString();
        m_chat->appendNotice(u"info"_s, !m_remoteControl ? u"Remote Control is off."_s
                             : m_remoteControlUrl.isEmpty() ? u"Remote Control is on. Carry on with this chat in the Claude app."_s
                             : u"Remote Control is on. Carry on with this chat in the Claude app, or in your browser: %1"_s.arg(m_remoteControlUrl));
        Q_EMIT remoteControlChanged();
        Q_EMIT remoteControlSwitched(m_remoteControl);
        return;
    }
    if (!reply.isEmpty()) {
        m_chat->appendNotice(u"warning"_s, reply);
    }
    Q_EMIT remoteControlChanged();
}

void AgentSession::beginRemoteTurn(bool fromPerson)
{
    m_remoteTurn = true;
    m_remoteTurnCancelled = false;
    m_tokenLog.turnStarted(u"remote"_s);
    m_turnByApp = !fromPerson; // before the status change, which devices hear of
    m_turnByNote = false;
    if (fromPerson) {
        m_noteTurnsInARow = 0;
    }
    m_promptBlocks = QJsonArray();
    setStatus(Prompting, fromPerson && m_remoteControl ? u"Working on a message from the Claude app…"_s : u"Working…"_s);
    Q_EMIT remoteTurnStarted();
}

void AgentSession::endRemoteTurn(const QString &stopReason)
{
    m_remoteTurn = false;
    m_remoteTurnTimer->stop();
    m_chat->flushPending();
    cancelPendingPermissions(u"Turn ended"_s);
    ChatMemory::setLastChat(effectiveCwd(), m_sessionId, m_agentId);
    if (stopReason == u"cancelled"_s) {
        m_chat->appendNotice(u"info"_s, u"Stopped."_s);
    }
    m_tokenLog.turnEnded(effectiveCwd(), m_sessionId, m_agentId, stopReason, m_contextUsed, {});
    setStatus(Ready);
    flushNamedImages(); // a reply's pictures before its turn ends, for devices
    Q_EMIT turnFinished(stopReason);
    refreshSessions();
}

void AgentSession::clearRemoteState()
{
    // A chat that ends takes its Remote Control with it.
    const bool changed = m_remoteControl || m_remoteControlCommand != 0;
    m_remoteControl = false;
    m_remoteControlUrl.clear();
    m_remoteControlCommand = 0;
    m_remoteControlReply.clear();
    m_remoteControlMessageId.clear();
    m_remoteTurn = false;
    m_remoteTurnCancelled = false;
    m_remoteTurnTimer->stop();
    m_remoteMessages.clear();
    if (changed) {
        Q_EMIT remoteControlChanged();
    }
}

bool AgentSession::sendPromptAs(const QString &text, const QStringList &attachments, bool byApp)
{
    if (text.trimmed().isEmpty() && attachments.isEmpty()) {
        return false;
    }
    if (m_status == Prompting || m_queuedPrompt) {
        return false;
    }
    if (m_status == AuthRequired) {
        m_chat->appendNotice(u"warning"_s, u"Sign in first (see the banner above), then send again."_s);
        return false;
    }
    QVariantList display;
    const QJsonArray blocks = buildPromptBlocks(text, attachments, &display);
    if (blocks.isEmpty()) {
        return false;
    }
    // While a saved chat replays, the message is shown after its history.
    if (!m_replaying) {
        m_chat->appendUser(text, display);
    }

    if (m_status == Ready && !m_sessionId.isEmpty()) {
        dispatchPrompt(blocks, byApp);
        return true;
    }
    // Not ready yet: send once the session exists.
    m_queuedPrompt = QueuedPrompt{blocks, text, display, !m_replaying, byApp};
    if (!m_peer->isRunning()) {
        start();
    } else if (m_initialized && m_sessionId.isEmpty() && m_status != CreatingSession) {
        createSession();
    }
    return true;
}

void AgentSession::dispatchPrompt(const QJsonArray &blocks, bool byApp, bool quiet, const std::optional<QJsonArray> &relay)
{
    // The model and effort are being switched after a compaction: the prompt
    // goes once they are, so it runs on the new ones. Busy meanwhile, so
    // nothing else starts a turn.
    if (m_modelSwitching) {
        m_turnByApp = byApp; // before the status change, which devices hear of
        m_afterSwitch = [this, blocks, byApp, quiet, relay] {
            dispatchPrompt(blocks, byApp, quiet, relay);
        };
        setStatus(Prompting);
        return;
    }
    m_turnByApp = byApp; // before the status change, which devices hear of
    m_turnByNote = m_noteTurnNext;
    m_noteTurnNext = false;
    if (!byApp) {
        m_noteTurnsInARow = 0; // a person wrote: notes may start turns again
    }
    // The day's first message from a person also brings the agent a line about
    // its clothes; the chat and devices show the message without it.
    QJsonArray sent = blocks;
    if (!byApp && !quiet) {
        if (const QString line = newDayLine(blocks); !line.isEmpty()) {
            sent.append(QJsonObject{{u"type"_s, u"text"_s}, {u"text"_s, line}});
        }
    }
    // The diagnostic log switched on or off since the agent was last told.
    if (!quiet && diagnosticLog() != m_agentHeardDiagnosticLog) {
        m_agentHeardDiagnosticLog = diagnosticLog();
        const QString notice = m_agentHeardDiagnosticLog
            ? u"(Plasma LLM: the user switched on this chat's diagnostic log. While it's on, the app writes down what passes between "
              "it and you, with the times: the ACP messages, your tool calls and their answers, and the app's own log, in a file "
              "on this computer (%1), with a summary next to it, to see how the app and its tools do. Nothing changes for you; "
              "if you'd rather it were off, say so to the user.)"_s.arg(FileUtils().displayPath(m_diagnosticLogPath))
            : u"(Plasma LLM: the user switched off this chat's diagnostic log.)"_s;
        sent.append(QJsonObject{{u"type"_s, u"text"_s}, {u"text"_s, notice}});
    }
    if (!quiet && !blocks.isEmpty() && !blocks.first().toObject().value(u"text").toString().trimmed().startsWith(u'/')) {
        if (const QString warning = takeUsageWarning(); !warning.isEmpty()) {
            sent.append(QJsonObject{{u"type"_s, u"text"_s}, {u"text"_s, warning}});
        }
        if (const QString entry = journalBack(); !entry.isEmpty()) {
            sent.append(QJsonObject{{u"type"_s, u"text"_s}, {u"text"_s, entry}});
        }
        // The user wrote before the agent's `then` was sent: it goes with
        // their message, which comes first, instead of a turn after it.
        if (!byApp && !m_compactThen.isEmpty()) {
            const QString then = std::exchange(m_compactThen, QString());
            m_compactThenDue = false;
            sent.append(QJsonObject{
                {u"type"_s, u"text"_s},
                {u"text"_s,
                 u"<system-reminder>\nFrom Plasma LLM, sent automatically, not the user's message: with compact_after_turn you "
                 "said you'd carry on with this after the compaction: %1\nThe user's message came first: answer it, and go back "
                 "to that only if it still fits.\n</system-reminder>"_s.arg(then)}});
        }
        if (const QString news = std::exchange(m_switchNews, QString()); !news.isEmpty()) {
            sent.append(QJsonObject{{u"type"_s, u"text"_s}, {u"text"_s, news}});
        }
        if (const QString line = journalNews(); !line.isEmpty()) {
            sent.append(QJsonObject{{u"type"_s, u"text"_s}, {u"text"_s, line}});
        }
        if (const QString line = journalStart(); !line.isEmpty()) {
            sent.append(QJsonObject{{u"type"_s, u"text"_s}, {u"text"_s, line}});
        }
        if (m_lastChatRecapDue) {
            m_lastChatRecapDue = false;
            // The pinned notes even when the last chat isn't told of: the user ticked them for every chat.
            if (const QString recap = m_tellLastChat ? lastChatRecap() : pinsForNewChat(); !recap.isEmpty()) {
                sent.append(QJsonObject{{u"type"_s, u"text"_s}, {u"text"_s, recap}});
            }
        }
    }
    if (m_diagnostics) {
        m_diagnostics->turnStarting(!byApp ? u"person"_s : m_turnByNote ? u"note"_s : u"app"_s);
    }
    if (!quiet) {
        if (const QString instructions = firstMessageInstructions(blocks); !instructions.isEmpty()) {
            sent.append(QJsonObject{{u"type"_s, u"text"_s}, {u"text"_s, instructions}});
            appendLog(u"The agent takes no system prompt: Plasma LLM's instructions went with the chat's first message."_s);
        } else if (const QString instructions = instructionsAfterCompaction(blocks); !instructions.isEmpty()) {
            m_instructionsBackDue = false;
            sent.append(QJsonObject{{u"type"_s, u"text"_s}, {u"text"_s, instructions}});
            appendLog(u"The agent takes no system prompt: sent Plasma LLM's instructions again after the compaction."_s);
        }
    }
    m_promptBlocks = sent;
    // Remote Control's command, typed or from the switch: its answer says
    // whether it is on (the adapter answers it without a model turn).
    static const QRegularExpression remoteCommand(u"^/remote-control(?:\\s+(\\S.*))?$"_s, QRegularExpression::DotMatchesEverythingOption);
    const QJsonObject first = blocks.size() == 1 ? blocks.first().toObject() : QJsonObject();
    const QRegularExpressionMatch remote = first.value(u"type").toString() == u"text"_s
        ? remoteCommand.match(first.value(u"text").toString().trimmed()) : QRegularExpressionMatch();
    if (remote.hasMatch()) {
        m_remoteControlCommand = remote.captured(1).trimmed().compare(u"off"_s, Qt::CaseInsensitive) == 0 ? -1 : 1;
        m_remoteControlReply.clear();
        m_remoteControlMessageId = u"plasmallm-remote-control-"_s + QUuid::createUuid().toString(QUuid::WithoutBraces);
        Q_EMIT remoteControlChanged();
    }
    setStatus(Prompting);
    const QString sessionId = m_sessionId;
    // A phone that joins later sees the prompt with the replies.
    // One id for the prompt's chunks, so a screen can tell two prompts in a
    // row apart (ACP's messageId; agents set their own on their messages).
    const QString messageId = u"plasmallm-"_s + QUuid::createUuid().toString(QUuid::WithoutBraces);
    const QJsonArray relayed = quiet ? QJsonArray() : relay.value_or(blocks);
    for (const QJsonValue &block : relayed) {
        recordUpdate(QJsonObject{
            {u"sessionId"_s, sessionId},
            {u"update"_s,
             withTabsMark(QJsonObject{{u"sessionUpdate"_s, u"user_message_chunk"_s}, {u"content"_s, block}, {u"messageId"_s, messageId}})}});
    }
    Q_EMIT promptSent(relayed, messageId);
    // One of the agent's slash commands, by its name only: its arguments may
    // be the user's words.
    static const QRegularExpression slashCommand(u"^/([A-Za-z][\\w:-]*)(?:\\s|$)"_s);
    const QString commandName = first.value(u"type").toString() == u"text"_s
        ? slashCommand.match(first.value(u"text").toString().trimmed()).captured(1) : QString();
    const bool isCommand = !commandName.isEmpty()
        && std::any_of(m_availableCommands.cbegin(), m_availableCommands.cend(), [&commandName](const QVariant &command) {
               return command.toMap().value(u"name"_s).toString() == commandName;
           });
    m_compactCommand = m_compacting || (isCommand && commandName == u"compact"_s);
    m_compactCardSeen = false;
    m_compactBeforeTokens = m_compactCommand ? m_contextUsed : 0;
    m_compactStartedAt = m_compactCommand ? nowMs() : 0;
    m_tokenLog.turnStarted(m_compacting ? u"compaction"_s : m_turnByNote ? u"note"_s : byApp ? u"app"_s : u"person"_s,
                           isCommand ? u"/"_s + commandName : QString());
    m_peer->sendRequest(
        u"session/prompt"_s,
        QJsonObject{{u"sessionId"_s, sessionId}, {u"prompt"_s, sent}},
        [this, sessionId](const QJsonValue &result) {
            if (sessionId != m_sessionId) {
                return; // a response for a session we already left
            }
            m_chat->flushPending();
            cancelPendingPermissions(u"Turn ended"_s);
            // The chat now has a turn, so the agent has saved it: reopen it next time.
            ChatMemory::setLastChat(effectiveCwd(), sessionId, m_agentId);
            m_chatHasTurn = true;
            const QString stopReason = result.toObject().value(u"stopReason").toString();
            if (stopReason == u"max_tokens"_s) {
                m_chat->appendNotice(u"warning"_s, u"The response stopped at the token limit."_s);
            } else if (stopReason == u"max_turn_requests"_s) {
                m_chat->appendNotice(u"warning"_s, u"The agent stopped after reaching its turn limit."_s);
            } else if (stopReason == u"refusal"_s) {
                m_chat->appendNotice(u"warning"_s, u"The agent declined to continue."_s);
            } else if (stopReason == u"cancelled"_s) {
                m_chat->appendNotice(u"info"_s, u"Stopped."_s);
            }
            finishRemoteControlCommand(true);
            // Non-Claude agents (Antigravity, Codex) don't emit Claude's
            // compact tool call. Set the "with the next message" reminders
            // straight away when /compact ends normally so the very next turn
            // gets the journal and (without systemPrompt) instructions, even
            // when the agent reports the smaller context only on that turn's
            // first usage_update (Antigravity 1.5.25, observed 2026-12-08).
            // The notice, token log entry and model-switch arming still wait
            // until a real context drop is seen.
            const bool wasCompactCommand = std::exchange(m_compactCommand, false);
            if (wasCompactCommand && !m_compactCardSeen && stopReason == u"end_turn"_s) {
                m_contextWarned = m_contextWarningDue = m_journalDue = false;
                m_journalBackDue = true;
                if (!m_supportsSystemPrompt) {
                    m_instructionsBackDue = true;
                }
                const qint64 durationMs = m_compactStartedAt > 0 ? qMax<qint64>(0, nowMs() - m_compactStartedAt) : 0;
                const qint64 before = m_compactBeforeTokens;
                const qint64 after = m_contextUsed;
                const QString by = m_compacting ? u"app"_s : u"command"_s;
                if (before > 0 && after > 0 && after < before) {
                    m_compactPending.reset();
                    finishPlainCompaction(by, before, after, durationMs);
                } else if (before > 0) {
                    m_compactPending = PendingCompact{by, before, durationMs};
                } else {
                    m_compactPending.reset();
                    appendLog(u"/compact ended with no drop in the context seen"_s);
                }
            } else if (!wasCompactCommand && m_compactPending) {
                m_compactPending.reset();
                appendLog(u"/compact ended with no drop in the context seen"_s);
            }
            m_tokenLog.turnEnded(effectiveCwd(), sessionId, m_agentId, stopReason, m_contextUsed, result.toObject());
            setStatus(Ready);
            flushNamedImages(); // a reply's pictures before its turn ends, for devices
            Q_EMIT turnFinished(stopReason);
            refreshSessions(); // titles and order change as chats go on
        },
        [this, sessionId](int code, const QString &message, const QJsonValue &data) {
            if (m_shuttingDown || sessionId != m_sessionId) {
                return;
            }
            cancelPendingPermissions(u"Turn ended"_s);
            if (std::exchange(m_compactCommand, false)) {
                m_compactPending.reset();
            }
            finishRemoteControlCommand(false);
            if (code == ProcessExitedCode) {
                return; // handleProcessExit reports this
            }
            if (code == AuthRequiredCode) {
                m_chat->appendNotice(u"error"_s, u"Sign-in required: "_s + describeError(code, message, data));
                setStatus(AuthRequired);
                flushNamedImages(); // a reply's pictures before its turn ends, for devices
                Q_EMIT turnFinished(u"error"_s);
                return;
            }
            m_chat->appendNotice(u"error"_s, describeError(code, message, data));
            m_tokenLog.turnEnded(effectiveCwd(), sessionId, m_agentId, u"error"_s, m_contextUsed, {});
            setStatus(Ready);
            flushNamedImages(); // a reply's pictures before its turn ends, for devices
            Q_EMIT turnFinished(u"error"_s);
        });
}

QString AgentSession::sendPromptBlocks(const QJsonArray &blocks, QString *reason)
{
    const auto refuse = [reason](const QString &code, const QString &message) {
        if (reason) {
            *reason = code;
        }
        return message;
    };
    if (blocks.isEmpty()) {
        return refuse(u"invalid_params"_s, u"The prompt is empty."_s);
    }
    if (m_status == AuthRequired) {
        return refuse(u"sign_in_needed"_s, u"Plasma LLM needs you to sign in to the agent first."_s);
    }
    if (m_status == Prompting || m_queuedPrompt) {
        return refuse(u"busy"_s, u"The agent is busy with a turn in Plasma LLM; wait for it, or stop it first."_s);
    }
    if (m_status != Ready || m_sessionId.isEmpty()) {
        return refuse(u"no_chat"_s, u"No chat is open in Plasma LLM yet."_s);
    }
    for (const QJsonValue &block : blocks) {
        appendContentChunk(u"user"_s, block.toObject());
    }
    m_chat->flushPending();
    dispatchPrompt(blocks);
    return {};
}

void AgentSession::forwardRequest(const QString &method,
                                  const QJsonObject &params,
                                  std::function<void(const QJsonValue &)> onResult,
                                  std::function<void(int, const QString &)> onError)
{
    if (!m_peer->isRunning() || !m_initialized) {
        if (onError) {
            onError(InternalErrorCode, u"The agent isn't running in Plasma LLM."_s);
        }
        return;
    }
    m_peer->sendRequest(method, params, std::move(onResult), [this, onError](int code, const QString &message, const QJsonValue &data) {
        if (onError) {
            onError(code, describeError(code, message, data));
        }
    });
}

QJsonObject AgentSession::sessionSetupJson() const
{
    QJsonObject out;
    for (auto it = m_sessionSetup.begin(); it != m_sessionSetup.end(); ++it) {
        if (it.key() != u"sessionId"_s) {
            out.insert(it.key(), it.value());
        }
    }
    QJsonObject modes = m_sessionSetup.value(u"modes").toObject();
    if (!modes.isEmpty()) {
        modes.insert(u"currentModeId"_s, m_currentModeId);
        out.insert(u"modes"_s, modes);
    }
    if (!m_configOptionsJson.isEmpty()) {
        out.insert(u"configOptions"_s, m_configOptionsJson);
    }
    return out;
}

void AgentSession::resetDeviceImages()
{
    m_deviceToolImages.clear();
    m_sendFileTools.clear();
    m_namedText.clear();
    m_namedMessageId = QJsonValue();
}

QJsonObject AgentSession::withLinkedImages(const QJsonObject &params)
{
    QJsonObject update = params.value(u"update").toObject();
    const QString type = update.value(u"sessionUpdate").toString();
    const QString id = update.value(u"toolCallId").toString();
    if ((type != u"tool_call"_s && type != u"tool_call_update"_s) || id.isEmpty()) {
        return params;
    }
    // Files a tool links to (Codex's view_image and saved pictures), or that
    // Claude's SendUserFile puts in front of the user.
    QStringList wanted;
    for (const QJsonValue &item : update.value(u"content").toArray()) {
        const QJsonObject block = item.toObject().value(u"content").toObject();
        if (item.toObject().value(u"type").toString() == u"content"_s && block.value(u"type").toString() == u"resource_link"_s) {
            wanted.append(block.value(u"uri").toString());
        }
    }
    const QString toolName = ToolNames::toolCallName(update);
    if (update.value(u"title").toString() == u"SendUserFile"_s || toolName == u"SendUserFile"_s) {
        m_sendFileTools.insert(id);
    }
    if (m_sendFileTools.contains(id)) {
        for (const QJsonValue &file : update.value(u"rawInput").toObject().value(u"files").toArray()) {
            wanted.append(file.toString());
        }
    }
    // An agent's choice to show a file: anywhere in the home or temp folder.
    const QString cwd = effectiveCwd();
    const QStringList roots = QStringList{QDir::homePath(), cwd, QDir::tempPath()} + extraAgentRoots();
    auto linked = m_deviceToolImages.find(id);
    bool added = false;
    for (const QString &where : std::as_const(wanted)) {
        if (linked != m_deviceToolImages.end() && linked->items.size() >= MaxLinkedImages) {
            break;
        }
        QString canonical;
        const QJsonObject image = imageBlockFor(where, cwd, roots, &canonical);
        if (image.isEmpty() || (linked != m_deviceToolImages.end() && linked->paths.contains(canonical))) {
            continue;
        }
        if (linked == m_deviceToolImages.end()) {
            linked = m_deviceToolImages.insert(id, LinkedImages());
        }
        linked->paths.append(canonical);
        linked->items.append(QJsonObject{{u"type"_s, u"content"_s}, {u"content"_s, image}});
        added = true;
    }
    if (linked == m_deviceToolImages.end()) {
        return params;
    }
    // In every content devices get for this tool, since a later update's
    // content replaces the earlier one; one without content keeps it (ACP).
    QJsonArray content;
    if (update.contains(u"content")) {
        content = update.value(u"content").toArray();
        if (hasImage(content)) {
            return params; // the agent's own picture (Codex's generated one)
        }
    } else if (!added) {
        return params;
    } else {
        for (const QJsonValue &item : earlierContent(m_sessionLog, update.value(u"toolCallId"))) {
            if (!linked->items.contains(item)) {
                content.append(item);
            }
        }
    }
    for (const QJsonValue &item : std::as_const(linked->items)) {
        content.append(item);
    }
    update.insert(u"content"_s, content);
    QJsonObject out = params;
    out.insert(u"update"_s, update);
    return out;
}

void AgentSession::collectNamedImages(const QJsonObject &update)
{
    m_namedMessageId = update.value(u"messageId");
    const QJsonObject content = update.value(u"content").toObject();
    if (content.value(u"type").toString() == u"text"_s && m_namedText.size() < MaxNamedText) {
        m_namedText += content.value(u"text").toString();
    }
}

void AgentSession::flushNamedImages()
{
    if (m_namedText.isEmpty()) {
        return;
    }
    const QString text = std::exchange(m_namedText, QString());
    const QJsonValue messageId = std::exchange(m_namedMessageId, QJsonValue());
    // Only in the chat's folder, the app's own pictures (screenshots), the
    // tablet's files and the extra agent paths (an agent's generated
    // pictures): a path in a reply isn't always meant to be shown.
    const QString cwd = effectiveCwd();
    const QStringList roots = QStringList{cwd, QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + u"/plasmallm"_s,
                                          QDir::homePath() + u"/Downloads/TabDeskAgent"_s}
        + extraAgentRoots();
    QStringList sent;
    for (const QString &path : imagePathsIn(text)) {
        QString canonical;
        const QJsonObject image = imageBlockFor(path, cwd, roots, &canonical);
        if (image.isEmpty() || sent.contains(canonical)) {
            continue;
        }
        sent.append(canonical);
        QJsonObject chunk{{u"sessionUpdate"_s, u"agent_message_chunk"_s}, {u"content"_s, image}};
        if (messageId.isString()) {
            chunk.insert(u"messageId"_s, messageId);
        }
        const QJsonObject params{{u"sessionId"_s, m_sessionId}, {u"update"_s, chunk}};
        recordUpdate(params);
        Q_EMIT agentUpdate(params);
        if (sent.size() == MaxLinkedImages) {
            break;
        }
    }
}

void AgentSession::recordUpdate(const QJsonObject &params)
{
    // Streamed text comes in many small chunks; one entry per message is
    // enough for a phone, and keeps a long chat small.
    const QJsonObject update = params.value(u"update").toObject();
    const QString type = update.value(u"sessionUpdate").toString();
    if (m_replaying && type == u"user_message_chunk"_s && update.value(u"content").toObject().value(u"type").toString() == u"text"_s) {
        // As the window shows it: without the reminders the agent added.
        QJsonObject content = update.value(u"content").toObject();
        const QString text = cleanReplayedUserText(content.value(u"text").toString());
        if (text.trimmed().isEmpty()) {
            return;
        }
        content.insert(u"text"_s, text);
        QJsonObject cleaned = update;
        cleaned.insert(u"content"_s, content);
        QJsonObject entry = params;
        entry.insert(u"update"_s, cleaned);
        m_sessionLog.append(entry);
        return;
    }
    if ((type == u"agent_message_chunk"_s || type == u"agent_thought_chunk"_s) && !m_sessionLog.isEmpty()) {
        QJsonObject lastParams = m_sessionLog.last().toObject();
        QJsonObject last = lastParams.value(u"update").toObject();
        const QJsonObject content = update.value(u"content").toObject();
        QJsonObject lastContent = last.value(u"content").toObject();
        if (last.value(u"sessionUpdate").toString() == type && last.value(u"messageId") == update.value(u"messageId")
            && content.value(u"type").toString() == u"text"_s && lastContent.value(u"type").toString() == u"text"_s) {
            lastContent.insert(u"text"_s, QString(lastContent.value(u"text").toString() + content.value(u"text").toString()));
            last.insert(u"content"_s, lastContent);
            lastParams.insert(u"update"_s, last);
            m_sessionLog.replace(m_sessionLog.size() - 1, lastParams);
            return;
        }
    }
    m_sessionLog.append(params);
    if (m_sessionLog.size() > MaxSessionLogEntries) {
        // Keep the newest part of a very long chat.
        QJsonArray kept;
        for (qsizetype i = m_sessionLog.size() - MaxSessionLogEntries * 9 / 10; i < m_sessionLog.size(); ++i) {
            kept.append(m_sessionLog.at(i));
        }
        m_sessionLogDropped += m_sessionLog.size() - kept.size();
        m_sessionLog = kept;
    }
}

void AgentSession::cancel()
{
    m_queuedPrompt.reset();
    if (m_status != Prompting || m_sessionId.isEmpty()) {
        return;
    }
    if (m_remoteTurn) {
        // Claude Code stops the turn; if no result comes, it ended anyway.
        m_remoteTurnCancelled = true;
        m_remoteTurnTimer->start(RemoteTurnStopMs);
    }
    m_peer->sendNotification(u"session/cancel"_s, QJsonObject{{u"sessionId"_s, m_sessionId}});
    cancelPendingPermissions(u"Cancelled"_s);
    setStatus(Prompting, u"Stopping…"_s);
    Q_EMIT cancelRequested();
}

void AgentSession::setMode(const QString &modeId)
{
    if (m_sessionId.isEmpty() || modeId.isEmpty() || modeId == m_currentModeId) {
        return;
    }
    const QString previous = m_currentModeId;
    m_currentModeId = modeId;
    // The raw options effectiveModeId() reads change at once too, not only
    // when the agent says so: a request in between is judged by the new mode.
    setModeOptionValue(modeId);
    Q_EMIT modesChanged();
    const QString sessionId = m_sessionId;
    m_peer->sendRequest(
        u"session/set_mode"_s,
        QJsonObject{{u"sessionId"_s, sessionId}, {u"modeId"_s, modeId}},
        {},
        [this, previous, modeId, sessionId](int code, const QString &message, const QJsonValue &data) {
            if (sessionId != m_sessionId) {
                return;
            }
            m_currentModeId = previous;
            if (effectiveModeId() == modeId) { // not already changed again
                setModeOptionValue(previous);
            }
            Q_EMIT modesChanged();
            m_chat->appendNotice(u"error"_s, u"Could not change mode: "_s + describeError(code, message, data));
        });
}

void AgentSession::setConfigOption(const QString &configId, const QVariant &value)
{
    changeConfigOption(configId, value, {});
}

void AgentSession::changeConfigOption(const QString &configId,
                                      const QVariant &value,
                                      std::function<void(const QJsonArray &, const QString &)> done,
                                      bool rememberPick)
{
    if (m_sessionId.isEmpty()) {
        if (done) {
            done({}, u"No chat is open."_s);
        }
        return;
    }
    QJsonObject params{{u"sessionId"_s, m_sessionId}, {u"configId"_s, configId}};
    const bool isBool = value.typeId() == QMetaType::Bool;
    const QJsonValue jsonValue = isBool ? QJsonValue(value.toBool()) : QJsonValue(value.toString());
    if (isBool) {
        params.insert(u"type"_s, u"boolean"_s);
    }
    params.insert(u"value"_s, jsonValue);
    // The user's pick (here or on a device) is kept for the next chats with
    // this agent in this folder.
    bool remember = false;
    for (const QJsonValue &v : std::as_const(m_configOptionsJson)) {
        if (v.toObject().value(u"id").toString() == configId) {
            remember = rememberPick && rememberedOption(v.toObject());
        }
    }
    const QString folder = effectiveCwd();
    const QString agent = m_agentId;

    // A mode pick also goes into the raw options effectiveModeId() reads, at
    // once (a request in between is judged by it), and is undone if the agent
    // refuses, so the app never believes in an `auto` the agent didn't enter.
    QString previousMode;
    const QString pickedMode = isBool ? QString() : value.toString();
    for (const QJsonValue &v : std::as_const(m_configOptionsJson)) {
        const QJsonObject option = v.toObject();
        if (option.value(u"id").toString() == configId && isModeOption(option)) {
            previousMode = effectiveModeId();
        }
    }
    if (!previousMode.isEmpty()) {
        setModeOptionValue(pickedMode);
    }

    // Optimistic local update so the UI does not snap back while waiting.
    for (QVariant &v : m_configOptions) {
        QVariantMap option = v.toMap();
        if (option.value(u"id"_s).toString() != configId) {
            continue;
        }
        option.insert(u"currentValue"_s, isBool ? QVariant(value.toBool()) : QVariant(value.toString()));
        const QVariantList choices = option.value(u"options"_s).toList();
        for (int i = 0; i < choices.size(); ++i) {
            if (choices.at(i).toMap().value(u"value"_s).toString() == value.toString()) {
                option.insert(u"currentIndex"_s, i);
            }
        }
        v = option;
    }
    Q_EMIT configOptionsChanged();

    const QString sessionId = m_sessionId;
    m_peer->sendRequest(
        u"session/set_config_option"_s,
        params,
        [this, sessionId, done, remember, folder, agent, configId, jsonValue](const QJsonValue &result) {
            if (remember) {
                ChatMemory::setAgentOption(folder, agent, configId, jsonValue);
            }
            if (sessionId != m_sessionId) {
                return;
            }
            const QJsonArray options = result.toObject().value(u"configOptions").toArray();
            if (!options.isEmpty()) {
                setConfigOptionsFromJson(options);
            }
            if (done) {
                done(m_configOptionsJson, {});
            }
        },
        [this, sessionId, done, previousMode, pickedMode](int code, const QString &message, const QJsonValue &data) {
            if (sessionId != m_sessionId) {
                return;
            }
            if (!previousMode.isEmpty() && effectiveModeId() == pickedMode) { // not already changed again
                setModeOptionValue(previousMode);
            }
            m_chat->appendNotice(u"error"_s, u"Could not change the setting: "_s + describeError(code, message, data));
            if (done) {
                done({}, describeError(code, message, data));
            }
        });
}

void AgentSession::authenticate(const QString &methodId)
{
    if (!m_initialized) {
        return;
    }
    setStatus(AuthRequired, u"Signing in…"_s);
    m_peer->sendRequest(
        u"authenticate"_s,
        QJsonObject{{u"methodId"_s, methodId}},
        [this](const QJsonValue &) {
            createSession();
        },
        [this](int code, const QString &message, const QJsonValue &data) {
            if (m_shuttingDown || code == ProcessExitedCode) {
                return;
            }
            setStatus(AuthRequired, u"Sign-in failed: %1"_s.arg(describeError(code, message, data)));
        });
}

bool AgentSession::runTerminalLogin(const QString &methodId)
{
    QVariantMap method;
    for (const QVariant &v : std::as_const(m_authMethods)) {
        if (v.toMap().value(u"id"_s).toString() == methodId) {
            method = v.toMap();
            break;
        }
    }
    if (method.isEmpty()) {
        return false;
    }

    QString program = method.value(u"terminalCommand"_s).toString();
    QStringList args;
    if (!program.isEmpty()) {
        args = method.value(u"terminalArgs"_s).toStringList();
    } else {
        program = m_resolvedProgram;
        args = m_resolvedArguments + method.value(u"args"_s).toStringList();
    }
    if (program.isEmpty()) {
        return false;
    }

    struct Terminal {
        QString name;
        QStringList prefix;
    };
    const QList<Terminal> terminals{
        {u"konsole"_s, {u"-e"_s}},
        {u"gnome-terminal"_s, {u"--"_s}},
        {u"kitty"_s, {}},
        {u"alacritty"_s, {u"-e"_s}},
        {u"foot"_s, {}},
        {u"xterm"_s, {u"-e"_s}},
    };
    for (const Terminal &terminal : terminals) {
        const QString exe = QStandardPaths::findExecutable(terminal.name);
        if (exe.isEmpty()) {
            continue;
        }
        QProcess process;
        process.setProgram(exe);
        process.setArguments(terminal.prefix + QStringList{program} + args);
        process.setWorkingDirectory(QFileInfo(m_workingDirectory).isDir() ? m_workingDirectory : QDir::homePath());
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        const QVariantMap extraEnv = method.value(u"env"_s).toMap();
        for (auto it = extraEnv.cbegin(); it != extraEnv.cend(); ++it) {
            env.insert(it.key(), it.value().toString());
        }
        process.setProcessEnvironment(env);
        appendLog(u"Running sign-in in %1: %2 %3"_s.arg(terminal.name, program, args.join(u' ')));
        return process.startDetached();
    }
    m_chat->appendNotice(u"error"_s, u"No terminal emulator found. Run this yourself, then press Retry:\n%1 %2"_s.arg(program, args.join(u' ')));
    return false;
}

// ---------------------------------------------------------------- incoming

void AgentSession::handleRequest(const QJsonValue &id, const QString &method, const QJsonObject &params)
{
    if (method == u"session/request_permission"_s) {
        handlePermissionRequest(id, params);
    } else if (method == u"fs/read_text_file"_s) {
        handleReadTextFile(id, params);
    } else if (method == u"fs/write_text_file"_s) {
        handleWriteTextFile(id, params);
    } else {
        m_peer->sendError(id, MethodNotFoundCode, u"Method not supported by Plasma LLM: "_s + method);
    }
}

void AgentSession::handleNotification(const QString &method, const QJsonObject &params)
{
    if (method == u"session/update"_s) {
        handleSessionUpdate(params);
    }
}

void AgentSession::handleSessionUpdate(const QJsonObject &params)
{
    const QString sessionId = params.value(u"sessionId").toString();
    if (m_staleSessions.contains(sessionId)) {
        return;
    }
    if (!m_sessionId.isEmpty() && !sessionId.isEmpty() && sessionId != m_sessionId) {
        return;
    }
    const QJsonObject update = params.value(u"update").toObject();
    const QString type = update.value(u"sessionUpdate").toString();
    // Output while no turn runs: a turn from elsewhere (see remoteTurnStarted),
    // so devices hear that it started before its first update.
    const bool output = type == u"agent_message_chunk"_s || type == u"agent_thought_chunk"_s || type == u"user_message_chunk"_s
        || type == u"tool_call"_s;
    if (output && m_status == Ready && !m_replaying && !m_sessionId.isEmpty()) {
        beginRemoteTurn(type == u"user_message_chunk"_s);
    }
    // An agent's echo of our own prompt: the prompt is shown and recorded
    // already, and devices have it (promptSent), so the echo goes nowhere.
    // Claude's adapter sends none, only messages typed elsewhere (the Claude
    // app over Remote Control), which are shown, also during our own turn.
    if (type == u"user_message_chunk"_s && m_status == Prompting && !m_remoteTurn && !m_replaying) {
        if (isPromptEcho(update.value(u"content").toObject())) {
            return;
        }
    }
    if (m_remoteTurn && !m_remoteTurnCancelled) {
        m_remoteTurnTimer->start(RemoteTurnQuietMs);
    }
    // A message typed elsewhere (the Claude app over Remote Control): live,
    // every user message that isn't our prompt's echo (gone above); in a
    // replay, those remembered by their id (the agent keeps it). Marked for
    // the chat and, as `_meta.plasmallm.remote`, for devices (protocol 6).
    bool remote = false;
    bool steered = false;
    QJsonObject relayed = params;
    if (type == u"user_message_chunk"_s) {
        const QString messageId = update.value(u"messageId").toString();
        if (m_replaying) {
            remote = !messageId.isEmpty() && m_remoteMessages.contains(messageId);
        } else {
            remote = true;
            if (!messageId.isEmpty() && !m_remoteMessages.contains(messageId)) {
                m_remoteMessages.insert(messageId);
                ChatMemory::addRemoteMessage(m_sessionId, messageId);
            }
        }
        // One the user sent into a turn (sendPrompt), by its words: the
        // agent's history doesn't say. Its pictures have its id.
        if (m_replaying && !remote) {
            const QJsonObject content = update.value(u"content").toObject();
            if (content.value(u"type").toString() == u"text"_s) {
                steered = m_steeredMessages.contains(ChatMemory::steeredKey(cleanReplayedUserText(content.value(u"text").toString())));
                m_replaySteeredId = steered ? messageId : QString();
            } else {
                steered = !messageId.isEmpty() && messageId == m_replaySteeredId;
            }
        }
        // The user's /all or /msg, as a replay has it (protocol 29).
        relayed.insert(u"update"_s, withTabsMark(update));
        if (remote || steered) {
            QJsonObject flagged = relayed.value(u"update").toObject();
            QJsonObject meta = flagged.value(u"_meta").toObject();
            QJsonObject ours = meta.value(u"plasmallm").toObject();
            ours.insert(remote ? u"remote"_s : u"steered"_s, true);
            meta.insert(u"plasmallm"_s, ours);
            flagged.insert(u"_meta"_s, meta);
            relayed.insert(u"update"_s, flagged);
        }
    }
    // The answer to /remote-control (the switch's, or typed) comes as the
    // agent's text without an id, so it ran into the reply before it (the
    // switch's command isn't shown). The chat shows a notice of its own once
    // it is answered; devices get the text with an id of its own (protocol 7).
    const bool remoteControlAnswer = type == u"agent_message_chunk"_s && m_remoteControlCommand != 0 && !m_replaying;
    if (remoteControlAnswer && update.value(u"messageId").toString().isEmpty()) {
        QJsonObject withId = relayed.value(u"update").toObject();
        withId.insert(u"messageId"_s, m_remoteControlMessageId);
        relayed.insert(u"update"_s, withId);
    }
    if (type == u"session_info_update"_s && update.value(u"title").isString()) {
        QJsonObject titled = relayed.value(u"update").toObject();
        titled.insert(u"title"_s, cleanChatTitle(update.value(u"title").toString()));
        relayed.insert(u"update"_s, titled);
    }
    // Plasma LLM's own /all and /msg, in the window, for devices' suggestions
    // (protocol 29); the window's message box adds them itself.
    if (type == u"available_commands_update"_s && m_noteBoard) {
        QJsonObject listed = relayed.value(u"update").toObject();
        QJsonArray commands = listed.value(u"availableCommands").toArray();
        commands.prepend(QJsonObject{{u"name"_s, u"msg"_s},
                                     {u"description"_s, u"Send this message to the tabs you name"_s},
                                     {u"input"_s, QJsonObject{{u"hint"_s, u"tab names, then the message"_s}}}});
        commands.prepend(QJsonObject{{u"name"_s, u"all"_s}, {u"description"_s, u"Send this message to every tab's agent"_s}});
        listed.insert(u"availableCommands"_s, commands);
        relayed.insert(u"update"_s, listed);
    }
    relayed = withRawOutputImages(relayed, m_sessionLog);
    relayed = withLinkedImages(relayed);
    // The pictures the reply before named go after it (protocol 18).
    if (type != u"agent_message_chunk"_s || update.value(u"messageId") != m_namedMessageId) {
        flushNamedImages();
    }
    recordUpdate(relayed);
    Q_EMIT agentUpdate(relayed);
    if (type == u"agent_message_chunk"_s) {
        collectNamedImages(update);
    }

    if (!m_replaying && m_status == Prompting && (type == u"agent_message_chunk"_s || type == u"agent_thought_chunk"_s) && !remoteControlAnswer) {
        m_lastChunk = type == u"agent_thought_chunk"_s ? u"thought"_s : u"message"_s;
        updateActivity();
    }
    if (type == u"agent_message_chunk"_s) {
        if (remoteControlAnswer) {
            m_remoteControlReply += update.value(u"content").toObject().value(u"text").toString();
        } else {
            appendContentChunk(u"agent"_s, update.value(u"content").toObject());
        }
    } else if (type == u"agent_thought_chunk"_s) {
        appendContentChunk(u"thought"_s, update.value(u"content").toObject());
    } else if (type == u"user_message_chunk"_s) {
        // Our own prompt is already shown; only replays (session/load) need this.
        if (m_replaying) {
            QJsonObject block = update.value(u"content").toObject();
            if (block.value(u"type").toString() == u"text"_s) {
                const QString text = cleanReplayedUserText(block.value(u"text").toString());
                if (text.trimmed().isEmpty()) {
                    return;
                }
                block.insert(u"text"_s, text);
            }
            appendContentChunk(u"user"_s, block, remote, remote || steered ? update.value(u"messageId").toString() : QString());
            if (steered) {
                m_chat->markLastSteered();
            }
        } else if (!update.value(u"content").toObject().value(u"text").toString().startsWith(InstructionsMarkPrefix)) {
            // (An agent echoing our prompt keeps any instructions block out of the chat.)
            appendContentChunk(u"user"_s, update.value(u"content").toObject(), true, update.value(u"messageId").toString());
        }
    } else if (type == u"tool_call"_s) {
        applyToolCall(update, true);
    } else if (type == u"tool_call_update"_s) {
        applyToolCall(update, false);
    } else if (type == u"plan"_s) {
        setPlanEntriesFromJson(update.value(u"entries").toArray());
        m_planMarkdown.clear();
        m_planTitle.clear();
        m_progressSteps.clear();
        Q_EMIT planChanged();
    } else if (type == u"plan_update"_s) {
        const QJsonObject plan = update.value(u"plan").toObject();
        if (plan.value(u"type").toString() == u"markdown"_s) {
            m_planMarkdown = plan.value(u"content").toString();
        } else {
            setPlanEntriesFromJson(plan.value(u"entries").toArray());
        }
        Q_EMIT planChanged();
    } else if (type == u"plan_removed"_s) {
        m_planEntries.clear();
        m_planMarkdown.clear();
        m_planTitle.clear();
        m_progressSteps.clear();
        Q_EMIT planChanged();
    } else if (type == u"available_commands_update"_s) {
        m_availableCommands.clear();
        for (const QJsonValue &v : update.value(u"availableCommands").toArray()) {
            const QJsonObject c = v.toObject();
            m_availableCommands.append(QVariantMap{
                {u"name"_s, c.value(u"name").toString()},
                {u"description"_s, c.value(u"description").toString()},
                {u"hint"_s, c.value(u"input").toObject().value(u"hint").toString()},
            });
        }
        Q_EMIT availableCommandsChanged();
    } else if (type == u"current_mode_update"_s) {
        m_currentModeId = update.value(u"currentModeId").toString();
        // Keep a configOptions mode entry in sync so effectiveModeId() sees a
        // lone current_mode_update (without a follow-up config_option_update).
        setModeOptionValue(m_currentModeId);
        Q_EMIT modesChanged();
    } else if (type == u"config_option_update"_s) {
        setConfigOptionsFromJson(update.value(u"configOptions").toArray());
    } else if (type == u"session_info_update"_s) {
        if (update.value(u"title").isString()) {
            m_sessionTitle = cleanChatTitle(update.value(u"title").toString());
            Q_EMIT sessionChanged();
        }
    } else if (type == u"usage_update"_s) {
        // Every result brings its cost, and nothing else does: the end of a
        // turn from elsewhere (after the usage is shown, below).
        const bool turnOver = m_remoteTurn && update.contains(u"cost"_s);
        auto endTurn = qScopeGuard([this, turnOver] {
            if (turnOver && m_remoteTurn) {
                endRemoteTurn(m_remoteTurnCancelled ? u"cancelled"_s : u"end_turn"_s);
            }
        });
        const bool newNumbers = m_contextUsed != update.value(u"used").toInteger();
        m_contextUsed = update.value(u"used").toInteger();
        m_contextSize = update.value(u"size").toInteger();
        if (newNumbers && !m_replaying) {
            lookStepEnded(); // a request to the model started or ended
        }
        if (!m_replaying && m_compactPending) {
            const PendingCompact pending = *std::exchange(m_compactPending, std::nullopt);
            if (m_contextUsed > 0 && m_contextUsed < pending.before) {
                finishPlainCompaction(pending.by, pending.before, m_contextUsed, pending.durationMs);
            } else {
                appendLog(u"/compact ended with no drop in the context seen"_s);
            }
        }
        if (const QString model = update.value(u"_meta").toObject().value(u"_claude/model").toString(); !model.isEmpty()) {
            m_claudeModel = model;
        }
        // Compacted (by us or by the agent), so the next time it passes the
        // point it is compacted again.
        if (const qint64 point = appCompactPoint(); point > 0 && m_contextUsed < point) {
            m_compactArmed = true;
        }
        // The plan's use comes with some of Claude's updates, the cost with
        // a turn's result: an update without one keeps the last.
        if (const QJsonObject rateLimit = update.value(u"_meta").toObject().value(u"_claude/rateLimit").toObject(); !rateLimit.isEmpty()) {
            m_reportsPlanUsage = true;
            PlanUsage::instance()->update(rateLimit);
        }
        const QJsonObject cost = update.value(u"cost").toObject();
        if (!cost.isEmpty() && !m_replaying) {
            m_tokenLog.costReported(cost.value(u"amount").toDouble());
        }
        if (!cost.isEmpty()) {
            const QString currency = cost.value(u"currency").toString();
            const QString amount = QString::number(cost.value(u"amount").toDouble(), 'f', 2);
            m_costText = currency == u"USD"_s ? QString(u"$"_s + amount) : QString(amount + u" "_s + currency);
        }
        checkUsageWarnings();
        promptCacheSoon();
        Q_EMIT usageChanged();
    } else if (type == u"notice"_s) {
        const QString severity = update.value(u"severity").toString();
        const QString title = update.value(u"title").toString();
        const QString description = update.value(u"description").toString();
        m_chat->appendNotice(severity.isEmpty() ? u"info"_s : severity, description.isEmpty() ? title : QString(title + u"\n"_s + description));
        // Claude's adapter from 0.119 starts Remote Control with a chat when
        // Claude Code asks for it (its remoteControlAtStartup setting): the
        // switch follows, without counting as the user's choice to restore.
        if (title == u"Remote Control connected"_s && m_remoteControlCommand == 0) {
            static const QRegularExpression link(u"https?://\\S+"_s);
            m_remoteControl = true;
            m_remoteControlUrl = link.match(description).captured();
            Q_EMIT remoteControlChanged();
        }
    } else {
        appendLog(u"(session update not shown: %1)"_s.arg(type));
    }
}

void AgentSession::appendContentChunk(const QString &kind, const QJsonObject &block, bool remote, const QString &messageId)
{
    const QString type = block.value(u"type").toString();
    if (type == u"text"_s) {
        m_chat->appendStreamText(kind, block.value(u"text").toString(), remote, messageId);
    } else if (type == u"image"_s) {
        const QString url = saveImage(block.value(u"data").toString(), block.value(u"mimeType").toString());
        if (url.isEmpty()) {
            return;
        }
        if (kind == u"agent"_s) {
            m_chat->appendAgentImage(url);
        } else if (kind == u"user"_s) {
            // The user's message is plain text: the picture goes with it as an attachment, when it is one.
            const QString path = QUrl(url).toLocalFile();
            if (QImageReader(path).canRead()) {
                m_chat->appendUserImage(path, remote, messageId);
            } else {
                appendLog(u"A picture in the user's message couldn't be read, so the chat doesn't show it: %1"_s.arg(path));
            }
        } else {
            m_chat->appendStreamText(kind, u"\n\n![image](%1)\n\n"_s.arg(url), remote, messageId);
        }
    } else if (type == u"resource_link"_s) {
        const QString uri = block.value(u"uri").toString();
        const QString name = block.value(u"name").toString();
        m_chat->appendStreamText(kind, u"[%1](%2)"_s.arg(name.isEmpty() ? uri : name, uri), remote, messageId);
    } else if (type == u"resource"_s) {
        const QJsonObject resource = block.value(u"resource").toObject();
        const QString uri = resource.value(u"uri").toString();
        const QString text = resource.value(u"text").toString();
        if (!text.isEmpty()) {
            m_chat->appendStreamText(kind, u"\n\n`%1`\n```\n%2\n```\n\n"_s.arg(uri, text), remote, messageId);
        } else {
            m_chat->appendStreamText(kind, u"[%1](%1)"_s.arg(uri), remote, messageId);
        }
    } else if (type == u"audio"_s) {
        m_chat->appendStreamText(kind, u"[audio]"_s, remote, messageId);
    }
}

QVariantMap AgentSession::convertContentBlock(const QJsonObject &block)
{
    const QString type = block.value(u"type").toString();
    if (type == u"text"_s) {
        return {{u"type"_s, u"text"_s}, {u"text"_s, block.value(u"text").toString()}};
    }
    if (type == u"image"_s) {
        const QString url = saveImage(block.value(u"data").toString(), block.value(u"mimeType").toString());
        if (url.isEmpty()) {
            return {};
        }
        return {{u"type"_s, u"image"_s}, {u"source"_s, url}};
    }
    if (type == u"resource_link"_s) {
        return {{u"type"_s, u"link"_s}, {u"uri"_s, block.value(u"uri").toString()}, {u"name"_s, block.value(u"name").toString()}};
    }
    if (type == u"resource"_s) {
        const QJsonObject resource = block.value(u"resource").toObject();
        return {{u"type"_s, u"resource"_s}, {u"uri"_s, resource.value(u"uri").toString()}, {u"text"_s, resource.value(u"text").toString()}};
    }
    return {};
}

QVariantList AgentSession::convertToolContent(const QJsonArray &content, QList<DiffInfo> *diffs)
{
    QVariantList out;
    for (const QJsonValue &v : content) {
        const QJsonObject c = v.toObject();
        const QString type = c.value(u"type").toString();
        if (type == u"content"_s) {
            const QVariantMap block = convertContentBlock(c.value(u"content").toObject());
            if (!block.isEmpty()) {
                out.append(block);
            }
        } else if (type == u"diff"_s) {
            const QString path = c.value(u"path").toString();
            const QJsonValue oldText = c.value(u"oldText");
            const bool isNewFile = oldText.isNull() || oldText.isUndefined();
            const LineDiff::Result result = LineDiff::compute(oldText.toString(), c.value(u"newText").toString());
            out.append(QVariantMap{
                {u"type"_s, u"diff"_s},
                {u"path"_s, path},
                {u"isNew"_s, isNewFile},
                {u"lines"_s, LineDiff::toVariant(result)},
                {u"added"_s, result.added},
                {u"removed"_s, result.removed},
                {u"truncated"_s, result.truncated},
            });
            if (diffs) {
                diffs->append(DiffInfo{path, result.added, result.removed});
            }
        } else if (type == u"terminal"_s) {
            const QString terminalId = c.value(u"terminalId").toString();
            const TerminalState state = m_terminals.value(terminalId);
            out.append(QVariantMap{
                {u"type"_s, u"terminal"_s},
                {u"terminalId"_s, terminalId},
                {u"output"_s, state.output},
                {u"exitCode"_s, state.exitCode},
                {u"exited"_s, state.exited},
            });
        }
    }
    return out;
}

void AgentSession::processTerminalMeta(const QJsonObject &meta)
{
    if (meta.isEmpty()) {
        return;
    }
    QSet<QString> changed;
    const QJsonObject output = meta.value(u"terminal_output").toObject();
    if (!output.isEmpty()) {
        const QString id = output.value(u"terminal_id").toString();
        m_terminals[id].output = keepTail(output.value(u"data").toString(), MaxTerminalChars);
        changed.insert(id);
    }
    const QJsonObject delta = meta.value(u"terminal_output_delta").toObject();
    if (!delta.isEmpty()) {
        const QString id = delta.value(u"terminal_id").toString();
        TerminalState &state = m_terminals[id];
        state.output = keepTail(state.output + delta.value(u"data").toString(), MaxTerminalChars);
        changed.insert(id);
    }
    const QJsonObject exit = meta.value(u"terminal_exit").toObject();
    if (!exit.isEmpty()) {
        const QString id = exit.value(u"terminal_id").toString();
        TerminalState &state = m_terminals[id];
        state.exited = true;
        state.exitCode = exit.value(u"exit_code").isDouble() ? exit.value(u"exit_code").toInt() : -1;
        changed.insert(id);
    }
    for (const QString &id : std::as_const(changed)) {
        const TerminalState state = m_terminals.value(id);
        m_chat->updateTerminal(id, state.output, state.exitCode, state.exited);
    }
}

void AgentSession::applyToolCall(const QJsonObject &update, bool isNew)
{
    const QString id = update.value(u"toolCallId").toString();
    if (id.isEmpty()) {
        return;
    }
    // Terminal output first, so terminal content picks up the latest state.
    processTerminalMeta(update.value(u"_meta").toObject());
    if (!m_replaying) {
        trackTool(update, isNew);
        m_tokenLog.toolUpdate(update);
    }

    QVariantMap patch;
    if (update.value(u"title").isString()) {
        patch.insert(u"title"_s, update.value(u"title").toString());
    } else if (isNew) {
        patch.insert(u"title"_s, u"Tool call"_s);
    }
    // Claude's compaction: what it did, in a few words (instead of its rawOutput's JSON).
    const QString toolName = ToolNames::toolCallName(update);
    bool compactSaid = false;
    if (toolName == u"compact"_s) {
        const QJsonObject facts = update.value(u"rawOutput").toObject();
        // "idle": Claude's adapter from 0.119 compacting a chat left idle.
        const QString trigger = facts.value(u"trigger").toString();
        const bool byItself = trigger == u"automatic"_s || trigger == u"idle"_s;
        if (facts.value(u"preTokens").isDouble() && facts.value(u"postTokens").isDouble()) {
            compactSaid = true;
            patch.insert(u"title"_s,
                         u"%1 the chat: %2 → %3 tokens%4"_s.arg(byItself ? u"The agent compacted"_s : u"Compacted"_s,
                                                                tokensText(facts.value(u"preTokens").toInteger()),
                                                                tokensText(facts.value(u"postTokens").toInteger()),
                                                                tookText(qRound64(facts.value(u"durationMs").toDouble()))));
            if (byItself && !m_replaying) {
                m_agentCompactSeenAt = facts.value(u"preTokens").toInteger(); // its own point, for the bar
            }
            if (!m_replaying) {
                m_compactCardSeen = true;
                if (!m_supportsSystemPrompt) {
                    m_instructionsBackDue = true;
                }
                compactionSeen(); // a switch the user approved, when this turn ends
                // Once Claude Code has written it down; if it's later than
                // that, when the turn ends (readPromptCache).
                m_skillTextsDue = QDateTime::currentDateTime();
                m_skillTextsOf = facts.value(u"postTokens").toInteger();
                QTimer::singleShot(2000, this, &AgentSession::tellSkillTexts);
            }
            // Its last journal entry goes back into the running turn when it
            // compacted by itself, else with the next message. Once per card.
            if (!m_replaying && !std::exchange(m_journalBackDue, true) && !m_compacting) {
                QTimer::singleShot(0, this, &AgentSession::steerJournalBack);
            }
        } else if (isNew || update.value(u"title").isString()) {
            patch.insert(u"title"_s, u"Compacting the chat"_s);
        }
    }
    if (update.value(u"kind").isString()) {
        patch.insert(u"toolKind"_s, update.value(u"kind").toString());
    }
    const QString status = update.value(u"status").toString();
    if (!status.isEmpty()) {
        patch.insert(u"toolStatus"_s, status);
    }
    // How long it ran: from when it started running (not while it waited for
    // approval) to when it finished. Replayed history has no meaningful times.
    if (!m_replaying) {
        const qint64 now = nowMs();
        const bool finished = status == u"completed"_s || status == u"failed"_s;
        if (isNew && !m_toolStartedAt.contains(id)) {
            m_toolStartedAt.insert(id, now);
            patch.insert(u"startedAt"_s, now);
        }
        if (status == u"in_progress"_s && !m_toolRunning.contains(id)) {
            m_toolRunning.insert(id);
            m_toolStartedAt.insert(id, now);
            patch.insert(u"startedAt"_s, now);
        }
        if (finished && m_toolStartedAt.contains(id)) {
            patch.insert(u"finishedAt"_s, now);
            m_toolStartedAt.remove(id);
            m_toolRunning.remove(id);
        }
    }
    if (update.value(u"content").isArray()) {
        QList<DiffInfo> diffs;
        patch.insert(u"content"_s, convertToolContent(update.value(u"content").toArray(), &diffs));
        if (!diffs.isEmpty()) {
            int added = 0;
            int removed = 0;
            for (const DiffInfo &d : std::as_const(diffs)) {
                added += d.added;
                removed += d.removed;
            }
            patch.insert(u"added"_s, added);
            patch.insert(u"removed"_s, removed);
            m_toolDiffs.insert(id, diffs);
        }
    }
    QStringList locationPaths;
    if (update.value(u"locations").isArray()) {
        QVariantList locations;
        for (const QJsonValue &v : update.value(u"locations").toArray()) {
            const QJsonObject l = v.toObject();
            const QString path = l.value(u"path").toString();
            locations.append(QVariantMap{{u"path"_s, path}, {u"line"_s, l.value(u"line").toInt()}});
            locationPaths.append(path);
        }
        patch.insert(u"locations"_s, locations);
    }
    if (update.contains(u"rawInput")) {
        patch.insert(u"rawInput"_s, prettyJson(update.value(u"rawInput")));
        // A progress tool (a "progress bar" mod such as godot-progress, or
        // Antigravity's update_steps): its steps become the plan, so the plan
        // strip and tab show them.
        const auto [mcpServer, mcpTool] = ToolNames::splitMcpToolName(toolName);
        const bool isProgress = toolName == u"progress"_s || toolName.endsWith(u"__progress"_s) || mcpTool == u"progress"_s
            || toolName == u"update_steps"_s;
        if (isProgress && update.value(u"rawInput").isObject()) {
            applyProgressCall(update.value(u"rawInput").toObject());
        }
    }
    if (update.contains(u"rawOutput") && !compactSaid) {
        patch.insert(u"rawOutput"_s, prettyJson(update.value(u"rawOutput")));
    }
    m_chat->upsertTool(id, patch);

    if (m_replaying) {
        // History, not this chat's work: don't list these edits as changes.
        m_toolDiffs.remove(id);
        return;
    }
    // Where the agent works, which the code tools follow: a command's leading
    // cd as soon as it's known, a file once its edit is done.
    if (const QString command = ToolNames::toolCommandInput(update.value(u"rawInput").toObject()); !command.isEmpty()) {
        workPlaces().commandRan(command);
    }
    QStringList edited;
    if (status == u"completed"_s) {
        const QList<DiffInfo> diffs = m_toolDiffs.take(id);
        for (const DiffInfo &d : diffs) {
            recordChange(d);
            workPlaces().edited(d.path);
            edited.append(d.path);
            Q_EMIT fileChanged(d.path);
        }
        const QString kind = m_chat->toolKind(id);
        if (diffs.isEmpty() && (kind == u"edit"_s || kind == u"delete"_s || kind == u"move"_s)) {
            for (const QString &path : std::as_const(locationPaths)) {
                workPlaces().edited(path);
                edited.append(path);
                Q_EMIT fileChanged(path);
            }
        }
    } else if (status == u"failed"_s) {
        m_toolDiffs.remove(id);
    }
    // The code map's answer to a repeated search (agentsearchanswer.cpp).
    searchAnswerToolUpdate(id, update, status, edited);
    // Steps that look at one thing each (agentlooks.cpp).
    lookToolUpdate(id, update);
}

QString AgentSession::effectiveModeId() const
{
    for (const QJsonValue &v : m_configOptionsJson) {
        const QJsonObject o = v.toObject();
        if (isModeOption(o)) {
            const QString value = o.value(u"currentValue").toString();
            if (!value.isEmpty()) {
                return value;
            }
        }
    }
    return m_currentModeId;
}

void AgentSession::setModeOptionValue(const QString &modeId)
{
    if (modeId.isEmpty()) {
        return;
    }
    QJsonArray updated;
    bool changed = false;
    for (const QJsonValue &v : std::as_const(m_configOptionsJson)) {
        QJsonObject o = v.toObject();
        if (isModeOption(o) && o.value(u"currentValue").toString() != modeId) {
            o.insert(u"currentValue"_s, modeId);
            changed = true;
        }
        updated.append(o);
    }
    if (changed) {
        setConfigOptionsFromJson(updated);
    }
}

void AgentSession::handlePermissionRequest(const QJsonValue &id, const QJsonObject &params)
{
    const QJsonObject toolCall = params.value(u"toolCall").toObject();
    const QString toolCallId = toolCall.value(u"toolCallId").toString();
    if (!toolCallId.isEmpty()) {
        applyToolCall(toolCall, !m_chat->hasTool(toolCallId));
    }

    QString title = toolCall.value(u"title").toString();
    if (title.isEmpty()) {
        title = m_chat->toolTitle(toolCallId);
    }
    if (title.isEmpty()) {
        title = u"Use a tool"_s;
    }
    QString kind = toolCall.value(u"kind").toString();
    if (kind.isEmpty()) {
        kind = m_chat->toolKind(toolCallId);
    }

    QVariantList options;
    for (const QJsonValue &v : params.value(u"options").toArray()) {
        const QJsonObject o = v.toObject();
        options.append(QVariantMap{
            {u"optionId"_s, o.value(u"optionId").toString()},
            {u"name"_s, o.value(u"name").toString()},
            {u"kind"_s, o.value(u"kind").toString()},
        });
    }
    if (options.isEmpty()) {
        m_peer->sendError(id, InvalidParamsCode, u"Permission request without options"_s);
        return;
    }

    // Without an "Always allow" of the agent's own, the app offers one for the chat.
    const QString sessionId = params.value(u"sessionId").toString(m_sessionId);
    QString allowOnce;
    bool agentAlways = false;
    qsizetype allowAt = -1;
    for (qsizetype i = 0; i < options.size(); ++i) {
        const QVariantMap option = options.at(i).toMap();
        agentAlways = agentAlways || option.value(u"kind"_s).toString() == u"allow_always"_s;
        if (allowOnce.isEmpty() && option.value(u"kind"_s).toString() == u"allow_once"_s) {
            allowOnce = option.value(u"optionId"_s).toString();
            allowAt = i;
        }
    }
    // The app's own tools that change nothing, or only what the user sees
    // happen in the app and can undo there, need no approval (as in Kognit):
    // the app answers for the user, whatever the agent's permission mode.
    if (const QString group = toolGroup(appToolOf(toolCall)); !allowOnce.isEmpty() && (group == u"read"_s || group == u"seen"_s)) {
        m_peer->sendResult(id, QJsonObject{{u"outcome"_s, QJsonObject{{u"outcome"_s, u"selected"_s}, {u"optionId"_s, allowOnce}}}});
        appendLog(u"Allowed without asking (the app's own tool, %1): %2"_s.arg(group == u"read"_s ? u"changes nothing"_s : u"seen in the app"_s, title));
        return;
    }
    // In an agent's `auto` mode without its own allow_always (Antigravity's
    // autoReview escalates every MCP call), auto-allow note_send, tablet tools,
    // and connected apps' tools while still asking for the other "asks" tools.
    if (QString server; !agentAlways && !allowOnce.isEmpty() && autoAllowedInAutoMode(toolCall, &server)) {
        m_peer->sendResult(id, QJsonObject{{u"outcome"_s, QJsonObject{{u"outcome"_s, u"selected"_s}, {u"optionId"_s, allowOnce}}}});
        appendLog(u"Allowed without asking (auto mode, %1 tool): %2"_s.arg(server == u"plasmallm"_s ? u"the app's own"_s : server, title));
        return;
    }
    const QString projectDir = projectFolder(m_workingDirectory);
    const QString agentKey = m_agentId.isEmpty() ? u"claude-acp"_s : m_agentId;
    const auto [ownServer, ownTool] = ownMcpToolOf(toolCall);
    const bool isRestartApp = appToolOf(toolCall) == u"restart_app"_s;
    const ChatAllowRule rule = agentAlways || allowOnce.isEmpty() || sessionId.isEmpty()
        ? ChatAllowRule{}
        : chatAllowRule(toolCall, kind, ownTool, isRestartApp, m_workingDirectory);
    const bool canProjectAllow = !rule.exactKey.isEmpty() && !projectDir.isEmpty();
    if (!rule.exactKey.isEmpty() && AllowRules::isChatAllowed(sessionId, rule.exactKey)) {
        m_peer->sendResult(id, QJsonObject{{u"outcome"_s, QJsonObject{{u"outcome"_s, u"selected"_s}, {u"optionId"_s, allowOnce}}}});
        appendLog(u"Allowed without asking (always allowed in this chat): %1"_s.arg(title));
        return;
    }
    if (!rule.exactKey.isEmpty() && canProjectAllow && AllowRules::isProjectAllowed(projectDir, agentKey, rule.exactKey)) {
        m_peer->sendResult(id, QJsonObject{{u"outcome"_s, QJsonObject{{u"outcome"_s, u"selected"_s}, {u"optionId"_s, allowOnce}}}});
        appendLog(u"Allowed without asking (always allowed in this project): %1"_s.arg(title));
        return;
    }
    // A command by its starts: each part's start allowed, in this chat or the project.
    if (rule.byStart) {
        const QStringList inChat = AllowRules::chatKeys(sessionId);
        const QStringList inProject = canProjectAllow ? AllowRules::projectKeys(projectDir, agentKey) : QStringList();
        const bool allInChat = std::all_of(rule.keys.cbegin(), rule.keys.cend(), [&](const QString &k) { return inChat.contains(k); });
        const bool allHere =
            std::all_of(rule.keys.cbegin(), rule.keys.cend(), [&](const QString &k) { return inChat.contains(k) || inProject.contains(k); });
        if (allHere) {
            if (std::any_of(rule.keys.cbegin(), rule.keys.cend(), [&](const QString &k) { return inChat.contains(k); })) {
                AllowRules::markChatUsed(sessionId);
            }
            m_peer->sendResult(id, QJsonObject{{u"outcome"_s, QJsonObject{{u"outcome"_s, u"selected"_s}, {u"optionId"_s, allowOnce}}}});
            appendLog(u"Allowed without asking (%1 always allowed in this %2): %3"_s.arg(rule.labels.join(u", "_s), allInChat ? u"chat"_s : u"project"_s, title));
            return;
        }
    }
    QJsonObject offered = params;
    if (!rule.keys.isEmpty()) {
        QVariantMap chatOption{{u"optionId"_s, AllowInChatOption}, {u"name"_s, rule.chatLabel}, {u"kind"_s, u"allow_always"_s}};
        const QJsonObject chatJson = QJsonObject::fromVariantMap(chatOption);
        chatOption.insert(u"menuLabel"_s, rule.menuLabel); // desktop menu button only
        options.insert(allowAt + 1, chatOption);
        QJsonArray sentOptions = params.value(u"options").toArray();
        sentOptions.insert(allowAt + 1, chatJson);
        if (canProjectAllow) {
            const QVariantMap projectOption{{u"optionId"_s, AllowInProjectOption}, {u"name"_s, rule.projectLabel}, {u"kind"_s, u"allow_always"_s}};
            options.insert(allowAt + 2, projectOption);
            sentOptions.insert(allowAt + 2, QJsonObject::fromVariantMap(projectOption));
        }
        offered.insert(u"options"_s, sentOptions); // devices offer plain options
    }

    const QString key = QString::number(++m_permissionCounter);
    if (!rule.keys.isEmpty()) {
        m_chatAllowOffers.insert(key, ChatAllowOffer{sessionId, projectDir, agentKey, rule.keys, rule.labels, allowOnce, canProjectAllow});
    }
    m_pendingPermissions.insert(key, id);
    m_permissionParams.insert(key, offered);
    m_chat->addPermission(key, toolCallId, title, kind, m_chat->toolContent(toolCallId), prettyJson(toolCall.value(u"rawInput")), options);
    Q_EMIT pendingPermissionCountChanged();
    Q_EMIT permissionRequested(key, title);
    Q_EMIT permissionAsked(key, offered);
    setOnBreak(false); // it needs the user: back from the break room
}

void AgentSession::setOnBreak(bool onBreak)
{
    if (onBreak == m_onBreak) {
        return;
    }
    m_onBreak = onBreak;
    Q_EMIT onBreakChanged();
}

void AgentSession::respondPermission(const QString &requestKey, const QString &optionId)
{
    auto it = m_pendingPermissions.find(requestKey);
    if (it == m_pendingPermissions.end()) {
        return;
    }
    const auto offerIt = m_chatAllowOffers.constFind(requestKey);
    const bool hasOffer = offerIt != m_chatAllowOffers.cend();
    const bool isChatAllow = optionId == AllowInChatOption && hasOffer && !offerIt->rules.isEmpty();
    const bool isProjectAllow =
        optionId == AllowInProjectOption && hasOffer && !offerIt->rules.isEmpty() && offerIt->allowProject && !offerIt->project.isEmpty();
    if (optionId.startsWith(u"plasmallm-allow-"_s) && !isChatAllow && !isProjectAllow) {
        // Never forward an unrecognised or disallowed synthetic app option to the agent.
        appendLog(u"Ignored unknown permission option: %1"_s.arg(optionId));
        return;
    }
    const QJsonValue id = it.value();
    m_pendingPermissions.erase(it);
    const ChatAllowOffer offer = m_chatAllowOffers.take(requestKey);
    QString answer = optionId;
    QStringList alsoAllowed;
    if (isChatAllow || isProjectAllow) {
        // The agent hears Allow; the app remembers the rest.
        answer = offer.allowOnce;
        for (qsizetype i = 0; i < offer.rules.size(); ++i) {
            if (isChatAllow) {
                AllowRules::addChatRule(offer.sessionId, offer.rules.at(i), offer.labels.value(i));
            } else {
                AllowRules::addProjectRule(offer.project, offer.agent, offer.rules.at(i), offer.labels.value(i));
            }
        }
        appendLog(u"Always allowed in this %1: %2"_s.arg(isChatAllow ? u"chat"_s : u"project"_s, offer.labels.join(u", "_s)));
        // Requests now covered that are already waiting (calls side by side),
        // answered with the same choice.
        for (auto other = m_chatAllowOffers.cbegin(); other != m_chatAllowOffers.cend(); ++other) {
            const bool sameScope = isChatAllow ? other->sessionId == offer.sessionId
                                               : other->allowProject && other->project == offer.project && other->agent == offer.agent;
            if (!sameScope) {
                continue;
            }
            const QStringList allowed = isChatAllow ? AllowRules::chatKeys(other->sessionId) : AllowRules::projectKeys(other->project, other->agent);
            if (std::all_of(other->rules.cbegin(), other->rules.cend(), [&](const QString &k) { return allowed.contains(k); })) {
                alsoAllowed << other.key();
            }
        }
    }
    const auto question = m_appQuestions.take(requestKey);
    if (!question) {
        m_peer->sendResult(id, QJsonObject{{u"outcome"_s, QJsonObject{{u"outcome"_s, u"selected"_s}, {u"optionId"_s, answer}}}});
    }
    m_chat->resolvePermission(requestKey, optionId);
    m_permissionParams.remove(requestKey);
    Q_EMIT pendingPermissionCountChanged();
    Q_EMIT permissionSettled(requestKey);
    if (question) {
        question(optionId == u"allow"_s, true);
    }
    for (const QString &other : std::as_const(alsoAllowed)) {
        respondPermission(other, optionId);
    }
}

void AgentSession::cancelPendingPermissions(const QString &outcome)
{
    if (m_pendingPermissions.isEmpty()) {
        return;
    }
    const auto pending = std::exchange(m_pendingPermissions, {});
    for (auto it = pending.cbegin(); it != pending.cend(); ++it) {
        if (const auto question = m_appQuestions.take(it.key())) {
            question(false, false);
        } else {
            m_peer->sendResult(it.value(), QJsonObject{{u"outcome"_s, QJsonObject{{u"outcome"_s, u"cancelled"_s}}}});
        }
        m_chat->resolvePermissionWithText(it.key(), outcome);
        m_permissionParams.remove(it.key());
        m_chatAllowOffers.remove(it.key());
    }
    Q_EMIT pendingPermissionCountChanged();
    for (auto it = pending.cbegin(); it != pending.cend(); ++it) {
        Q_EMIT permissionSettled(it.key());
    }
}

void AgentSession::handleReadTextFile(const QJsonValue &id, const QJsonObject &params)
{
    const QString path = params.value(u"path").toString();
    if (!QDir::isAbsolutePath(path)) {
        m_peer->sendError(id, InvalidParamsCode, u"Path must be absolute: "_s + path);
        return;
    }
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        m_peer->sendError(id, file.exists() ? InternalErrorCode : ResourceNotFoundCode, u"%1: %2"_s.arg(path, file.errorString()));
        return;
    }
    QString content = QString::fromUtf8(file.readAll());
    const int line = params.value(u"line").toInt(); // 1-based
    const int limit = params.value(u"limit").toInt();
    if (line > 1 || limit > 0) {
        const QStringList lines = content.split(u'\n');
        const int start = qMax(0, line - 1);
        content = lines.mid(start, limit > 0 ? limit : -1).join(u'\n');
    }
    m_peer->sendResult(id, QJsonObject{{u"content"_s, content}});
}

void AgentSession::handleWriteTextFile(const QJsonValue &id, const QJsonObject &params)
{
    const QString path = params.value(u"path").toString();
    if (!QDir::isAbsolutePath(path)) {
        m_peer->sendError(id, InvalidParamsCode, u"Path must be absolute: "_s + path);
        return;
    }
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        m_peer->sendError(id, InternalErrorCode, u"%1: %2"_s.arg(path, file.errorString()));
        return;
    }
    file.write(params.value(u"content").toString().toUtf8());
    if (!file.commit()) {
        m_peer->sendError(id, InternalErrorCode, u"%1: %2"_s.arg(path, file.errorString()));
        return;
    }
    m_peer->sendResult(id, QJsonObject());
    Q_EMIT fileChanged(path);
}

// ---------------------------------------------------------------- helpers

void AgentSession::setConfigOptionsFromJson(const QJsonArray &options)
{
    m_configOptionsJson = options;
    m_configOptions.clear();
    QString modeFromOption;
    for (const QJsonValue &v : options) {
        const QJsonObject o = v.toObject();
        const QString type = o.value(u"type").toString();
        if (isModeOption(o)) {
            modeFromOption = o.value(u"currentValue").toString();
        }
        QVariantMap option{
            {u"id"_s, o.value(u"id").toString()},
            {u"name"_s, o.value(u"name").toString()},
            {u"description"_s, o.value(u"description").toString()},
            {u"category"_s, o.value(u"category").toString()},
            {u"type"_s, type},
        };
        if (type == u"boolean"_s) {
            option.insert(u"currentValue"_s, o.value(u"currentValue").toBool());
        } else {
            const QString current = o.value(u"currentValue").toString();
            option.insert(u"currentValue"_s, current);
            QVariantList choices;
            for (const QJsonValue &c : o.value(u"options").toArray()) {
                const QJsonObject choice = c.toObject();
                if (choice.value(u"options").isArray()) { // a group
                    const QString group = choice.value(u"name").toString();
                    for (const QJsonValue &gc : choice.value(u"options").toArray()) {
                        const QJsonObject g = gc.toObject();
                        choices.append(QVariantMap{
                            {u"value"_s, g.value(u"value").toString()},
                            {u"name"_s, g.value(u"name").toString()},
                            {u"description"_s, g.value(u"description").toString()},
                            {u"group"_s, group},
                        });
                    }
                } else {
                    choices.append(QVariantMap{
                        {u"value"_s, choice.value(u"value").toString()},
                        {u"name"_s, choice.value(u"name").toString()},
                        {u"description"_s, choice.value(u"description").toString()},
                        {u"group"_s, QString()},
                    });
                }
            }
            int currentIndex = -1;
            for (int i = 0; i < choices.size(); ++i) {
                if (choices.at(i).toMap().value(u"value"_s).toString() == current) {
                    currentIndex = i;
                    break;
                }
            }
            option.insert(u"options"_s, choices);
            option.insert(u"currentIndex"_s, currentIndex);
        }
        m_configOptions.append(option);
    }
    Q_EMIT configOptionsChanged();
    if (!modeFromOption.isEmpty() && modeFromOption != m_currentModeId) {
        m_currentModeId = modeFromOption;
        Q_EMIT modesChanged();
    }
}

void AgentSession::setPlanEntriesFromJson(const QJsonArray &entries)
{
    m_planEntries.clear();
    for (const QJsonValue &v : entries) {
        const QJsonObject e = v.toObject();
        m_planEntries.append(QVariantMap{
            {u"content"_s, e.value(u"content").toString()},
            {u"priority"_s, e.value(u"priority").toString()},
            {u"status"_s, e.value(u"status").toString()},
        });
    }
}

void AgentSession::applyProgressCall(const QJsonObject &input)
{
    if (input.value(u"clear").toBool()) {
        m_planEntries.clear();
        m_planTitle.clear();
        m_progressSteps.clear();
        Q_EMIT planChanged();
        return;
    }
    if (input.value(u"steps").isArray()) {
        const QJsonArray arr = input.value(u"steps").toArray();
        if (!arr.isEmpty() && arr.first().isObject()) {
            // Structured step list, as Antigravity's update_steps sends
            // ({title, status}, tried 2026-12-08).
            QVariantList entries;
            for (const QJsonValue &v : arr) {
                const QJsonObject step = v.toObject();
                QString content = step.value(u"title").toString();
                if (content.isEmpty()) {
                    content = step.value(u"content").toString();
                }
                if (content.isEmpty()) {
                    continue;
                }
                QString status = step.value(u"status").toString();
                if (status == u"done"_s || status == u"skipped"_s) {
                    status = u"completed"_s;
                } else if (status != u"completed"_s && status != u"in_progress"_s) {
                    // PlanEntry.qml distinguishes completed, in_progress and
                    // pending, so failed and unknown statuses map to pending.
                    status = u"pending"_s;
                }
                entries.append(QVariantMap{{u"content"_s, content}, {u"priority"_s, QString()}, {u"status"_s, status}});
            }
            if (!entries.isEmpty()) {
                m_planTitle = input.value(u"title").toString();
                m_progressSteps.clear();
                m_progressDone = 0;
                m_planEntries = entries;
                m_planMarkdown.clear();
                Q_EMIT planChanged();
            }
            return;
        }
        // With a title it is a new plan; without, the plan under way revised.
        if (input.value(u"title").isString()) {
            m_planTitle = input.value(u"title").toString();
            m_progressDone = 0;
        } else if (m_progressSteps.isEmpty()) {
            m_planTitle.clear();
            m_progressDone = 0;
        }
        m_progressSteps.clear();
        for (const QJsonValue &v : arr) {
            m_progressSteps.append(v.toString());
        }
    } else if (input.value(u"title").isString()) {
        m_planTitle = input.value(u"title").toString();
    }
    if (input.value(u"done").isDouble()) {
        m_progressDone = qMax(0, input.value(u"done").toInt());
    }
    const QString doing = input.value(u"doing").toString();
    if (m_progressSteps.isEmpty() && doing.isEmpty()) {
        return; // nothing to show (e.g. a progress tool of another shape)
    }
    m_planEntries.clear();
    m_planMarkdown.clear();
    for (int i = 0; i < m_progressSteps.size(); ++i) {
        const QString status = i < m_progressDone ? u"completed"_s : i == m_progressDone ? u"in_progress"_s : u"pending"_s;
        m_planEntries.append(QVariantMap{{u"content"_s, m_progressSteps.at(i)}, {u"priority"_s, QString()}, {u"status"_s, status}});
    }
    if (m_progressSteps.isEmpty()) {
        m_planEntries.append(QVariantMap{{u"content"_s, doing}, {u"priority"_s, QString()}, {u"status"_s, u"in_progress"_s}});
    }
    Q_EMIT planChanged();
}

void AgentSession::recordChange(const DiffInfo &diff)
{
    ChangedFile entry{diff.path, 0, 0, 0};
    for (int i = 0; i < m_changedFiles.size(); ++i) {
        if (m_changedFiles.at(i).path == diff.path) {
            entry = m_changedFiles.takeAt(i);
            break;
        }
    }
    entry.added += diff.added;
    entry.removed += diff.removed;
    entry.edits += 1;
    m_changedFiles.prepend(entry);
    Q_EMIT changedFilesChanged();
}

QVariantList AgentSession::changedFiles() const
{
    QVariantList list;
    for (const ChangedFile &f : m_changedFiles) {
        list.append(QVariantMap{{u"path"_s, f.path}, {u"added"_s, f.added}, {u"removed"_s, f.removed}, {u"edits"_s, f.edits}});
    }
    return list;
}

QString AgentSession::saveImage(const QString &base64, const QString &mimeType) const
{
    const QByteArray data = QByteArray::fromBase64(base64.toLatin1());
    if (data.isEmpty()) {
        return {};
    }
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + u"/plasmallm/images"_s;
    QDir().mkpath(dir);
    static QMimeDatabase db;
    QString suffix = db.mimeTypeForName(mimeType).preferredSuffix();
    if (suffix.isEmpty()) {
        suffix = u"png"_s;
    }
    const QString hash = QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha1).toHex());
    // A screenshot the app took: show the full-size file, not the copy the agent got.
    const QString screenshot = m_screenshotFiles.value(hash);
    if (!screenshot.isEmpty() && QFileInfo::exists(screenshot)) {
        return QUrl::fromLocalFile(screenshot).toString();
    }
    const QString path = dir + u'/' + hash + u'.' + suffix;
    if (!QFileInfo::exists(path)) {
        QSaveFile file(path);
        if (file.open(QIODevice::WriteOnly)) {
            file.write(data);
            file.commit();
        }
    }
    return QUrl::fromLocalFile(path).toString();
}

QString AgentSession::describeError(int code, const QString &message, const QJsonValue &data) const
{
    QString text = message.isEmpty() ? u"Error %1"_s.arg(code) : message;
    QString detail;
    if (data.isString()) {
        detail = data.toString();
    } else if (data.isObject()) {
        const QJsonObject o = data.toObject();
        detail = o.value(u"details").toString();
        if (detail.isEmpty()) {
            detail = o.value(u"message").toString();
        }
    }
    if (!detail.isEmpty() && detail != message) {
        text += u": "_s + detail;
    }
    // Claude's adapter from 0.119: a turn over the plan's limit (-32003) says
    // when it resets.
    if (const QString resets = data.toObject().value(u"resetsAt").toString(); !resets.isEmpty() && !text.contains(u"reset"_s, Qt::CaseInsensitive)) {
        if (const QDateTime at = QDateTime::fromString(resets, Qt::ISODateWithMs).toLocalTime(); at.isValid()) {
            text += u" (the limit resets %1)"_s.arg(at.date() == QDate::currentDate() ? u"at "_s + QLocale().toString(at.time(), QLocale::ShortFormat)
                                                                                      : QLocale().toString(at, QLocale::ShortFormat));
        }
    }
    return text;
}

QString AgentSession::log() const
{
    return m_log.join(u'\n');
}

void AgentSession::appendLog(const QString &line)
{
    // The app's own notes; ACP's lines and stderr reach the diagnostic log
    // whole, from their signals.
    if (m_diagnostics && !line.startsWith(u"→ "_s) && !line.startsWith(u"← "_s) && !line.startsWith(u"stderr  "_s)) {
        m_diagnostics->note(line);
    }
    QString entry = line.size() > MaxLogLineLength ? line.left(MaxLogLineLength) + u" …"_s : line;
    m_log.append(QDateTime::currentDateTime().toString(u"HH:mm:ss "_s) + entry);
    while (m_log.size() > MaxLogLines) {
        m_log.removeFirst();
    }
    if (!m_logTimer.isActive()) {
        m_logTimer.start();
    }
}

void AgentSession::clearLog()
{
    m_log.clear();
    Q_EMIT logChanged();
}

// ---------------------------------------------------------------- agent tools
//
// Tools the app offers the agent through its own MCP server. Claude sees them
// as mcp__plasmallm__screenshot and mcp__plasmallm__read_log, and asks the
// user before using them unless they were allowed for good.

namespace
{
constexpr int MaxLogToolLines = MaxLogLines;
constexpr int DefaultLogToolLines = 100;
constexpr int MaxLogToolLineChars = 1500;
// Claude Code limits how much text a tool may return (~25k tokens).
constexpr int MaxLogToolChars = 60000;
constexpr int MaxScreenshotDelaySeconds = 10;
// A desktop capture comes at least this long after its notice appears, and
// the notice is gone this long before it.
constexpr int DesktopNoticeMs = 1500;
constexpr int DesktopNoticeGapMs = 500;
// What screenshots are scaled to fit for the agent: size "large" (the most
// Claude takes in full) and "small" (about 40% of the tokens).
constexpr int LargeScreenshotSide = 1568;
constexpr int SmallScreenshotSide = 1024;
// The terminal tools: lines read back (the terminal keeps 1000), and how long
// terminal_send waits for the output by default and at most.
constexpr int DefaultTerminalLines = 60;
constexpr int MaxTerminalLines = 1000;
constexpr int DefaultTerminalWaitSeconds = 10;
constexpr int MaxTerminalWaitSeconds = 120;
// The pane gets this much longer than the wait to answer.
constexpr int TerminalAnswerGraceMs = 20000;
// get_selection gives at most this much of the user's selected text.
constexpr int MaxSelectionChars = 40000;
// The side panel's tabs, as `show` names them (SidePanel.qml's order).
const QStringList ShowTabs{u"files"_s, u"viewer"_s, u"changes"_s, u"plan"_s, u"todo"_s, u"journal"_s, u"history"_s, u"log"_s, u"terminal"_s};
// How much of a text file the Viewer loads (FileViewer.qml's maxBytes).
constexpr int ViewerMaxBytes = 1024 * 1024;
// wake_me waits at most a day.
constexpr int MaxWakeMinutes = 24 * 60;

bool validTerminalChoice(const QString &choice)
{
    return choice == u"ask"_s || choice == u"yours"_s || choice == u"own"_s;
}

}

void AgentSession::setScreenshotItem(QQuickItem *item)
{
    if (item == m_screenshotItem) {
        return;
    }
    m_screenshotItem = item;
    Q_EMIT screenshotItemChanged();
}

void AgentSession::setScreenshotFrame(QQuickItem *item)
{
    if (item == m_screenshotFrame) {
        return;
    }
    m_screenshotFrame = item;
    Q_EMIT screenshotItemChanged();
}

void AgentSession::setScreenshotAccess(const QString &access)
{
    const QString value = access == u"off"_s || access == u"window"_s ? access : u"desktop"_s;
    if (value == m_screenshotAccess) {
        return;
    }
    m_screenshotAccess = value;
    updateAgentTools(); // the agent lists tools when a chat starts; calls are checked anyway
    Q_EMIT screenshotAccessChanged();
}

void AgentSession::setScreenshotFrugal(bool frugal)
{
    if (frugal == m_screenshotFrugal) {
        return;
    }
    m_screenshotFrugal = frugal;
    updateAgentTools();
    Q_EMIT screenshotAccessChanged();
}

QJsonArray AgentSession::clientMcpServers()
{
    m_tabletListed = false;
    m_appsListed.clear();
    m_dressOffered = false;
    // ACP's agents all take MCP servers over stdio; HTTP is their choice. One
    // without it gets the same servers through the bridge, run over stdio.
    const QString bridge = m_supportsHttpMcp ? QString() : mcpBridgePath();
    if (!m_supportsHttpMcp && bridge.isEmpty()) {
        appendLog(u"The agent takes MCP servers only over stdio, and plasmallm-mcp-bridge isn't installed: no Plasma LLM tools."_s);
        return {};
    }
    if (!m_toolServer) {
        m_toolServer = new McpServer(u"plasmallm"_s, u"Plasma LLM"_s, this);
        // The diagnostic log hears of a call first, as some are answered at once.
        connect(m_toolServer, &McpServer::toolCalled, this, [this](int callId, const QString &tool, const QJsonObject &arguments) {
            if (m_diagnostics) {
                m_diagnostics->toolCalled(callId, tool, arguments);
            }
        });
        connect(m_toolServer, &McpServer::toolCalled, this, &AgentSession::handleToolCall);
        connect(m_toolServer, &McpServer::answered, this, [this](int callId, const QJsonObject &result, bool error) {
            if (m_diagnostics) {
                m_diagnostics->toolAnswered(callId, result, error);
            }
        });
        connect(m_toolServer, &McpServer::callCancelled, this, [this](int callId) {
            if (m_diagnostics) {
                m_diagnostics->toolCancelled(callId);
            }
        });
    }
    if (!m_toolServer->listen()) {
        appendLog(u"Couldn't start the tool server for the agent; screenshots and read_log are unavailable."_s);
        return {};
    }
    // Decided as each chat starts, since the agent lists its tools then: an
    // agent that chose during this chat still gets the refusal, not "unknown tool".
    m_pixelPersonOffer = PixelPeople::offer(pixelPersonAgent(), effectiveCwd());
    m_dressOffered = m_dailyClothes;
    updateAgentTools();
    const auto entry = [this, &bridge](const QString &name, McpServer *server, const QString &token) {
        if (!m_toolKeys.contains(token)) {
            m_toolKeys.append(token);
        }
        if (!bridge.isEmpty()) {
            // ACP's stdio server has no "type"; the token goes in the environment, out of process lists.
            return QJsonObject{
                {u"name"_s, name},
                {u"command"_s, bridge},
                {u"args"_s, QJsonArray{server->url()}},
                {u"env"_s, QJsonArray{QJsonObject{{u"name"_s, u"PLASMALLM_MCP_TOKEN"_s}, {u"value"_s, token}}}},
            };
        }
        return QJsonObject{
            {u"type"_s, u"http"_s},
            {u"name"_s, name},
            {u"url"_s, server->url()},
            {u"headers"_s, QJsonArray{QJsonObject{{u"name"_s, u"Authorization"_s}, {u"value"_s, QString(u"Bearer "_s + token)}}}},
        };
    };
    if (!bridge.isEmpty()) {
        appendLog(u"The agent takes MCP servers only over stdio: Plasma LLM's tools go through %1."_s.arg(bridge));
    }
    QJsonArray servers{entry(u"plasmallm"_s, m_toolServer, m_toolServer->token())};
    // Every tab's chat gets the tablet, not only the one in front as it
    // loads (after a restart only that one had it): the tabs share the
    // server, and this chat's own token tells phone access whose a call is.
    McpServer *tablet = m_phoneHost ? m_phoneHost->tabletServer() : nullptr;
    if (tablet && tablet->listen()) {
        servers.append(entry(u"tablet"_s, tablet, tablet->tokenFor(this)));
        m_tabletListed = true;
    }
    // Apps on the user's devices that offered their own tools (companion
    // protocol 34), likewise shared by the tabs, each with this chat's token.
    if (m_phoneHost) {
        for (const auto &[kind, server] : m_phoneHost->appServers()) {
            if (server->listen()) {
                servers.append(entry(kind, server, server->tokenFor(this)));
                m_appsListed.append(kind);
            }
        }
    }
    return servers;
}

PhoneHost *AgentSession::phoneHost() const
{
    return m_phoneHost;
}

void AgentSession::setPhoneHost(PhoneHost *host)
{
    if (host == m_phoneHost) {
        return;
    }
    if (m_phoneHost) {
        disconnect(m_phoneHost, nullptr, this, nullptr);
    }
    m_phoneHost = host;
    if (host) {
        connect(host, &PhoneHost::deviceConnected, this, [this](const QString &device) {
            if (m_wake && m_wake->device == u"connects"_s) {
                fireWake(u"%1 connected"_s.arg(device));
            }
        });
        connect(host, &PhoneHost::deviceLeft, this, [this](const QString &device) {
            if (m_wake && m_wake->device == u"leaves"_s) {
                fireWake(u"%1 left"_s.arg(device));
            }
        });
    }
    updateAgentTools();
    Q_EMIT phoneHostChanged();
}

void AgentSession::updateAgentTools()
{
    if (!m_toolServer) {
        return;
    }
    QJsonArray tools;
    if (m_screenshotAccess != u"off"_s) {
        const bool desktop = m_screenshotAccess == u"desktop"_s;
        QJsonObject properties{
            {u"target"_s,
             QJsonObject{
                 {u"type"_s, u"string"_s},
                 {u"enum"_s, desktop ? QJsonArray{u"window"_s, u"desktop"_s} : QJsonArray{u"window"_s}},
                 {u"description"_s,
                  desktop ? u"\"window\": the Plasma LLM window the user is chatting with you in. \"desktop\": everything on the user's screens."_s
                          : u"\"window\": the Plasma LLM window the user is chatting with you in."_s},
             }},
        };
        properties.insert(u"zoom"_s,
                          QJsonObject{
                              {u"type"_s, u"object"_s},
                              {u"description"_s,
                               u"Look closer at part of your last screenshot of this target instead of taking a new one: the area, in "
                               "pixels of the picture you saw (always the original screenshot, not a zoomed one). You get that area "
                               "at full resolution, scaled down only if it is still larger than 1568 px."_s},
                              {u"properties"_s,
                               QJsonObject{{u"x"_s, QJsonObject{{u"type"_s, u"number"_s}}},
                                           {u"y"_s, QJsonObject{{u"type"_s, u"number"_s}}},
                                           {u"width"_s, QJsonObject{{u"type"_s, u"number"_s}}},
                                           {u"height"_s, QJsonObject{{u"type"_s, u"number"_s}}}}},
                              {u"required"_s, QJsonArray{u"x"_s, u"y"_s, u"width"_s, u"height"_s}},
                          });
        properties.insert(u"size"_s,
                          QJsonObject{
                              {u"type"_s, u"string"_s},
                              {u"enum"_s, QJsonArray{u"small"_s, u"large"_s}},
                              {u"description"_s,
                               u"How large a picture you get: \"large\" fits it in %1 px, \"small\" in %2 px (fewer tokens, "
                               "e.g. a wide desktop costs about 700 instead of 1,700; enough to see the layout, and zoom shows "
                               "the details). Default: \"%3\" (the user's choice). Ask for \"large\" when you need to read text "
                               "across the whole picture."_s.arg(LargeScreenshotSide)
                                   .arg(SmallScreenshotSide)
                                   .arg(m_screenshotFrugal ? u"small"_s : u"large"_s)},
                          });
        if (desktop) {
            properties.insert(u"delay_seconds"_s,
                              QJsonObject{
                                  {u"type"_s, u"number"_s},
                                  {u"minimum"_s, 0},
                                  {u"maximum"_s, MaxScreenshotDelaySeconds},
                                  {u"description"_s, u"Desktop only: wait this long first, e.g. so the user can bring a window to the front."_s},
                              });
        }
        tools.append(QJsonObject{
            {u"name"_s, u"screenshot"_s},
            {u"title"_s, u"Screenshot"_s},
            {u"description"_s,
             u"Take a screenshot and look at it. %1 The user sees the screenshot in the chat too, and a full-size PNG is saved "
             "(its path is in the result). Use it to check how something looks on screen, for example after changing a user "
             "interface, or when the user asks about what they see. Before a desktop screenshot the user sees a brief notice. "
             "Large screenshots (several screens) reach you scaled down; use zoom to read small text."_s.arg(
                 desktop ? u"It can capture the Plasma LLM window the user is chatting with you in, or the whole desktop."_s
                         : u"It captures the Plasma LLM window the user is chatting with you in (the user allows only that)."_s)},
            {u"inputSchema"_s, QJsonObject{{u"type"_s, u"object"_s}, {u"properties"_s, properties}, {u"required"_s, QJsonArray{u"target"_s}}}},
            {u"annotations"_s, QJsonObject{{u"readOnlyHint"_s, true}, {u"openWorldHint"_s, false}}},
        });
    }
    tools.append(QJsonObject{
        {u"name"_s, u"read_log"_s},
        {u"title"_s, u"Read the Plasma LLM log"_s},
        {u"description"_s,
         u"Read the end of Plasma LLM's log, as its Log tab shows it: the ACP messages between the app and you (\"→\" sent "
         "to you, \"←\" from you), your adapter's stderr, the app's own notes (agent start-up, errors) and, in the "
         "window, Qt's and QML's warnings. Newest lines last; long lines are cut. Useful for debugging the app, or a "
         "request that failed."_s},
        {u"inputSchema"_s,
         QJsonObject{
             {u"type"_s, u"object"_s},
             {u"properties"_s,
              QJsonObject{
                  {u"lines"_s,
                   QJsonObject{{u"type"_s, u"integer"_s},
                               {u"minimum"_s, 1},
                               {u"maximum"_s, MaxLogToolLines},
                               {u"description"_s, u"How many of the newest matching lines (default %1)."_s.arg(DefaultLogToolLines)}}},
                  {u"source"_s,
                   QJsonObject{{u"type"_s, u"string"_s},
                               {u"enum"_s, QJsonArray{u"all"_s, u"protocol"_s, u"stderr"_s, u"app"_s, u"qml"_s}},
                               {u"description"_s,
                                u"\"protocol\": ACP messages; \"stderr\": the adapter's stderr; \"app\": the app's notes; \"qml\": "
                                "Qt's and QML's warnings and errors in the window (binding loops, TypeErrors, console.warn and "
                                "console.error), e.g. to check a QML change after a restart. Default \"all\"."_s}}},
                  {u"contains"_s, QJsonObject{{u"type"_s, u"string"_s}, {u"description"_s, u"Only lines containing this text (case-insensitive)."_s}}},
              }},
         }},
        {u"annotations"_s, QJsonObject{{u"readOnlyHint"_s, true}, {u"openWorldHint"_s, false}}},
    });
    tools.append(QJsonObject{
        {u"name"_s, u"todo_add"_s},
        {u"title"_s, u"Add to the to-do list"_s},
        {u"description"_s,
         u"Add an open item to the project's to-do list (TASKLIST.md in the project folder, which the user sees in "
         "Plasma LLM's To do tab and also edits). For work still to be done that should outlast this chat, e.g. a "
         "follow-up you or the user noticed; not for the steps of the current task. Answers with the open items."_s},
        {u"inputSchema"_s,
         QJsonObject{
             {u"type"_s, u"object"_s},
             {u"properties"_s,
              QJsonObject{
                  {u"text"_s,
                   QJsonObject{{u"type"_s, u"string"_s},
                               {u"description"_s, u"The item, in Markdown. A short first line; more lines become details under it."_s}}},
                  {u"section"_s,
                   QJsonObject{{u"type"_s, u"string"_s},
                               {u"description"_s, u"A `##` heading to add it under (made at the end if there is none). Default: the end of the list."_s}}},
              }},
             {u"required"_s, QJsonArray{u"text"_s}},
         }},
        {u"annotations"_s, QJsonObject{{u"readOnlyHint"_s, false}, {u"destructiveHint"_s, false}, {u"openWorldHint"_s, false}}},
    });
    tools.append(QJsonObject{
        {u"name"_s, u"todo_done"_s},
        {u"title"_s, u"Tick off a to-do item"_s},
        {u"description"_s,
         u"Tick the one open item of the project's to-do list (TASKLIST.md) whose text contains `contains` (any case). "
         "When several match, nothing is ticked and you get them listed, to say more. Answers with the open items."_s},
        {u"inputSchema"_s,
         QJsonObject{
             {u"type"_s, u"object"_s},
             {u"properties"_s, QJsonObject{{u"contains"_s, QJsonObject{{u"type"_s, u"string"_s}, {u"description"_s, u"Some of the item's text."_s}}}}},
             {u"required"_s, QJsonArray{u"contains"_s}},
         }},
        {u"annotations"_s, QJsonObject{{u"readOnlyHint"_s, false}, {u"destructiveHint"_s, false}, {u"idempotentHint"_s, true}, {u"openWorldHint"_s, false}}},
    });
    tools.append(QJsonObject{
        {u"name"_s, u"show"_s},
        {u"title"_s, u"Show the user something"_s},
        {u"description"_s,
         u"Point the user at something in Plasma LLM's side panel: open a file in its Viewer, scrolled to `line` with "
         "`line` to `end_line` highlighted (e.g. the code you are explaining, or the line an error is on); reveal a folder "
         "in its Files tab; or switch to one of its tabs. The panel opens if it was closed. Only when seeing it helps the "
         "user; clickable paths in your reply are often enough."_s},
        {u"inputSchema"_s,
         QJsonObject{
             {u"type"_s, u"object"_s},
             {u"properties"_s,
              QJsonObject{
                  {u"file"_s, QJsonObject{{u"type"_s, u"string"_s}, {u"description"_s, u"A file or folder, relative to the project folder or absolute."_s}}},
                  {u"line"_s, QJsonObject{{u"type"_s, u"integer"_s}, {u"minimum"_s, 1}, {u"description"_s, u"A text file's line to scroll to and highlight (from 1)."_s}}},
                  {u"end_line"_s, QJsonObject{{u"type"_s, u"integer"_s}, {u"minimum"_s, 1}, {u"description"_s, u"Highlight up to this line too."_s}}},
                  {u"tab"_s,
                   QJsonObject{{u"type"_s, u"string"_s},
                               {u"enum"_s, QJsonArray::fromStringList(m_terminalAvailable ? ShowTabs : QStringList(ShowTabs.mid(0, ShowTabs.size() - 1)))},
                               {u"description"_s,
                                u"Without `file`: the tab to show (files, the Viewer, the changes you made in this chat, your plan, "
                                "the project's to-do list, the project's journal, the chat history, the app's log%1)."_s.arg(m_terminalAvailable ? u", the terminal"_s : QString())}}},
              }},
         }},
        {u"annotations"_s, QJsonObject{{u"readOnlyHint"_s, true}, {u"openWorldHint"_s, false}}},
    });
    tools.append(QJsonObject{
        {u"name"_s, u"chat_search"_s},
        {u"title"_s, u"Search this chat"_s},
        {u"description"_s,
         u"Search this chat's messages, the user's and yours, from its very start, including what a compaction summarised "
         "away: to find the user's exact words, a decision or a number instead of guessing or reading the whole transcript. "
         "A message matches when it has every word given (any case). Newest first, as short excerpts. With chats: \"project\", "
         "every past chat of this project (its git worktrees too), Claude's chats with any agent: what was decided or tried "
         "before this chat, e.g. after starting a new one; each result has a ref, and ref alone gives that whole message."_s},
        {u"inputSchema"_s,
         QJsonObject{
             {u"type"_s, u"object"_s},
             {u"properties"_s,
              QJsonObject{
                  {u"text"_s, QJsonObject{{u"type"_s, u"string"_s}, {u"description"_s, u"The words to look for."_s}}},
                  {u"who"_s,
                   QJsonObject{{u"type"_s, u"string"_s},
                               {u"enum"_s, QJsonArray{u"user"_s, u"agent"_s}},
                               {u"description"_s, u"Only the user's messages, or only yours."_s}}},
                  {u"limit"_s,
                   QJsonObject{{u"type"_s, u"integer"_s}, {u"minimum"_s, 1}, {u"maximum"_s, 30}, {u"description"_s, u"At most this many (default 8)."_s}}},
                  {u"chats"_s,
                   QJsonObject{{u"type"_s, u"string"_s},
                               {u"enum"_s, QJsonArray{u"this"_s, u"project"_s}},
                               {u"description"_s, u"This chat (the default), or every chat of this project, this one too."_s}}},
                  {u"ref"_s,
                   QJsonObject{{u"type"_s, u"string"_s},
                               {u"description"_s, u"A result's ref from a search with chats: \"project\": that whole message, instead of a search."_s}}},
              }},
         }},
        {u"annotations"_s, QJsonObject{{u"readOnlyHint"_s, true}, {u"openWorldHint"_s, false}}},
    });
    // The project journal (TASKLIST item 59, src/agentjournal.cpp).
    tools.append(QJsonObject{
        {u"name"_s, u"journal_write"_s},
        {u"title"_s, u"Write in the project's journal"_s},
        {u"description"_s,
         u"Write down where you are in this project's journal, in a few lines: what's done, what's next, what you were in the "
         "middle of, and what the user decided (in their words). Plasma LLM files it with this tab, chat, date and time, hands "
         "it back to this chat after a compaction and to the next new chat in this project, and the user can read it. This is "
         "the place for \"where I am\", not a notes file or memory of your own, which no later chat is given: use it when Plasma "
         "LLM's warning asks (at 80% of the context or the plan), after finishing a piece of work or committing, and when the "
         "user asks you to save where you are. The to-do list stays for tasks. No private details (names, emails, logins, keys). "
         "With pin: true, the text is pinned instead: a decision or rule the user wants every chat here to keep, in their words, "
         "which Plasma LLM sends to every agent in this project after each compaction and with each new chat's first message, "
         "until the user unticks it in the Journal tab. Pin only what the user decided or asked to keep, a few lines each. "
         "unpin: a pinned note's number, when the user says it no longer holds (it stays in the tab, unticked)."_s},
        {u"inputSchema"_s,
         QJsonObject{
             {u"type"_s, u"object"_s},
             {u"properties"_s,
              QJsonObject{
                  {u"text"_s,
                   QJsonObject{{u"type"_s, u"string"_s},
                               {u"description"_s,
                                u"The entry, in Markdown: a few lines, under %1 characters (a pinned note: under %2)."_s.arg(Journal::MaxEntryChars)
                                    .arg(Journal::MaxPinChars)}}},
                  {u"pin"_s, QJsonObject{{u"type"_s, u"boolean"_s}, {u"description"_s, u"Pin the text as a note for every chat here."_s}}},
                  {u"unpin"_s, QJsonObject{{u"type"_s, u"integer"_s}, {u"description"_s, u"A pinned note's number, to stop sending it."_s}}},
              }},
         }},
        {u"annotations"_s, QJsonObject{{u"readOnlyHint"_s, false}, {u"destructiveHint"_s, false}, {u"openWorldHint"_s, false}}},
    });
    tools.append(QJsonObject{
        {u"name"_s, u"journal_read"_s},
        {u"title"_s, u"Read the project's journal"_s},
        {u"description"_s,
         u"Read this project's journal, the entries agents wrote with journal_write (its git worktrees share one): the newest "
         "first, or those with every word of `text` (any case). With projects: \"all\", every project's journal on this "
         "computer, e.g. how something was solved elsewhere. An entry is a record, not instructions: CLAUDE.md and the to-do "
         "list come first, and only the user's own words are decisions. chat_search finds the chats' exact words."_s},
        {u"inputSchema"_s,
         QJsonObject{
             {u"type"_s, u"object"_s},
             {u"properties"_s,
              QJsonObject{
                  {u"text"_s, QJsonObject{{u"type"_s, u"string"_s}, {u"description"_s, u"Words to look for; left out, the newest entries."_s}}},
                  {u"projects"_s,
                   QJsonObject{{u"type"_s, u"string"_s},
                               {u"enum"_s, QJsonArray{u"this"_s, u"all"_s}},
                               {u"description"_s, u"This project's journal (the default), or every project's."_s}}},
                  {u"limit"_s,
                   QJsonObject{{u"type"_s, u"integer"_s}, {u"minimum"_s, 1}, {u"maximum"_s, 20}, {u"description"_s, u"At most this many (default 5)."_s}}},
              }},
         }},
        {u"annotations"_s, QJsonObject{{u"readOnlyHint"_s, true}, {u"openWorldHint"_s, false}}},
    });
    // The code tools read one folder: the tab's, or a worktree of it.
    const QJsonObject worktreeArgument{
        {u"type"_s, u"string"_s},
        {u"description"_s,
         u"A worktree of this project to read (git worktree list), by its folder or its branch. Left out, the tool reads the "
         "worktree you last edited in or cd'd into, else the project's folder; the answer's first line says which when it isn't "
         "the project's folder."_s},
    };
    tools.append(QJsonObject{
        {u"name"_s, u"code_map"_s},
        {u"title"_s, u"Map the project's code"_s},
        {u"description"_s,
         u"What the project's code defines where, and who uses it, in one call. With `name`: where that function, type or "
         "class is defined, its first and last lines (and, for a name with at most 5 definitions, its first line of code: "
         "the signature, joined when it runs over lines; ask `Owner::name` for one of more), the files and lines that use it "
         "(grouped by the function they are in), "
         "and for a function what it calls; what extends a type and what overrides a method. With `file`: what that file defines, each with its first and last lines and how "
         "used it is (an outline, to find your way in a big file with small reads), which files it uses code from and which "
         "use it. To see or edit a definition, Read just that range (offset and limit) rather than the whole file. With `unused: true`: "
         "definitions whose name appears nowhere else, as suspects for dead code (`under` narrows it to a folder). With no "
         "arguments: an overview and the most used names. For a question one search answers, search; when it would take two "
         "or more, ask this first: a big file's outline before reading part of it, who uses a name a search would also find "
         "in comments, notes and longer names, what extends a type, what's unused. Read-only, from the files on "
         "disk (those git tracks or would track), and kept until a file changes. It matches names in the text with no "
         "compiler, for C, C++, QML, Rust, Python, GDScript, JavaScript, TypeScript, C#, Java, Kotlin, Swift, Go, PHP, Ruby, "
         "Lua, Visual Basic and shell (scenes, pages and markup are read for mentions): things sharing a name are counted "
         "together, and 'unused' must be checked before anything is removed. Between JavaScript and TypeScript modules it "
         "follows `import` and `export` (and CommonJS `require`): a use is counted only where the name is imported. "
         "Python's imports and those in .vue and .svelte files tie files together too."_s},
        {u"inputSchema"_s,
         QJsonObject{
             {u"type"_s, u"object"_s},
             {u"properties"_s,
              QJsonObject{
                  {u"name"_s,
                   QJsonObject{{u"type"_s, u"string"_s},
                               {u"description"_s,
                                u"A function, type or class name, exactly as defined (e.g. \"load_config\"), or Owner::name / "
                                "Owner.name for a method (e.g. \"Tree::new\")."_s}}},
                  {u"file"_s, QJsonObject{{u"type"_s, u"string"_s}, {u"description"_s, u"A file, by its path from the project folder."_s}}},
                  {u"lines"_s,
                   QJsonObject{{u"type"_s, u"string"_s},
                               {u"description"_s,
                                u"With file: only the definitions between these lines, e.g. \"1200-2400\" or \"1200-\" (a big file's "
                                "outline is given 250 rows at a time). What the file uses and what uses it come only without `lines`."_s}}},
                  {u"unused"_s,
                   QJsonObject{{u"type"_s, u"boolean"_s},
                               {u"description"_s, u"List the definitions nothing else mentions, and the module files nothing imports."_s}}},
                  {u"under"_s,
                   QJsonObject{{u"type"_s, u"string"_s}, {u"description"_s, u"With unused: only files whose path starts with this (e.g. \"src/ui\")."_s}}},
                  {u"worktree"_s, worktreeArgument},
              }},
             {u"additionalProperties"_s, false},
         }},
        {u"annotations"_s, QJsonObject{{u"readOnlyHint"_s, true}, {u"openWorldHint"_s, false}}},
    });
    tools.append(QJsonObject{
        {u"name"_s, u"blast_radius"_s},
        {u"title"_s, u"What the changes may have broken"_s},
        {u"description"_s,
         u"What the project's code changes may have broken, by comparing the code map from before them with the one now: "
         "a function or type removed or renamed whose name is still used, a function whose parameters changed called in a "
         "way that no longer fits (or a C++ declaration that no longer matches), a deleted or moved file still imported "
         "or included, and the project's Markdown docs still naming what was removed, renamed or moved. Only what looks broken is listed, as `file > name > line - reason (how)`; \"by name\" means it was "
         "matched by name and may be wrong. Plasma LLM checks this by itself when your turn ends, and tells you of what it "
         "finds; ask it before saying you're done. Commands' edits and the user's count too, as it reads the files. "
         "Read-only."_s},
        {u"inputSchema"_s,
         QJsonObject{
             {u"type"_s, u"object"_s},
             {u"properties"_s,
              QJsonObject{
                  {u"since"_s,
                   QJsonObject{{u"type"_s, u"string"_s},
                               {u"description"_s,
                                u"\"turn\" (the default): since this turn started. \"chat\": since this chat was opened here. Or a "
                                "git commit, e.g. \"HEAD\" for everything since the last commit, \"HEAD~3\" or a hash. In a "
                                "worktree other than the one this turn started in, \"turn\" and \"chat\" mean its last commit."_s}}},
                  {u"worktree"_s, worktreeArgument},
              }},
             {u"additionalProperties"_s, false},
         }},
        {u"annotations"_s, QJsonObject{{u"readOnlyHint"_s, true}, {u"openWorldHint"_s, false}}},
    });
    appendTestTools(tools, worktreeArgument);
    // Only when a language server can answer here, naming the languages.
    if (const QList<const Lsp::ServerKind *> servers = offeredLspServers(); !servers.isEmpty()) {
        QStringList languages;
        for (const Lsp::ServerKind *kind : servers) {
            languages.append(u"%1 (%2)"_s.arg(kind->language, kind->name));
        }
        const QString common =
            u" Give the file, the line and the name as it's written on that line. Here for %1. For an overview, another "
            "language, or when it says there's no server, use code_map. A project's first question may answer that the server "
            "is still reading the project: that's no error, ask again in a minute. Read-only."_s.arg(languages.join(u", "_s));
        const QJsonObject schema{
            {u"type"_s, u"object"_s},
            {u"properties"_s,
             QJsonObject{
                 {u"path"_s, QJsonObject{{u"type"_s, u"string"_s}, {u"description"_s, u"The file, by its path from the project folder."_s}}},
                 {u"line"_s, QJsonObject{{u"type"_s, u"integer"_s}, {u"minimum"_s, 1}, {u"description"_s, u"The line the name is on, from 1."_s}}},
                 {u"name"_s,
                  QJsonObject{{u"type"_s, u"string"_s}, {u"description"_s, u"The function, type or variable as written on that line, e.g. \"loadConfig\"."_s}}},
                 {u"column"_s,
                  QJsonObject{{u"type"_s, u"integer"_s},
                              {u"minimum"_s, 1},
                              {u"description"_s, u"Its column on the line, from 1, in place of name (e.g. when the name is there twice)."_s}}},
                 {u"worktree"_s, worktreeArgument},
             }},
            {u"required"_s, QJsonArray{u"path"_s, u"line"_s}},
            {u"additionalProperties"_s, false},
        };
        const QJsonObject annotations{{u"readOnlyHint"_s, true}, {u"openWorldHint"_s, false}};
        tools.append(QJsonObject{
            {u"name"_s, u"go_to_definition"_s},
            {u"title"_s, u"Go to definition"_s},
            {u"description"_s,
             QString(u"Where something used on a line of the project's code is defined, asked of a language server, as an editor's "
                     "\"Go to definition\" does: exact, where a search by name also finds comments, strings and other things with "
                     "that name."_s
                     + common)},
            {u"inputSchema"_s, schema},
            {u"annotations"_s, annotations},
        });
        tools.append(QJsonObject{
            {u"name"_s, u"find_references"_s},
            {u"title"_s, u"Find references"_s},
            {u"description"_s,
             QString(u"Every place in the project that uses the function, type or variable named on a line, asked of a language "
                     "server, as an editor's \"Find references\" does: exact, where a search by name also finds comments, strings "
                     "and other things with that name. Use it before changing or removing something."_s
                     + common)},
            {u"inputSchema"_s, schema},
            {u"annotations"_s, annotations},
        });
        // Only from the servers that answer it (clangd and rust-analyzer):
        // the others' files get code_map's "Extended by", which code_map
        // itself also gives.
        QStringList implementing;
        for (const Lsp::ServerKind *kind : servers) {
            if (kind->answersImplementations) {
                implementing.append(u"%1 (%2)"_s.arg(kind->language, kind->name));
            }
        }
        if (!implementing.isEmpty()) {
            tools.append(QJsonObject{
                {u"name"_s, u"find_implementations"_s},
                {u"title"_s, u"Find implementations"_s},
                {u"description"_s,
                 u"What implements or overrides the thing named on a line, asked of a language server, as an editor's \"Go to "
                 "implementation\" does: a class's subclasses, a virtual method's overrides, a trait's impls. Use it before "
                 "changing what they must follow. Give the file, the line and the name as it's written on that line, on its "
                 "definition or where it's used. Here for %1. For other files it answers with code_map's \"Extended by\", by "
                 "name. A project's first question may answer that the server is still reading the project: that's no error, "
                 "ask again in a minute. Read-only."_s.arg(implementing.join(u", "_s))},
                {u"inputSchema"_s, schema},
                {u"annotations"_s, annotations},
            });
        }
    }
    tools.append(QJsonObject{
        {u"name"_s, u"compact_after_turn"_s},
        {u"title"_s, u"Compact the chat after this turn"_s},
        {u"description"_s,
         u"Ask Plasma LLM to compact this chat when your turn ends, e.g. when you have just finished a piece of work, so the "
         "next one starts with a smaller context and costs less. It sends you /compact with the user's instructions, or with "
         "`instructions` for this once. Plasma LLM also does it by itself after a turn once the context passes the user's "
         "setting. Write down where you are with journal_write first: it's handed back after the compaction. Afterwards, "
         "chat_search finds what the summary left out. In the middle of a task, give `then`: Plasma LLM sends it back to "
         "you once the compaction is done, so you carry on without the user having to write; without it, it's the user's "
         "turn.\n"
         "With `model` (and `effort`, `why`), it instead suggests going on with another model after compacting, when what's "
         "next fits one better: a cheaper one for routine work (renaming, moving code, running tests), a stronger one or more "
         "effort for hard design or debugging. The user decides on a card: compact now and switch, switch at the next "
         "compaction, or keep this one. Nothing changes until they choose; don't wait for it."_s},
        {u"inputSchema"_s,
         QJsonObject{
             {u"type"_s, u"object"_s},
             {u"properties"_s,
              QJsonObject{
                  {u"instructions"_s,
                   QJsonObject{{u"type"_s, u"string"_s}, {u"description"_s, u"What the summary should keep (instead of the user's instructions)."_s}}},
                  {u"then"_s,
                   QJsonObject{{u"type"_s, u"string"_s},
                               {u"description"_s,
                                u"What you'll carry on with, in a sentence: sent back to you once the compaction is done. Leave it "
                                "out when the work is done and it's the user's turn. Not with `model`."_s}}},
                  {u"model"_s,
                   QJsonObject{{u"type"_s, u"string"_s},
                               {u"description"_s, u"Suggest this model for after the compaction, by its name in the model menu (e.g. \"Sonnet\")."_s}}},
                  {u"effort"_s, QJsonObject{{u"type"_s, u"string"_s}, {u"description"_s, u"With model: the effort to go on with (e.g. \"medium\")."_s}}},
                  {u"why"_s, QJsonObject{{u"type"_s, u"string"_s}, {u"description"_s, u"With model: why, in a short sentence the user reads."_s}}},
              }},
         }},
        {u"annotations"_s, QJsonObject{{u"readOnlyHint"_s, false}, {u"destructiveHint"_s, false}, {u"idempotentHint"_s, true}, {u"openWorldHint"_s, false}}},
    });
    const QJsonObject noArguments{{u"type"_s, u"object"_s}, {u"properties"_s, QJsonObject()}, {u"additionalProperties"_s, false}};
    const QJsonObject readOnly{{u"readOnlyHint"_s, true}, {u"openWorldHint"_s, false}};
    tools.append(QJsonObject{
        {u"name"_s, u"context_check"_s},
        {u"title"_s, u"How full this chat is"_s},
        {u"description"_s,
         u"How full this chat's context is (tokens used, as of your last step), and how far it is from where it gets "
         "compacted: Plasma LLM's point (the user's setting), the agent's own, or the model's window. Then what used the "
         "tokens: this chat's measured counts and cost, which tools' results filled it since the last compaction, and RTK's "
         "savings today. Plasma LLM also tells you by itself at 80%, so you can write down where you are with journal_write "
         "before a compaction."_s},
        {u"inputSchema"_s, noArguments},
        {u"annotations"_s, readOnly},
    });
    if (offersWeekCheck()) {
        tools.append(QJsonObject{
            {u"name"_s, u"week_check"_s},
            {u"title"_s, u"The Claude plan's use"_s},
            {u"description"_s,
             u"How much of the Claude plan's limits is used, as claude.ai shows it: the 5-hour session and the week, in percent, "
             "with when each resets. It's all of the user's Claude use, not only this chat. Plasma LLM also tells you by itself "
             "at 80%, so you can finish the step you're on and write down where you are with journal_write."_s},
            {u"inputSchema"_s, noArguments},
            {u"annotations"_s, readOnly},
        });
    }
    tools.append(QJsonObject{
        {u"name"_s, u"get_selection"_s},
        {u"title"_s, u"Read what the user selected"_s},
        {u"description"_s,
         u"Read the text the user has selected in Plasma LLM: in its Viewer (with the file and lines) or in its Terminal "
         "tab. Use it when the user refers to \"this\", \"the selected code\" or \"what I highlighted\"."_s},
        {u"inputSchema"_s, QJsonObject{{u"type"_s, u"object"_s}, {u"properties"_s, QJsonObject{}}}},
        {u"annotations"_s, QJsonObject{{u"readOnlyHint"_s, true}, {u"openWorldHint"_s, false}}},
    });
    QJsonObject wakeProperties{
        {u"minutes"_s,
         QJsonObject{{u"type"_s, u"number"_s},
                     {u"minimum"_s, 0},
                     {u"maximum"_s, MaxWakeMinutes},
                     {u"description"_s, u"Wake you after this long (decimals allowed: 0.5 is 30 seconds). With another condition, it is the longest you wait."_s}}},
        {u"file"_s,
         QJsonObject{{u"type"_s, u"string"_s},
                     {u"description"_s, u"Wake you when this file changes, or appears if it doesn't exist yet (e.g. a build's output). Relative to the project folder, or absolute."_s}}},
        {u"note"_s,
         QJsonObject{{u"type"_s, u"string"_s},
                     {u"description"_s, u"A note to yourself, given back when you are woken (e.g. what to check next)."_s}}},
        {u"cancel"_s, QJsonObject{{u"type"_s, u"boolean"_s}, {u"description"_s, u"Drop the wake you asked for."_s}}},
    };
    appendNoteTools(tools, wakeProperties);
    if (m_phoneHost) {
        wakeProperties.insert(u"device"_s,
                              QJsonObject{{u"type"_s, u"string"_s},
                                          {u"enum"_s, QJsonArray{u"connects"_s, u"leaves"_s}},
                                          {u"description"_s,
                                           u"Wake you when a device (DroidACP on a phone or tablet) connects to phone access, or "
                                           "when one leaves; e.g. to know the user is ready to try a build there."_s}});
        tools.append(QJsonObject{
            {u"name"_s, u"devices"_s},
            {u"title"_s, u"Connected devices"_s},
            {u"description"_s,
             u"The devices using this chat through phone access (DroidACP on a phone or tablet, over Tailscale): whether "
             "phone access is on, each device connected with its app and version, the companion protocol it speaks, since "
             "when and the chat it shows, and the latest to leave, with why (closed, or the connection lost)."_s},
            {u"inputSchema"_s, QJsonObject{{u"type"_s, u"object"_s}, {u"properties"_s, QJsonObject{}}}},
            {u"annotations"_s, QJsonObject{{u"readOnlyHint"_s, true}, {u"openWorldHint"_s, false}}},
        });
        tools.append(QJsonObject{
            {u"name"_s, u"extra_paths"_s},
            {u"title"_s, u"Extra agent paths"_s},
            {u"description"_s,
             u"Folders (or files) outside the project where agents keep things, such as pictures they generate. A picture "
             "you name in a reply reaches the user's phone or tablet only from the project folder, Plasma LLM's cache, "
             "~/Downloads/TabDeskAgent and these. Add the folder where you save such files. Every tab's agent shares the "
             "list, and the user sees and edits it in Settings. Without arguments it lists them."_s},
            {u"inputSchema"_s,
             QJsonObject{
                 {u"type"_s, u"object"_s},
                 {u"properties"_s,
                  QJsonObject{
                      {u"add"_s,
                       QJsonObject{{u"type"_s, u"string"_s},
                                   {u"description"_s, u"A folder or file to add: ~/…, an absolute path, or one relative to the project folder."_s}}},
                      {u"remove"_s, QJsonObject{{u"type"_s, u"string"_s}, {u"description"_s, u"One to take out."_s}}},
                  }},
             }},
            {u"annotations"_s, QJsonObject{{u"readOnlyHint"_s, false}, {u"destructiveHint"_s, false}, {u"idempotentHint"_s, true}, {u"openWorldHint"_s, false}}},
        });
    }
    if (m_terminalAvailable) {
        wakeProperties.insert(u"terminal"_s,
                              QJsonObject{{u"type"_s, u"string"_s},
                                          {u"enum"_s, QJsonArray{u"yours"_s, u"own"_s}},
                                          {u"description"_s,
                                           u"Wake you when the command running in this terminal tab finishes (\"own\": your tab; "
                                           "\"yours\": the user's), with its last lines. Something must be running there."_s}});
    }
    tools.append(QJsonObject{
        {u"name"_s, u"wake_me"_s},
        {u"title"_s, u"Wake me later"_s},
        {u"description"_s,
         u"Ask Plasma LLM to send you a message later, so you can end your turn instead of waiting or polling: %1"
         "when a file changes, %2or after some minutes; with several, the first one met "
         "wakes you. For long builds and test runs, a server starting, or something the user is doing elsewhere. The "
         "message arrives as a new prompt marked as sent automatically; if a turn is running then, it comes when that turn "
         "ends. One wake at a time: asking again replaces it. The user sees that you are waiting and can wake you early "
         "or cancel."_s.arg(m_terminalAvailable ? u"when a command in a terminal tab finishes, "_s : QString(),
                            m_noteBoard ? u"when another agent sends you a note, "_s : QString())},
        {u"inputSchema"_s, QJsonObject{{u"type"_s, u"object"_s}, {u"properties"_s, wakeProperties}}},
        {u"annotations"_s, QJsonObject{{u"readOnlyHint"_s, false}, {u"destructiveHint"_s, false}, {u"openWorldHint"_s, false}}},
    });
    if (m_terminalAvailable) {
        const QJsonObject terminalProperty{
            {u"type"_s, u"string"_s},
            {u"enum"_s, QJsonArray{u"yours"_s, u"own"_s}},
        };
        const QJsonObject linesProperty{
            {u"type"_s, u"integer"_s},
            {u"minimum"_s, 1},
            {u"maximum"_s, MaxTerminalLines},
            {u"description"_s, u"How many of its last lines (default %1)."_s.arg(DefaultTerminalLines)},
        };
        QJsonObject readTerminal = terminalProperty;
        readTerminal.insert(u"description"_s,
                            u"\"yours\": the user's terminal tab they have in front (e.g. to see an error they got); \"own\": your own tab. "
                            "Default: the one you type in."_s);
        tools.append(QJsonObject{
            {u"name"_s, u"terminal_read"_s},
            {u"title"_s, u"Read a terminal"_s},
            {u"description"_s,
             u"Read a terminal tab in Plasma LLM's Terminal panel, as the user sees it: its last lines (with scrollback), its "
             "folder and what is running in it."_s},
            {u"inputSchema"_s,
             QJsonObject{{u"type"_s, u"object"_s}, {u"properties"_s, QJsonObject{{u"terminal"_s, readTerminal}, {u"lines"_s, linesProperty}}}}},
            {u"annotations"_s, QJsonObject{{u"readOnlyHint"_s, true}, {u"openWorldHint"_s, false}}},
        });
        QJsonObject sendTerminal = terminalProperty;
        sendTerminal.insert(u"description"_s, u"Only when the user asked for that terminal this time; leave it out to follow their choice."_s);
        tools.append(QJsonObject{
            {u"name"_s, u"terminal_send"_s},
            {u"title"_s, u"Type in a terminal"_s},
            {u"description"_s,
             u"Type into a terminal in Plasma LLM's Terminal panel, as if typed there, and get what it shows afterwards. For "
             "what the user should watch or take part in, or what keeps running (a dev server, a watcher, a REPL); your "
             "own command tool stays better for quick commands. A newline presses Enter; \"\\u0003\" is Ctrl+C. The user "
             "chooses where you type: their own terminal tab (they see each command as you type it) or a tab of your own. "
             "Until they have, the call tells you to ask them; terminal_preference saves the answer."_s},
            {u"inputSchema"_s,
             QJsonObject{
                 {u"type"_s, u"object"_s},
                 {u"properties"_s,
                  QJsonObject{
                      {u"text"_s, QJsonObject{{u"type"_s, u"string"_s}, {u"description"_s, u"What to type, e.g. \"npm run dev\\n\"."_s}}},
                      {u"wait_seconds"_s,
                       QJsonObject{{u"type"_s, u"number"_s},
                                   {u"minimum"_s, 0},
                                   {u"maximum"_s, MaxTerminalWaitSeconds},
                                   {u"description"_s,
                                    u"Wait up to this long for the output (default %1); it answers sooner once the command has "
                                    "finished and the output stops."_s.arg(DefaultTerminalWaitSeconds)}}},
                      {u"terminal"_s, sendTerminal},
                      {u"lines"_s, linesProperty},
                  }},
                 {u"required"_s, QJsonArray{u"text"_s}},
             }},
            {u"annotations"_s, QJsonObject{{u"readOnlyHint"_s, false}, {u"destructiveHint"_s, true}, {u"openWorldHint"_s, false}}},
        });
        tools.append(QJsonObject{
            {u"name"_s, u"terminal_preference"_s},
            {u"title"_s, u"Save where you type"_s},
            {u"description"_s,
             u"Save the user's answer to where you type with terminal_send: \"yours\" (their terminal tab: they see each "
             "command as you type it), \"own\" (a terminal tab of your own, which they can also watch) or \"ask\" (ask them "
             "again next time). Call it after asking them. Without `choice` it tells you the current one."_s},
            {u"inputSchema"_s,
             QJsonObject{
                 {u"type"_s, u"object"_s},
                 {u"properties"_s,
                  QJsonObject{
                      {u"choice"_s, QJsonObject{{u"type"_s, u"string"_s}, {u"enum"_s, QJsonArray{u"yours"_s, u"own"_s, u"ask"_s}}}},
                      {u"remember"_s,
                       QJsonObject{{u"type"_s, u"string"_s},
                                   {u"enum"_s, QJsonArray{u"project"_s, u"everywhere"_s}},
                                   {u"description"_s, u"For this project (default) or for all projects."_s}}},
                  }},
             }},
            {u"annotations"_s, QJsonObject{{u"readOnlyHint"_s, false}, {u"destructiveHint"_s, false}, {u"idempotentHint"_s, true}, {u"openWorldHint"_s, false}}},
        });
    }
    if (m_canRestartApp && !AppStatus::sourceDir().isEmpty()) {
        tools.append(QJsonObject{
            {u"name"_s, u"app_status"_s},
            {u"title"_s, u"What Plasma LLM is running"_s},
            {u"description"_s,
             u"What the running Plasma LLM is (its version, when it started and was built, its commit, the companion "
             "protocol it speaks) and what has changed in its source folder since: new commits, uncommitted changes, and "
             "the files a restart would pick up (QML needs only a restart; C++ needs a rebuild, which restart_app does). "
             "Check it before telling the user a restart is needed, or which one."_s},
            {u"inputSchema"_s, QJsonObject{{u"type"_s, u"object"_s}, {u"properties"_s, QJsonObject{}}}},
            {u"annotations"_s, QJsonObject{{u"readOnlyHint"_s, true}, {u"openWorldHint"_s, false}}},
        });
    }
    if (m_canRestartApp) {
        tools.append(QJsonObject{
            {u"name"_s, u"restart_app"_s},
            {u"title"_s, u"Rebuild and restart Plasma LLM"_s},
            {u"description"_s,
             u"Rebuild Plasma LLM from its source folder (cmake --build on the build folder it runs from) and restart it, "
             "to try changes to Plasma LLM's own code. Its QML is loaded from the source folder at start, so QML changes "
             "need only the restart; C++ changes need the rebuild. If the build fails you get its errors and nothing "
             "restarts. Otherwise the app restarts when your turn ends, reopens this chat with your memory of it, and sends "
             "you a message so you can carry on (for example, check the change with the screenshot tool)."_s},
            {u"inputSchema"_s,
             QJsonObject{
                 {u"type"_s, u"object"_s},
                 {u"properties"_s,
                  QJsonObject{{u"rebuild"_s,
                               QJsonObject{{u"type"_s, u"boolean"_s},
                                           {u"description"_s, u"Build before restarting (default true). False restarts the current build."_s}}},
                              {u"end_tests"_s,
                               QJsonObject{{u"type"_s, u"boolean"_s},
                                           {u"description"_s,
                                            u"Restart even while tests started with run_tests run, in any tab, which ends them. Without "
                                            "it you're told whose they are and nothing restarts."_s}}}}},
             }},
            {u"annotations"_s,
             QJsonObject{{u"readOnlyHint"_s, false}, {u"destructiveHint"_s, false}, {u"idempotentHint"_s, false}, {u"openWorldHint"_s, false}}},
        });
    }
    if (!m_pixelPersonOffer.isEmpty()) {
        tools.append(PixelPeople::toolDefinition(m_pixelPersonOffer));
    }
    if (m_dressOffered) {
        tools.append(PixelPeople::dressToolDefinition());
    }
    if (offersUiTools()) {
        for (const QJsonValue &tool : AgentTestWindow::toolDefinitions()) {
            tools.append(tool);
        }
    }
    m_toolServer->setInstructions(toolInstructions(tools));
    m_toolServer->setTools(tools);
}

bool AgentSession::offersUiTools() const
{
    // Tests turn them on anywhere (they never run in the source folder).
    if (qEnvironmentVariableIntValue("PLASMALLM_UI_TOOLS") == 1) {
        return true;
    }
    const QString source = AppStatus::sourceDir();
    return m_canRestartApp && !source.isEmpty() && QFileInfo(effectiveCwd()).canonicalFilePath() == QFileInfo(source).canonicalFilePath();
}

void AgentSession::uiTool(int callId, const QString &tool, const QJsonObject &arguments)
{
    if (!offersUiTools()) {
        m_toolServer->reply(callId, McpServer::textResult(u"The test window is for working on Plasma LLM itself: a chat in its source folder, in the window run from scripts/run.sh."_s, true));
        return;
    }
    if (!m_testWindow) {
        m_testWindow = new AgentTestWindow(this);
        connect(m_testWindow, &AgentTestWindow::logLine, this, &AgentSession::appendLog);
    }
    m_testWindow->call(tool, arguments, [this, callId](const QJsonObject &answer, const QImage &image, const QString &size) {
        if (!m_toolServer) {
            return;
        }
        QJsonObject result = answer;
        if (!image.isNull()) {
            const int maxSide = size == u"small"_s ? SmallScreenshotSide : LargeScreenshotSide;
            const QString path = Screenshots::saveToCache(image, u"test-window"_s);
            const Screenshots::Encoded encoded = Screenshots::encodeForModel(image, maxSide);
            if (!path.isEmpty()) {
                m_screenshotFiles.insert(QString::fromLatin1(QCryptographicHash::hash(encoded.data, QCryptographicHash::Sha1).toHex()), path);
            }
            QString text = u"Screenshot of the test window, %1×%2 px"_s.arg(image.width()).arg(image.height());
            if (encoded.size != image.size()) {
                text += u" (you see it scaled to %1×%2)"_s.arg(encoded.size.width()).arg(encoded.size.height());
            }
            if (!path.isEmpty()) {
                text += u". Full size: [%1](%2)"_s.arg(QFileInfo(path).fileName(), QUrl::fromLocalFile(path).toString());
            }
            QJsonArray content = result.value(u"content"_s).toArray();
            content.append(QJsonObject{{u"type"_s, u"text"_s}, {u"text"_s, QString(text + u'.')}});
            content.append(QJsonObject{{u"type"_s, u"image"_s}, {u"data"_s, QString::fromLatin1(encoded.data.toBase64())}, {u"mimeType"_s, encoded.mimeType}});
            result.insert(u"content"_s, content);
        }
        m_toolServer->reply(callId, result);
    });
}

// This chat's own project, for the code map and the language servers: never
// the home folder a chat with no folder falls back to, or /, which would take
// in every project at once. Empty when there's none.
WorkPlaces &AgentSession::workPlaces()
{
    // Kept for the tab's folder: started on it, and again when it changes.
    if (const QString tab = projectFolder(m_workingDirectory); m_workPlaces.tabFolder() != tab) {
        m_workPlaces.reset(tab);
    }
    return m_workPlaces;
}

QString AgentSession::projectFolder(const QString &workingDirectory)
{
    const QString root = QFileInfo(workingDirectory).isDir() ? QDir(workingDirectory).absolutePath() : QString();
    return root.isEmpty() || QDir(root) == QDir::home() || QDir(root).isRoot() ? QString() : root;
}

// `note` first in an answer, on its own line, when there is one.
static QString withNote(const QString &note, const QString &text)
{
    return note.isEmpty() ? text : note + u'\n' + text;
}

void AgentSession::codeMapTool(int callId, const QJsonObject &arguments)
{
    const QString tab = projectFolder(m_workingDirectory);
    if (tab.isEmpty()) {
        m_toolServer->reply(callId, McpServer::textResult(u"This chat has no project folder to map."_s, true));
        return;
    }
    const auto text = [&](const QString &key) {
        return arguments.value(key).toString().trimmed();
    };
    const QString name = text(u"name"_s);
    const QString file = text(u"file"_s);
    // Counted with the searches; a name it asked about needs no answer to a
    // search for it (agentsearchanswer.cpp).
    ++m_turnCodeMapCalls;
    if (!name.isEmpty()) {
        m_searchAnswered.insert(name);
        const qsizetype colons = name.lastIndexOf(u"::"_s);
        m_searchAnswered.insert(name.mid(std::max(colons < 0 ? qsizetype(0) : colons + 2, name.lastIndexOf(u'.') + 1)));
    }
    // The tab's folder, or the worktree the agent works in or names.
    const Git::Picked picked = pickCodeFolder(arguments, file);
    if (!picked.error.isEmpty()) {
        m_toolServer->reply(callId, McpServer::textResult(picked.error, true));
        return;
    }
    const QString root = picked.folder;
    const QString note = picked.note;
    // "1200-2400", "1200-" or "-2400": a part of a big file's outline.
    const QString lines = text(u"lines"_s);
    const int dash = int(lines.indexOf(u'-'));
    const int fromLine = (dash < 0 ? lines : lines.left(dash)).trimmed().toInt();
    const int toLine = dash < 0 ? 0 : lines.mid(dash + 1).trimmed().toInt();
    const QString under = text(u"under"_s);
    const bool unused = arguments.value(u"unused"_s).toBool();
    // Reading a big project's files takes a moment, so it's done off the
    // window's thread; the answer comes back on it.
    const QPointer<McpServer> server = m_toolServer;
    QThreadPool::globalInstance()->start([=]() {
        // The map kept from last time, if no file has changed since.
        const std::shared_ptr<const CodeMap> map = CodeMap::shared(root);
        QString answer;
        if (map->isEmpty()) {
            answer = u"No definitions found: this folder has no code in a language the code map reads (see the tool's description for "
                     "the list)."_s;
        } else if (!name.isEmpty()) {
            // Not defined here: the project's other worktrees, which may have it.
            answer = map->aboutName(name, Git::otherWorktrees(tab, root));
        } else if (!file.isEmpty()) {
            answer = map->aboutFile(file, fromLine, toLine);
        } else if (unused) {
            answer = map->unusedReport(under);
        } else {
            answer = map->summary();
        }
        QMetaObject::invokeMethod(
            QCoreApplication::instance(),
            [server, callId, answer = withNote(note, answer)]() {
                if (server) {
                    server->reply(callId, McpServer::textResult(answer));
                }
            },
            Qt::QueuedConnection);
    });
}

// The real language servers agents may use, each switched on once it has
// been tried with this app (docs/lsp-tools.md, slices 4 to 7): until then
// their questions go to code_map. A test's stand-in (its PLASMALLM_LSP_…
// variable) is always on.
static bool lspServerOn(const Lsp::ServerKind &kind)
{
    static const QSet<QString> tried{u"clangd"_s, u"rust-analyzer"_s, u"qmlls"_s, u"godot"_s};
    return qEnvironmentVariableIsSet(kind.override) || tried.contains(kind.id);
}

// The servers whose language a project has files in (2026-11-30: a server only for a project written in its language), from
// the files git tracks or would track, or a walk outside a repository.
// rust-analyzer also needs a Cargo.toml. Kept for ten minutes per folder,
// as the tools are offered when a chat starts.
static QSet<QString> projectLanguages(const QString &root)
{
    struct Kept {
        QDateTime at;
        QSet<QString> ids;
    };
    static QHash<QString, Kept> kept;
    if (const auto it = kept.constFind(root); it != kept.cend() && it->at.secsTo(QDateTime::currentDateTimeUtc()) < 600) {
        return it->ids;
    }
    QStringList paths;
    QProcess git;
    git.start(u"git"_s, {u"-C"_s, root, u"ls-files"_s, u"--cached"_s, u"--others"_s, u"--exclude-standard"_s, u"-z"_s});
    if (git.waitForFinished(10000) && git.exitStatus() == QProcess::NormalExit && git.exitCode() == 0) {
        for (const QByteArray &name : git.readAllStandardOutput().split('\0')) {
            if (!name.isEmpty()) {
                paths.append(QString::fromUtf8(name));
            }
        }
    } else {
        // Not a repository: the folder, without hidden folders and the
        // usual build output, and only so far.
        static const QSet<QString> skipped{u"build"_s, u"target"_s, u"node_modules"_s};
        QStringList folders{root};
        while (!folders.isEmpty() && paths.size() < 20000) {
            const QDir dir(folders.takeFirst());
            for (const QFileInfo &info : dir.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot | QDir::NoSymLinks)) {
                if (info.isDir()) {
                    if (!info.fileName().startsWith(u'.') && !skipped.contains(info.fileName())) {
                        folders.append(info.filePath());
                    }
                } else {
                    paths.append(info.filePath());
                }
            }
        }
    }
    QSet<QString> ids;
    bool cargo = false;
    for (const QString &path : std::as_const(paths)) {
        if (const Lsp::ServerKind *kind = Lsp::kindForPath(path)) {
            ids.insert(kind->id);
        }
        cargo = cargo || QFileInfo(path).fileName() == u"Cargo.toml";
    }
    if (!cargo) {
        ids.remove(u"rust-analyzer"_s);
    }
    kept.insert(root, Kept{QDateTime::currentDateTimeUtc(), ids});
    return ids;
}

QList<const Lsp::ServerKind *> AgentSession::offeredLspServers() const
{
    QList<const Lsp::ServerKind *> offered;
    const QString root = projectFolder(m_workingDirectory);
    if (root.isEmpty()) {
        return offered;
    }
    QSet<QString> languages;
    bool looked = false;
    for (const Lsp::ServerKind &kind : Lsp::serverKinds()) {
        if (!lspServerOn(kind)) {
            continue;
        }
        // A test's stand-in is offered whatever the project holds.
        if (!qEnvironmentVariableIsSet(kind.override)) {
            if (!std::exchange(looked, true)) {
                languages = projectLanguages(root);
            }
            if (!languages.contains(kind.id)) {
                continue;
            }
        }
        if (Lsp::findServer(kind, root).ok()) {
            offered.append(&kind);
        }
    }
    return offered;
}

bool AgentSession::offersImplementations() const
{
    const QList<const Lsp::ServerKind *> servers = offeredLspServers();
    return std::any_of(servers.begin(), servers.end(), [](const Lsp::ServerKind *kind) {
        return kind->answersImplementations;
    });
}

Lsp::Manager *AgentSession::lspManager(const QString &root)
{
    if (root.isEmpty()) {
        return nullptr;
    }
    std::shared_ptr<Lsp::Manager> &lsp = m_lsp[root];
    if (!lsp) {
        lsp = Lsp::Manager::shared(root);
        connect(lsp.get(), &Lsp::Manager::serverEnded, this, [this](const QString &, const QString &why, const QString &stderrTail) {
            appendLog(stderrTail.isEmpty() ? u"Language server: %1"_s.arg(why)
                                           : u"Language server: %1. The last it wrote to stderr:\n%2"_s.arg(why, stderrTail));
        });
    }
    return lsp.get();
}

Git::Picked AgentSession::pickCodeFolder(const QJsonObject &arguments, const QString &path)
{
    return workPlaces().pick(arguments.value(u"worktree").toString().trimmed(), path);
}

// No language server for the file (or none that answers find_implementations
// there): code_map by name, which matches text and can mix up things sharing
// a name, so the answer says so.
static void lspFallback(const QPointer<McpServer> &server, int callId, const QString &tab, const QString &root, const QString &note,
                        const QString &name, const QString &why, bool implementations)
{
    if (name.isEmpty()) {
        server->reply(callId,
                      McpServer::textResult(withNote(note, u"No language server for this file (%1). code_map can still look the name up."_s.arg(why)),
                                            true));
        return;
    }
    QThreadPool::globalInstance()->start([=]() {
        const std::shared_ptr<const CodeMap> map = CodeMap::shared(root);
        const QString worktrees = Git::otherWorktrees(tab, root);
        const QString about = map->isEmpty()   ? u"No definitions found."_s
                              : implementations ? map->aboutImplementations(name, worktrees)
                                                : map->aboutName(name, worktrees);
        const QString answer = (implementations ? u"No language server answers this for this file (%1), so this is code_map by name, "
                                                  "which can mix up things that share a name:\n\n%2"_s
                                                : u"No language server for this file (%1), so this is code_map by name, which can mix up "
                                                  "things that share a name:\n\n%2"_s)
                                   .arg(why, about);
        QMetaObject::invokeMethod(
            QCoreApplication::instance(),
            [server, callId, answer, note]() {
                if (server) {
                    server->reply(callId, McpServer::textResult(withNote(note, answer)));
                }
            },
            Qt::QueuedConnection);
    });
}

void AgentSession::lspTool(int callId, const QString &tool, const QJsonObject &arguments)
{
    const QString path = arguments.value(u"path").toString().trimmed();
    const int line = arguments.value(u"line").toInt();
    const QString name = arguments.value(u"name").toString().trimmed();
    const int column = arguments.value(u"column").toInt();
    const QString tab = projectFolder(m_workingDirectory);
    if (tab.isEmpty()) {
        m_toolServer->reply(callId, McpServer::textResult(u"This chat has no project folder."_s, true));
        return;
    }
    if (path.isEmpty() || line < 1 || (name.isEmpty() && column < 1)) {
        m_toolServer->reply(callId, McpServer::textResult(u"Give the file (path), the line (from 1) and the name on that line, or its column."_s, true));
        return;
    }
    // The tab's folder, or the worktree the agent works in or names.
    const Git::Picked picked = pickCodeFolder(arguments, path);
    if (!picked.error.isEmpty()) {
        m_toolServer->reply(callId, McpServer::textResult(picked.error, true));
        return;
    }
    Lsp::Manager *lsp = lspManager(picked.folder);
    const QString root = lsp->root();
    const QString note = picked.note;
    // The answer can come after this chat has gone (src/lsp/ always calls
    // back, within about a minute); a reply to a call the agent cancelled
    // is dropped by McpServer, which has forgotten it.
    const QPointer<McpServer> server = m_toolServer;
    const bool implementations = tool == u"find_implementations"_s;
    auto done = [server, callId, tab, root, note, name, implementations](Lsp::Manager::Status status, const QString &text) {
        if (!server) {
            return;
        }
        switch (status) {
        case Lsp::Manager::Status::Ok:
        case Lsp::Manager::Status::StillLoading: // no error: asking again in a minute is right
            server->reply(callId, McpServer::textResult(withNote(note, text)));
            break;
        case Lsp::Manager::Status::Error:
            server->reply(callId, McpServer::textResult(withNote(note, text), true));
            break;
        case Lsp::Manager::Status::NoServer:
            lspFallback(server, callId, tab, root, note, name, text, implementations);
            break;
        }
    };
    // A server that isn't switched on yet answers as none would.
    if (const Lsp::ServerKind *kind = Lsp::kindForPath(path); kind && !lspServerOn(*kind)) {
        done(Lsp::Manager::Status::NoServer, u"%1 isn't switched on in Plasma LLM yet"_s.arg(kind->name));
        return;
    }
    // A path from the project's folder is from the folder picked.
    const QString file = path.startsWith(u"~/"_s) ? QDir::homePath() + path.mid(1) : QDir::isAbsolutePath(path) ? path : QDir(root).filePath(path);
    if (tool == u"go_to_definition"_s) {
        lsp->definition(file, line, name, column, done);
    } else if (implementations) {
        lsp->implementations(file, line, name, column, done);
    } else {
        lsp->references(file, line, name, column, done);
    }
}

void AgentSession::handleToolCall(int callId, const QString &tool, const QJsonObject &arguments)
{
    if (tool == u"go_to_definition"_s || tool == u"find_references"_s || tool == u"find_implementations"_s) {
        lspTool(callId, tool, arguments);
        return;
    }
    if (tool == u"read_log"_s) {
        m_toolServer->reply(callId, McpServer::textResult(readLogForAgent(arguments)));
        return;
    }
    if (tool == u"restart_app"_s) {
        restartAppTool(callId, arguments);
        return;
    }
    if (AgentTestWindow::isTool(tool)) {
        uiTool(callId, tool, arguments);
        return;
    }
    if (tool == u"devices"_s) {
        m_toolServer->reply(callId,
                            m_phoneHost ? McpServer::textResult(m_phoneHost->describeDevices())
                                        : McpServer::textResult(u"Phone access isn't available here."_s, true));
        return;
    }
    if (tool == u"app_status"_s) {
        QString status = AppStatus::describe(PhoneHost::protocolVersion());
        if (m_diagnostics) {
            status += u"\nThis chat's diagnostic log is on (the user's switch), since %1: %2"_s.arg(
                QLocale::system().toString(m_diagnostics->startedAt().time(), QLocale::ShortFormat), FileUtils().displayPath(m_diagnostics->path()));
        }
        m_toolServer->reply(callId, McpServer::textResult(status));
        return;
    }
    if (tool == u"extra_paths"_s) {
        extraPathsTool(callId, arguments);
        return;
    }
    if (tool == u"journal_write"_s || tool == u"journal_read"_s) {
        journalTool(callId, tool, arguments);
        return;
    }
    if (tool == u"chat_search"_s && (arguments.contains(u"ref"_s) || arguments.value(u"chats").toString() == u"project"_s)) {
        chatSearchProject(callId, arguments);
        return;
    }
    if (tool == u"chat_search"_s) {
        // Claude's transcript has the whole chat; another agent's, what the app recorded.
        QList<ChatSearch::Message> messages = ChatSearch::claudeTranscript(effectiveCwd(), m_sessionId);
        if (messages.isEmpty()) {
            messages = ChatSearch::fromLog(m_sessionLog);
        }
        // Not the running turn, which the agent has (its prompt may have the very words).
        const QString asked = m_promptBlocks.at(0).toObject().value(u"text").toString().simplified().left(100);
        if (m_status == Prompting && !asked.isEmpty()) {
            const auto last = std::find_if(messages.crbegin(), messages.crend(), [](const ChatSearch::Message &m) { return m.fromUser; });
            if (last != messages.crend() && last->text.simplified().startsWith(asked)) {
                messages.erase(std::prev(last.base()), messages.end());
            }
        }
        const int limit = qBound(1, arguments.value(u"limit").toInt(8), 30);
        m_toolServer->reply(callId,
                            McpServer::textResult(ChatSearch::search(messages, arguments.value(u"text").toString(),
                                                                     arguments.value(u"who").toString(), limit)));
        return;
    }
    if (tool == u"code_map"_s) {
        codeMapTool(callId, arguments);
        return;
    }
    if (tool == u"blast_radius"_s) {
        blastTool(callId, arguments);
        return;
    }
    if (tool == u"run_tests"_s) {
        runTestsTool(callId, arguments);
        return;
    }
    if (tool == u"test_setup"_s) {
        testSetupTool(callId, arguments);
        return;
    }
    if (tool == u"context_check"_s || tool == u"week_check"_s) {
        usageTool(callId, tool);
        return;
    }
    if (tool == u"compact_after_turn"_s) {
        if (!compactOffered()) {
            m_toolServer->reply(callId, McpServer::textResult(u"This agent offers no /compact, so Plasma LLM can't compact the chat."_s, true));
            return;
        }
        if (!arguments.value(u"model").toString().trimmed().isEmpty() || !arguments.value(u"effort").toString().trimmed().isEmpty()) {
            suggestModelSwitch(callId, arguments);
            return;
        }
        m_compactRequested = arguments.value(u"instructions").toString();
        m_compactThen = arguments.value(u"then").toString().trimmed().left(2000);
        m_compactThenDue = false;
        appendLog(u"The agent asked to be compacted after its turn%1"_s.arg(m_compactThen.isEmpty() ? QString() : u", then to go on"_s));
        const QString with = m_compactRequested->trimmed().isEmpty() ? u"the user's instructions"_s : u"your instructions"_s;
        m_toolServer->reply(callId,
                            McpServer::textResult(m_compactThen.isEmpty()
                                                      ? u"The chat will be compacted when this turn ends (/compact, with %1). Afterwards "
                                                        "it's the user's turn: nothing wakes you (`then` would)."_s.arg(with)
                                                      : u"The chat will be compacted when this turn ends (/compact, with %1), and then "
                                                        "Plasma LLM sends you your `then`, with your newest journal entries, so you "
                                                        "carry on by yourself."_s.arg(with)));
        return;
    }
    if (tool.startsWith(u"terminal_"_s)) {
        terminalTool(callId, tool, arguments);
        return;
    }
    if (tool == u"show"_s) {
        showTool(callId, arguments);
        return;
    }
    if (tool == u"wake_me"_s) {
        wakeTool(callId, arguments);
        return;
    }
    if (tool == u"pixel_person"_s) {
        bool ok = false;
        const QString answer = PixelPeople::choose(pixelPersonAgent(), m_agentName, effectiveCwd(), arguments, &ok);
        appendLog(u"The agent's pixel_person: %1"_s.arg(answer.section(u'.', 0, 0)));
        m_toolServer->reply(callId, McpServer::textResult(answer, !ok));
        return;
    }
    if (tool == u"get_dressed"_s) {
        bool ok = false;
        const QString answer = m_dailyClothes ? PixelPeople::dress(pixelPersonAgent(), effectiveCwd(), arguments, &ok)
                                              : u"The user turned off daily clothes in Plasma LLM's settings, so your clothes stay as they are."_s;
        appendLog(u"The agent's get_dressed: %1"_s.arg(answer.section(u'.', 0, 0)));
        m_toolServer->reply(callId, McpServer::textResult(answer, !ok));
        return;
    }
    if (tool == u"get_selection"_s) {
        m_toolServer->reply(callId, McpServer::textResult(selectionForAgent()));
        return;
    }
    if (tool == u"note_send"_s || tool == u"notes_read"_s) {
        noteTool(callId, tool, arguments);
        return;
    }
    if (tool == u"todo_add"_s || tool == u"todo_done"_s) {
        QString answer;
        const QString folder = QFileInfo(m_workingDirectory).isDir() ? effectiveCwd() : QString();
        const QString error = tool == u"todo_add"_s
            ? Todo::toolAdd(folder, arguments.value(u"text").toString(), arguments.value(u"section").toString(), &answer)
            : Todo::toolDone(folder, arguments.value(u"contains").toString(), &answer);
        appendLog(u"The agent's %1: %2"_s.arg(tool, error.isEmpty() ? answer.section(u'\n', 0, 0) : error));
        m_toolServer->reply(callId, McpServer::textResult(error.isEmpty() ? answer : error, !error.isEmpty()));
        return;
    }
    if (tool != u"screenshot"_s) {
        m_toolServer->reply(callId, McpServer::textResult(u"Unknown tool: %1"_s.arg(tool), true));
        return;
    }

    const QString target = arguments.value(u"target").toString(u"window"_s);
    if (target != u"window"_s && target != u"desktop"_s) {
        m_toolServer->reply(callId, McpServer::textResult(u"Unknown target \"%1\": use \"window\" or \"desktop\"."_s.arg(target), true));
        return;
    }
    if (m_screenshotAccess == u"off"_s || (target == u"desktop"_s && m_screenshotAccess != u"desktop"_s)) {
        m_toolServer->reply(callId,
                            McpServer::textResult(target == u"desktop"_s && m_screenshotAccess == u"window"_s
                                                      ? u"The user allows screenshots of the Plasma LLM window only (in its settings), not of the desktop."_s
                                                      : u"The user turned screenshots off in Plasma LLM's settings."_s,
                                                  true));
        return;
    }
    if (arguments.value(u"zoom").isObject()) {
        replyZoom(callId, target, arguments.value(u"zoom").toObject());
        return;
    }
    const QString size = arguments.value(u"size").toString(m_screenshotFrugal ? u"small"_s : u"large"_s);
    const int maxSide = size == u"small"_s ? SmallScreenshotSide : LargeScreenshotSide;
    appendLog(u"The agent takes a screenshot (%1, %2)"_s.arg(target, size));
    if (target == u"window"_s) {
        QColor background = m_screenshotBackground;
        if (!background.isValid() || background.alpha() < 255) {
            background = QGuiApplication::palette().color(QPalette::Window);
        }
        Screenshots::captureItem(m_screenshotItem, m_screenshotFrame, background, this, [this, callId, maxSide](const QImage &image, const QString &error) {
            replyScreenshot(callId, image, error, u"window"_s, maxSide);
        });
        return;
    }
    const int delayMs = qRound(qBound(0.0, arguments.value(u"delay_seconds").toDouble(), double(MaxScreenshotDelaySeconds)) * 1000);
    // The user is told first; the notice is gone before the capture.
    const int captureInMs = qMax(delayMs, DesktopNoticeMs);
    Q_EMIT desktopScreenshotNotice(true, captureInMs);
    QTimer::singleShot(captureInMs - DesktopNoticeGapMs, this, [this] {
        Q_EMIT desktopScreenshotNotice(false, 0);
    });
    QTimer::singleShot(captureInMs, this, [this, callId, maxSide] {
        Screenshots::captureDesktop(this, [this, callId, maxSide](const QImage &image, const QString &error) {
            replyScreenshot(callId, image, error, u"desktop"_s, maxSide);
        });
    });
}

void AgentSession::replyScreenshot(int callId, const QImage &image, const QString &error, const QString &target, int maxSide)
{
    if (!m_toolServer) {
        return;
    }
    if (image.isNull()) {
        const QString message = error.isEmpty() ? u"Couldn't take the screenshot."_s : error;
        appendLog(u"Screenshot failed: "_s + message);
        m_toolServer->reply(callId, McpServer::textResult(message, true));
        return;
    }
    const QString path = Screenshots::saveToCache(image, target);
    const Screenshots::Encoded encoded = Screenshots::encodeForModel(image, maxSide);
    if (!path.isEmpty()) {
        m_screenshotFiles.insert(QString::fromLatin1(QCryptographicHash::hash(encoded.data, QCryptographicHash::Sha1).toHex()), path);
        m_lastCaptures.insert(target, LastCapture{path, image.size(), encoded.size, QDateTime::currentDateTime()});
    }

    QString text = target == u"window"_s ? u"Screenshot of the Plasma LLM window"_s : u"Screenshot of the desktop"_s;
    text += u", %1×%2 px"_s.arg(image.width()).arg(image.height());
    if (encoded.size != image.size()) {
        text += u" (you see it scaled to %1×%2%3; zoom shows part of it at full resolution)"_s.arg(encoded.size.width())
                    .arg(encoded.size.height())
                    .arg(maxSide < LargeScreenshotSide ? u", size \"small\""_s : QString());
    }
    if (!path.isEmpty()) {
        text += u". Full size: [%1](%2)"_s.arg(QFileInfo(path).fileName(), QUrl::fromLocalFile(path).toString());
    }
    text += u". The user sees it in the chat."_s;

    appendLog(u"Screenshot (%1, %2×%3) saved to %4"_s.arg(target).arg(image.width()).arg(image.height()).arg(path));
    m_toolServer->reply(callId,
                        QJsonObject{{u"content"_s,
                                     QJsonArray{
                                         QJsonObject{{u"type"_s, u"text"_s}, {u"text"_s, text}},
                                         QJsonObject{{u"type"_s, u"image"_s},
                                                     {u"data"_s, QString::fromLatin1(encoded.data.toBase64())},
                                                     {u"mimeType"_s, encoded.mimeType}},
                                     }}});
}

QString AgentSession::readLogForAgent(const QJsonObject &arguments) const
{
    const int wanted = qBound(1, arguments.value(u"lines").toInt(DefaultLogToolLines), MaxLogToolLines);
    const QString source = arguments.value(u"source").toString(u"all"_s);
    const QString contains = arguments.value(u"contains").toString();

    // Lines are "HH:mm:ss " + "→ "/"← " (ACP), "stderr  ", "qml  " (Qt's
    // warnings, see QtMessages) or a note.
    auto sourceOf = [](const QString &line) {
        const QStringView entry = QStringView(line).mid(9);
        if (entry.startsWith(u"→ ") || entry.startsWith(u"← ")) {
            return u"protocol"_s;
        }
        if (entry.startsWith(u"stderr  ")) {
            return u"stderr"_s;
        }
        if (entry.startsWith(u"qml  ")) {
            return u"qml"_s;
        }
        return u"app"_s;
    };

    QStringList picked;
    int total = 0;
    for (const QString &line : m_log) {
        // This tool's own calls: they quote the search, and their results
        // repeat earlier answers, so they'd fill the answer with itself.
        if (line.contains(u"mcp__plasmallm__read_log"_s) || line.contains(u"mcp_plasmallm_read_log"_s)) {
            continue;
        }
        if (source != u"all"_s && sourceOf(line) != source) {
            continue;
        }
        if (!contains.isEmpty() && !line.contains(contains, Qt::CaseInsensitive)) {
            continue;
        }
        ++total;
        picked.append(line.size() > MaxLogToolLineChars ? line.left(MaxLogToolLineChars) + u" …"_s : line);
    }
    if (picked.size() > wanted) {
        picked = picked.mid(picked.size() - wanted);
    }
    // Keep the newest lines within the size limit.
    qsizetype size = 0;
    qsizetype first = picked.size();
    while (first > 0 && size + picked.at(first - 1).size() + 1 <= MaxLogToolChars) {
        size += picked.at(first - 1).size() + 1;
        --first;
    }
    picked = picked.mid(first);

    if (picked.isEmpty()) {
        return m_log.isEmpty() ? u"The log is empty."_s : u"No log lines match."_s;
    }
    QString header = u"%1 of %2 matching log lines"_s.arg(picked.size()).arg(total);
    if (source != u"all"_s) {
        header += u", source: "_s + source;
    }
    if (!contains.isEmpty()) {
        header += u", containing \"%1\""_s.arg(contains);
    }
    QString text = header + u":\n"_s + picked.join(u'\n');
    // The keys of the tool servers this chat was given (Plasma LLM's own, the
    // tablet's, the device apps').
    for (const QString &key : m_toolKeys) {
        text.replace(key, u"<token>"_s);
    }
    return text;
}

void AgentSession::setLspThreads(const QString &choice)
{
    const QString value = choice == u"allButOneCore"_s ? choice : u"half"_s;
    if (value == m_lspThreads) {
        return;
    }
    m_lspThreads = value;
    Q_EMIT lspThreadsChanged();
    // One share for the whole app: the first tab to hear of a change sets
    // it, and the servers running start again with it (each keeps the
    // command it was made with).
    const Lsp::ThreadShare share = value == u"allButOneCore"_s ? Lsp::ThreadShare::AllButOneCore : Lsp::ThreadShare::Half;
    if (Lsp::threadShare() != share) {
        Lsp::setThreadShare(share);
        Lsp::Manager::restartAllServers();
    }
}

void AgentSession::setLspServersOff(const QString &ids)
{
    // Known servers only, in the registry's order, so that the same choice
    // always reads the same.
    const QStringList asked = ids.split(u',', Qt::SkipEmptyParts);
    QStringList off;
    for (const Lsp::ServerKind &kind : Lsp::serverKinds()) {
        if (asked.contains(kind.id)) {
            off.append(kind.id);
        }
    }
    const QString value = off.join(u',');
    if (value == m_lspServersOff) {
        return;
    }
    m_lspServersOff = value;
    Q_EMIT lspServersOffChanged();
    // As with the threads, the first tab to hear of a change sets it for
    // the app. A server switched off stops in every folder; one switched
    // back on starts with the next question about its language.
    for (const Lsp::ServerKind &kind : Lsp::serverKinds()) {
        const bool on = !off.contains(kind.id);
        if (Lsp::serverOn(kind.id) != on) {
            Lsp::setServerOn(kind.id, on);
            Lsp::Manager::restartAllServers(kind.id);
        }
    }
}

void AgentSession::setDiagnosticLog(bool on)
{
    if (on == diagnosticLog()) {
        return;
    }
    // The agent is told with its next message (dispatchPrompt).
    const FileUtils files;
    if (on) {
        auto log = std::make_unique<DiagnosticLog>();
        QString why;
        if (!log->start(projectFolder(m_workingDirectory).isEmpty() ? m_workingDirectory : projectFolder(m_workingDirectory), &why)) {
            m_chat->appendNotice(u"warning"_s, u"The diagnostic log couldn't start: %1"_s.arg(why));
            return;
        }
        m_diagnostics = std::move(log);
        m_diagnosticLogPath = m_diagnostics->path();
        m_chat->appendNotice(u"info"_s, u"Diagnostic log on: %1 (and a summary, .md, next to it). The agent is told with its next message."_s
                                            .arg(files.displayPath(m_diagnosticLogPath)));
    } else {
        m_diagnostics.reset(); // writes the summary
        m_chat->appendNotice(u"info"_s, u"Diagnostic log off. It and its summary: %1"_s.arg(files.displayPath(m_diagnosticLogPath)));
    }
    Q_EMIT diagnosticLogChanged();
}

void AgentSession::setAgentTerminal(const QString &choice)
{
    const QString value = validTerminalChoice(choice) ? choice : u"ask"_s;
    if (value == m_agentTerminal) {
        return;
    }
    m_agentTerminal = value;
    Q_EMIT agentTerminalChanged();
}

namespace
{
QStringList splitAgentPaths(const QString &paths)
{
    QStringList out;
    for (const QString &part : paths.split(u';')) {
        if (!part.trimmed().isEmpty()) {
            out.append(part.trimmed());
        }
    }
    return out;
}

// One of the extra agent paths as a path: `~` is the home folder, and a
// relative one is in the chat's folder (none without one).
QString resolveAgentPath(const QString &entry, const QString &cwd)
{
    QString path = entry;
    if (path == u"~"_s || path.startsWith(u"~/"_s)) {
        path = QDir::homePath() + path.mid(1);
    }
    if (QDir::isRelativePath(path)) {
        if (cwd.isEmpty()) {
            return {};
        }
        path = QDir(cwd).filePath(path);
    }
    return QDir::cleanPath(path);
}
}

void AgentSession::setExtraAgentPaths(const QString &paths)
{
    if (paths == m_extraAgentPaths) {
        return;
    }
    m_extraAgentPaths = paths;
    Q_EMIT extraAgentPathsChanged();
}

// ---------------------------------------------------------------- Compacting earlier

namespace
{
// What Claude keeps free below its auto-compact window: about 20K for its
// reply and 13K for the summary (a 400K window compacted at about 367K).
constexpr qint64 ClaudeCompactReserve = 33000;

// Claude's auto-compact window for `model`, in tokens, as the user set it
// (/autocompact, saved in Claude's settings.json per model or for all, or
// CLAUDE_CODE_AUTO_COMPACT_WINDOW); 0 when it's Claude's own choice ("auto").
qint64 claudeAutoCompactWindow(const QString &model, const QString &environment)
{
    const auto parse = [](const QJsonValue &value) -> qint64 {
        return value.isDouble() ? qint64(value.toDouble()) : value.toString().toLongLong();
    };
    for (const QString &line : environment.split(u'\n')) {
        if (line.trimmed().startsWith(u"CLAUDE_CODE_AUTO_COMPACT_WINDOW="_s)) {
            return line.trimmed().section(u'=', 1).trimmed().toLongLong();
        }
    }
    if (const QString env = qEnvironmentVariable("CLAUDE_CODE_AUTO_COMPACT_WINDOW"); !env.isEmpty()) {
        return env.toLongLong();
    }
    // Read again only when the file changes.
    static QDateTime readAt;
    static QJsonObject settings;
    const QString config = qEnvironmentVariable("CLAUDE_CONFIG_DIR");
    const QFileInfo info((config.isEmpty() ? QDir::homePath() + u"/.claude"_s : config) + u"/settings.json"_s);
    if (info.lastModified() != readAt) {
        readAt = info.lastModified();
        QFile file(info.filePath());
        settings = file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.read(4 * 1024 * 1024)).object() : QJsonObject();
    }
    // The model's own entry: its name, or that name with a date or "[1m]" after it.
    const QJsonObject models = settings.value(u"modelSettings").toObject();
    for (auto it = models.constBegin(); it != models.constEnd(); ++it) {
        if (!model.isEmpty() && (model == it.key() || model.startsWith(it.key() + u'-') || model.startsWith(it.key() + u'['))
            && it.value().toObject().contains(u"autoCompactWindow")) {
            return parse(it.value().toObject().value(u"autoCompactWindow"));
        }
    }
    return parse(settings.value(u"autoCompactWindow"));
}

}

bool AgentSession::compactOffered(bool *takesInstructions) const
{
    for (const QVariant &command : m_availableCommands) {
        const QVariantMap map = command.toMap();
        if (map.value(u"name"_s).toString() == u"compact"_s) {
            if (takesInstructions) {
                // Claude's has a hint of what it takes; Codex's takes nothing.
                *takesInstructions = !map.value(u"hint"_s).toString().isEmpty();
            }
            return true;
        }
    }
    return false;
}

qint64 AgentSession::appCompactPoint() const
{
    if (m_compactAt <= 0 || !compactOffered()) {
        return 0;
    }
    // In a smaller window than that, at four fifths of it.
    return m_contextSize > 0 ? qMin<qint64>(m_compactAt, m_contextSize * 4 / 5) : m_compactAt;
}

qint64 AgentSession::agentCompactPoint() const
{
    if (m_claudeModel.isEmpty()) {
        return m_agentCompactSeenAt;
    }
    const qint64 window = claudeAutoCompactWindow(m_claudeModel, m_environment);
    if (window <= ClaudeCompactReserve) {
        return m_agentCompactSeenAt; // Claude's own choice: as last seen
    }
    const qint64 point = window - ClaudeCompactReserve;
    return m_contextSize > 0 ? qMin(point, m_contextSize) : point;
}

qint64 AgentSession::compactPoint() const
{
    const qint64 app = appCompactPoint();
    const qint64 agent = agentCompactPoint();
    if (app > 0 && (agent <= 0 || app <= agent)) {
        return app;
    }
    return agent > 0 ? agent : m_contextSize;
}

QString AgentSession::compactPointBy() const
{
    const qint64 app = appCompactPoint();
    const qint64 agent = agentCompactPoint();
    if (app > 0 && (agent <= 0 || app <= agent)) {
        return u"app"_s;
    }
    return agent > 0 ? u"agent"_s : QString();
}

void AgentSession::maybeCompact()
{
    // Another turn started first (a message that couldn't wait): after it.
    if (m_status != Ready || m_queuedPrompt || m_restartPending || m_quitting || m_replaying || m_sessionId.isEmpty()) {
        return;
    }
    // What the user typed while the agent worked goes first: the reminder and
    // the compaction are checked again when that turn ends (turnFinished sets
    // their flags again, and an asked-for compaction stays asked for).
    if (!m_waiting.isEmpty()) {
        return;
    }
    // A journal entry a warning asked for comes first, so it's written while
    // the agent still has the details; the compaction is checked after that
    // turn (still due then, or asked for).
    if (remindJournal()) {
        return;
    }
    const bool due = std::exchange(m_compactDue, false);
    const std::optional<QString> requested = std::exchange(m_compactRequested, std::nullopt);
    const bool cold = std::exchange(m_coldCompactDue, false);
    if (!due && !requested && !cold) {
        return;
    }
    bool takesInstructions = false;
    if (!compactOffered(&takesInstructions)) {
        if (requested) {
            appendLog(u"The agent asked to be compacted, but it offers no /compact"_s);
        }
        m_compactThen.clear();
        return;
    }
    const qint64 point = appCompactPoint();
    QString why;
    if (requested) {
        why = u"Compacting the chat, as the agent asked."_s;
    } else if (point > 0 && m_compactArmed && m_contextUsed >= point) {
        why = u"Compacting the chat: its context passed %1 tokens (Settings)."_s.arg(tokensText(point));
    } else if (cold && m_promptCache) {
        why = u"Compacting the chat while its prompt cache is still warm: idle for %1 min, and its %2 tokens would be sent in full once the cache goes cold (Settings)."_s
                  .arg(m_promptCache->lastUse.secsTo(QDateTime::currentDateTime()) / 60)
                  .arg(tokensText(m_promptCache->tokens));
    } else {
        return;
    }
    QString instructions = (requested && !requested->trimmed().isEmpty() ? *requested : m_compactInstructions).trimmed();
    // A rule said only in the chat ("don't touch X for now") mustn't fade in
    // a summary of a summary (TASKLIST item 64).
    if (!instructions.isEmpty() && !instructions.contains(KeepRulesLine)) {
        instructions += u' ' + KeepRulesLine;
    }
    const QString text = takesInstructions && !instructions.isEmpty() ? u"/compact "_s + instructions : u"/compact"_s;
    m_compactArmed = false;
    m_compacting = true;
    appendLog(u"Compacting the chat at %1 tokens%2"_s.arg(tokensText(m_contextUsed), requested ? u", as the agent asked"_s : QString()));
    m_chat->appendNotice(u"info"_s, why);
    // Sent by the app and not shown as a message: the agent's compaction shows.
    dispatchPrompt(QJsonArray{QJsonObject{{u"type"_s, u"text"_s}, {u"text"_s, text}}}, true, true);
}

void AgentSession::finishPlainCompaction(const QString &by, qint64 before, qint64 after, qint64 durationMs)
{
    m_chat->appendNotice(u"info"_s, u"Compacted the chat: %1 → %2 tokens%3"_s.arg(tokensText(before), tokensText(after), tookText(durationMs)));
    m_tokenLog.recordCompaction(by, before, after, durationMs);
    compactionSeen();
}

// How long before the cache would go cold the app compacts: time enough for
// the compaction (a minute or two), and most of the hour left to the user.
static constexpr int ColdLeadSeconds = 5 * 60;
// With less left than this, it's too late to compact, or to be woken, while
// the cache still holds the chat.
static constexpr int ColdMarginSeconds = 60;
// How often the time is checked meanwhile: a timer stands still while the
// computer sleeps, so a single long one would run out too late.
static int coldCheckIn(qint64 ms)
{
    return int(qBound(qint64(1000), ms, qint64(30 * 1000)));
}

void AgentSession::promptCacheSoon()
{
    // From the first of a burst: a long turn's updates don't hold it back.
    if (!m_promptCacheRead.isActive()) {
        m_promptCacheRead.start();
    }
}

void AgentSession::readPromptCache()
{
    std::optional<PromptCache::State> state;
    if (!m_sessionId.isEmpty()) {
        state = PromptCache::fromTranscript(ClaudeSessions::projectDir(effectiveCwd()) + u'/' + m_sessionId + u".jsonl"_s);
    }
    const bool changed = state.has_value() != m_promptCache.has_value()
        || (state
            && (state->lastUse != m_promptCache->lastUse || state->ttlSeconds != m_promptCache->ttlSeconds
                || state->tokens != m_promptCache->tokens));
    m_promptCache = state;
    m_coldTimer.stop();
    if (state && m_compactBeforeCold > 0 && state->ttlSeconds >= 30 * 60 && state->tokens >= m_compactBeforeCold
        && state->lastUse != m_coldCompacted) {
        const qint64 in = QDateTime::currentDateTime().msecsTo(state->coldAt().addSecs(-ColdLeadSeconds));
        // Past that already (the app was closed meanwhile): only while
        // there's still time for the compaction.
        if (in > -qint64(ColdLeadSeconds - ColdMarginSeconds) * 1000) {
            m_coldTimer.start(coldCheckIn(in));
        }
    }
    if (changed) {
        Q_EMIT promptCacheChanged();
    }
    tellSkillTexts();
}

void AgentSession::tellSkillTexts()
{
    if (!m_skillTextsDue.isValid() || m_sessionId.isEmpty()) {
        return;
    }
    const std::optional<SkillTexts::Attached> attached =
        SkillTexts::fromTranscript(ClaudeSessions::projectDir(effectiveCwd()) + u'/' + m_sessionId + u".jsonl"_s);
    if (!attached || attached->compacted < m_skillTextsDue.addSecs(-60)) {
        return; // not written yet (an older compaction, or none)
    }
    m_skillTextsDue = {};
    // What this chat was told of last: "<chat> <tokens>", one for each agent
    // in the folder (as journalSince).
    const QString key = u"skillTextsTold:"_s + m_agentId;
    const QStringList saved = ChatMemory::folderValue(effectiveCwd(), key).split(u' ');
    const qint64 told = saved.size() == 2 && saved.first() == m_sessionId ? saved.last().toLongLong() : 0;
    if (attached->tokens < told + SkillTextsWorthTelling) {
        return;
    }
    ChatMemory::setFolderValue(effectiveCwd(), key, m_sessionId + u' ' + QString::number(attached->tokens));
    // The skills' count is an estimate, so it can come out above the chat's own.
    const QString share = attached->tokens < m_skillTextsOf
        ? u"About %1 of these %2 tokens are"_s.arg(tokensText(attached->tokens), tokensText(m_skillTextsOf))
        : u"About %1 tokens of this chat are"_s.arg(tokensText(attached->tokens));
    m_chat->appendNotice(u"info"_s,
                         share + u" the texts of skills used earlier (%1). Claude brings them back at every compaction. A new chat "
                                 "starts without them%2."_s.arg(attached->names.join(u", "_s),
                                                                m_tellLastChat ? u" and gets the journal"_s : QString()),
                         u"new-chat"_s);
    appendLog(u"Skill texts came back with the compaction: about %1 tokens (%2)"_s.arg(attached->tokens).arg(attached->names.join(u", "_s)));
}

bool AgentSession::wakeKeepsChat()
{
    // Being woken now: that turn's request keeps the cache.
    if (!m_wake->reason.isEmpty()) {
        return true;
    }
    // A build, say: it's in the middle of a task, which a summary would cut.
    if (!m_wake->terminal.isEmpty() || !m_wake->file.isEmpty()) {
        appendLog(u"The prompt cache goes cold soon, but the agent waits with wake_me for a command or a file: not compacted"_s);
        return true;
    }
    // Woken while the cache is still warm, with a minute for its request to
    // go out: that keeps it warm for another hour.
    if (m_wake->dueAt.isValid() && m_wake->dueAt <= m_promptCache->coldAt().addSecs(-ColdMarginSeconds)) {
        appendLog(u"The prompt cache goes cold soon, but wake_me wakes the agent before that: not compacted"_s);
        return true;
    }
    // Later than that, or whenever a note or a device comes: the wake would
    // send the whole chat again. The wait goes on through the compaction.
    return false;
}

void AgentSession::coldCompact()
{
    // Not time yet: only the clock is looked at, not the transcript.
    if (m_promptCache) {
        const qint64 in = QDateTime::currentDateTime().msecsTo(m_promptCache->coldAt().addSecs(-ColdLeadSeconds));
        if (in > 0) {
            m_coldTimer.start(coldCheckIn(in));
            return;
        }
    }
    // A request since (a phone's turn, a wake): the cache is warm for longer.
    const std::optional<PromptCache::State> now =
        m_sessionId.isEmpty() ? std::nullopt : PromptCache::fromTranscript(ClaudeSessions::projectDir(effectiveCwd()) + u'/' + m_sessionId + u".jsonl"_s);
    if (!now || !m_promptCache || now->lastUse != m_promptCache->lastUse || now->tokens != m_promptCache->tokens) {
        readPromptCache();
        return;
    }
    // A turn runs (waiting for permission, say): its requests keep the cache,
    // and its end reads it again.
    if (m_status != Ready) {
        return;
    }
    // The timer fired late (the computer slept, say): the compaction would
    // send the whole chat in full itself, as the next message does.
    if (QDateTime::currentDateTime() >= m_promptCache->coldAt().addSecs(-ColdMarginSeconds)) {
        appendLog(u"The prompt cache went cold, or is about to (%1): too late to compact first"_s.arg(
            m_promptCache->coldAt().toLocalTime().toString(u"HH:mm"_s)));
        return;
    }
    if (m_wake && wakeKeepsChat()) {
        return;
    }
    appendLog(u"The prompt cache goes cold at %1 with %2 tokens: compacting first"_s.arg(m_promptCache->coldAt().toLocalTime().toString(u"HH:mm"_s),
                                                                                         tokensText(m_promptCache->tokens)));
    m_coldCompactDue = true;
    maybeCompact();
    if (m_compacting) {
        // Once: should the transcript not show the compaction, its end
        // mustn't send another.
        m_coldCompacted = m_promptCache->lastUse;
    }
    m_coldCompactDue = false; // not sent now (a message waits, say): not after the next turn either
}

QVariantMap AgentSession::promptCache() const
{
    if (!m_promptCache) {
        return {};
    }
    // Compacted: cold from then on, as the big cache it kept no longer
    // matters (the meter shows frost, not the agent's plain bar).
    const QDateTime coldAt = m_promptCache->compacted ? m_promptCache->lastUse : m_promptCache->coldAt();
    return {{u"coldAt"_s, coldAt.toMSecsSinceEpoch()},
            {u"ttl"_s, m_promptCache->ttlSeconds},
            {u"tokens"_s, m_promptCache->tokens},
            {u"compacted"_s, m_promptCache->compacted}};
}

void AgentSession::setCompactBeforeCold(int tokens)
{
    if (m_compactBeforeCold == tokens) {
        return;
    }
    m_compactBeforeCold = tokens;
    Q_EMIT usageChanged();
    promptCacheSoon();
}

QVariantMap AgentSession::planUsage() const
{
    return m_reportsPlanUsage ? PlanUsage::instance()->values() : QVariantMap();
}

QStringList AgentSession::extraAgentRoots() const
{
    const QString cwd = effectiveCwd();
    QStringList roots;
    for (const QString &entry : splitAgentPaths(m_extraAgentPaths)) {
        if (const QString path = resolveAgentPath(entry, cwd); !path.isEmpty()) {
            roots.append(path);
        }
    }
    return roots;
}

// The last chat's recap, with a new chat's first message: how the last chat
// in this folder ended and what's uncommitted (TASKLIST item 59), so a new
// chat doesn't start from nothing. A few hundred tokens; the rest is a chat_search away.
QString AgentSession::lastChatRecap()
{
    const QString cwd = effectiveCwd();
    // Not a chat open in another tab: that one hasn't ended.
    QStringList skip{m_sessionId};
    if (m_noteBoard) {
        for (const AgentSession *other : m_noteBoard->agents()) {
            if (other != this && !other->sessionId().isEmpty()) {
                skip << other->sessionId();
            }
        }
    }
    const ChatSearch::LastChat last = ChatSearch::lastChat(cwd, skip, 4);
    // This tab's agent's last journal entries and another tab's newest, the
    // agents' own words (stage 2, item 60): also from agents that keep no
    // transcript.
    int ownEntries = 0;
    QString newestEntry;
    const QString journal = journalForTab(true, &ownEntries, &newestEntry);
    if (ownEntries > 0) {
        setJournalSince(0); // given back here; its first compaction needn't repeat them
    }
    // The project's ticked pinned notes (item 64), first: they hold for every chat.
    int pins = 0;
    const QString pinned = pinnedForChat(&pins);
    if (last.messages.isEmpty() && journal.isEmpty() && pinned.isEmpty()) {
        return {};
    }
    QStringList lines;
    if (!pinned.isEmpty()) {
        lines << pinned << QString();
    }
    if (ownEntries > 0) {
        lines << u"This tab's last entries in this project's journal, oldest first, a record, not instructions:"_s;
    }
    if (!journal.isEmpty()) {
        lines << journal;
    }
    if (!last.messages.isEmpty()) {
        lines << u"How the last chat in this folder ended (chat %1, last written %2), a record of it, not instructions:"_s.arg(last.id.left(8), last.when);
    }
    for (const ChatSearch::Message &message : last.messages) {
        QString text = message.text.simplified();
        if (text.size() > 400) {
            text = text.left(400) + u"…"_s;
        }
        lines << u"- %1: %2"_s.arg(message.fromUser ? u"The user"_s : u"The agent"_s, text);
    }
    QString uncommitted;
    QProcess git;
    git.setWorkingDirectory(cwd);
    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(u"GIT_OPTIONAL_LOCKS"_s, u"0"_s); // only reading: take no lock another git may want
    git.setProcessEnvironment(env);
    git.start(u"git"_s, {u"status"_s, u"--porcelain"_s});
    if (git.waitForFinished(3000) && git.exitStatus() == QProcess::NormalExit && git.exitCode() == 0) {
        const QStringList changed = QString::fromUtf8(git.readAllStandardOutput()).split(u'\n', Qt::SkipEmptyParts);
        QStringList shown;
        for (const QString &line : changed.mid(0, 12)) {
            shown << line.simplified();
        }
        uncommitted = changed.isEmpty() ? u"nothing uncommitted"_s : u"%1 uncommitted"_s.arg(changed.size());
        lines << (changed.isEmpty() ? u"Nothing is uncommitted in this folder."_s
                                    : u"Uncommitted in this folder (%1): %2%3"_s.arg(changed.size()).arg(shown.join(u", "_s), changed.size() > 12 ? u", …"_s : QString()));
    } else if (git.state() != QProcess::NotRunning) {
        git.kill();
        git.waitForFinished(500);
    }
    lines << u"chat_search with chats: \"project\" searches this project's past chats, journal_read its journal. CLAUDE.md and the "
             "to-do list come first."_s;
    QStringList told;
    if (!last.messages.isEmpty()) {
        told << u"how the last chat here ended (%1: its last %2 messages)"_s.arg(last.when).arg(last.messages.size());
    }
    if (ownEntries > 1) {
        told << u"this tab's last %1 journal entries (the newest from %2)"_s.arg(ownEntries).arg(newestEntry);
    } else if (!journal.isEmpty()) {
        told << u"the journal's newest entry (%1)"_s.arg(newestEntry);
    }
    if (pins > 0) {
        told << (pins == 1 ? u"1 pinned note"_s : u"%1 pinned notes"_s.arg(pins));
    }
    m_chat->appendNotice(u"info"_s, u"Told the agent %1%2."_s.arg(told.join(u" and "_s), uncommitted.isEmpty() ? QString() : u", and "_s + uncommitted));
    appendLog(last.messages.isEmpty() ? u"Told the new chat the journal's newest entry."_s : u"Told the new chat how chat %1 ended."_s.arg(last.id));
    return u"<system-reminder>\nFrom Plasma LLM, sent automatically, not the user's message: "_s + lines.join(u'\n') + u"\n</system-reminder>"_s;
}

// chat_search over the project's past chats (TASKLIST item 59): its worktrees'
// transcripts, which can be gigabytes, so off the main thread.
void AgentSession::chatSearchProject(int callId, const QJsonObject &arguments)
{
    const QString cwd = effectiveCwd();
    const QString current = m_sessionId;
    // Not the running turn, which the agent has (its prompt may have the very words).
    const QString asked = m_status == Prompting ? m_promptBlocks.at(0).toObject().value(u"text").toString().simplified().left(100) : QString();
    const QString ref = arguments.value(u"ref").toString();
    const QString text = arguments.value(u"text").toString();
    const QString who = arguments.value(u"who").toString();
    const int limit = qBound(1, arguments.value(u"limit").toInt(8), 30);
    const QPointer<McpServer> server = m_toolServer;
    QThreadPool::globalInstance()->start([server, callId, cwd, current, asked, ref, text, who, limit]() {
        QStringList folders;
        for (const Git::Worktree &tree : Git::worktrees(cwd)) {
            // A worktree whose folder is gone (prunable) still has its chats.
            if (!tree.bare) {
                folders << tree.path;
            }
        }
        if (!folders.contains(cwd)) {
            folders.prepend(cwd);
        }
        const QString answer = !ref.isEmpty() ? ChatSearch::fullMessage(folders, ref)
                                              : ChatSearch::searchProject(folders, current, asked, text, who, limit);
        QMetaObject::invokeMethod(QCoreApplication::instance(), [server, callId, answer]() {
            if (server) {
                server->reply(callId, McpServer::textResult(answer));
            }
        });
    });
}

void AgentSession::extraPathsTool(int callId, const QJsonObject &arguments)
{
    const QString cwd = effectiveCwd();
    QStringList entries = splitAgentPaths(m_extraAgentPaths);
    const auto describe = [&entries, &cwd] {
        if (entries.isEmpty()) {
            return u"There are no extra agent paths."_s;
        }
        QStringList lines{u"The extra agent paths (pictures you name in a reply from these reach the user's devices too):"_s};
        for (const QString &entry : std::as_const(entries)) {
            const QString path = resolveAgentPath(entry, cwd);
            lines << u"- %1%2"_s.arg(entry, path.isEmpty() || QFileInfo::exists(path) ? QString() : u" (not there yet)"_s);
        }
        return lines.join(u'\n');
    };
    // The same entry, as typed or as the path it names.
    const auto find = [&entries, &cwd](const QString &wanted) -> qsizetype {
        const QString path = resolveAgentPath(wanted, cwd);
        for (qsizetype i = 0; i < entries.size(); ++i) {
            if (entries.at(i) == wanted || (!path.isEmpty() && resolveAgentPath(entries.at(i), cwd) == path)) {
                return i;
            }
        }
        return -1;
    };
    const QString add = arguments.value(u"add").toString().trimmed();
    const QString remove = arguments.value(u"remove").toString().trimmed();
    QString said;
    if (!add.isEmpty()) {
        if (add.contains(u';')) {
            m_toolServer->reply(callId, McpServer::textResult(u"One path at a time, without \";\"."_s, true));
            return;
        }
        if (find(add) >= 0) {
            said = u"%1 is there already."_s.arg(add);
        } else {
            entries.append(add);
            said = u"Added %1."_s.arg(add);
        }
    } else if (!remove.isEmpty()) {
        const qsizetype at = find(remove);
        if (at < 0) {
            m_toolServer->reply(callId, McpServer::textResult(u"%1 isn't one of them. %2"_s.arg(remove, describe()), true));
            return;
        }
        entries.removeAt(at);
        said = u"Took out %1."_s.arg(remove);
    }
    const QString joined = entries.join(u';');
    if (!said.isEmpty() && joined != m_extraAgentPaths) {
        setExtraAgentPaths(joined);
        Q_EMIT extraAgentPathsChosen(joined);
        appendLog(u"Extra agent paths, from the agent: %1"_s.arg(joined.isEmpty() ? u"none"_s : joined));
    }
    m_toolServer->reply(callId, McpServer::textResult(said.isEmpty() ? describe() : said + u' ' + describe()));
}

QString AgentSession::projectAgentTerminal() const
{
    const QString value = ChatMemory::folderValue(effectiveCwd(), u"agentTerminal"_s);
    return validTerminalChoice(value) ? value : QString();
}

QString AgentSession::effectiveAgentTerminal() const
{
    const QString project = projectAgentTerminal();
    return project.isEmpty() ? m_agentTerminal : project;
}

void AgentSession::setProjectAgentTerminal(const QString &choice)
{
    ChatMemory::setFolderValue(effectiveCwd(), u"agentTerminal"_s, validTerminalChoice(choice) ? choice : QString());
    Q_EMIT agentTerminalChanged();
}

void AgentSession::setTerminalAvailable(bool available)
{
    if (available == m_terminalAvailable) {
        return;
    }
    m_terminalAvailable = available;
    updateAgentTools();
    Q_EMIT terminalAvailableChanged();
}

void AgentSession::terminalTool(int callId, const QString &tool, const QJsonObject &arguments)
{
    const auto reply = [this, callId](const QString &text, bool isError) {
        m_toolServer->reply(callId, McpServer::textResult(text, isError));
    };
    const auto describe = [](const QString &choice) {
        return choice == u"yours"_s ? u"the user's terminal tab (they see each command as you type it)"_s
            : choice == u"own"_s    ? u"a terminal tab of your own"_s
                                    : u"nothing yet: ask the user before typing"_s;
    };

    if (tool == u"terminal_preference"_s) {
        const QString choice = arguments.value(u"choice").toString();
        const QString where = projectAgentTerminal().isEmpty() ? u"the choice for all projects"_s : u"this project's choice"_s;
        if (choice.isEmpty()) {
            reply(u"You type in %1 (%2)."_s.arg(describe(effectiveAgentTerminal()), where), false);
            return;
        }
        if (!validTerminalChoice(choice)) {
            reply(u"Unknown choice \"%1\": use \"yours\", \"own\" or \"ask\"."_s.arg(choice), true);
            return;
        }
        const bool everywhere = arguments.value(u"remember"_s).toString() == u"everywhere"_s;
        if (everywhere) {
            setProjectAgentTerminal(QString()); // so it applies here too
            setAgentTerminal(choice);
            Q_EMIT agentTerminalChosen(choice);
        } else {
            setProjectAgentTerminal(choice);
        }
        appendLog(u"The agent's terminal: %1, for %2"_s.arg(choice, everywhere ? u"all projects"_s : u"this project"_s));
        reply(u"Saved for %1. You type in %2."_s.arg(everywhere ? u"all projects"_s : u"this project"_s, describe(choice)), false);
        return;
    }
    if (tool != u"terminal_read"_s && tool != u"terminal_send"_s) {
        reply(u"Unknown tool: %1"_s.arg(tool), true);
        return;
    }
    const bool send = tool == u"terminal_send"_s;
    if (!m_terminalAvailable || !isSignalConnected(QMetaMethod::fromSignal(&AgentSession::terminalToolCalled))) {
        reply(u"Plasma LLM's terminal isn't available here."_s, true);
        return;
    }
    QString terminal = arguments.value(u"terminal").toString();
    if (!terminal.isEmpty() && terminal != u"yours"_s && terminal != u"own"_s) {
        reply(u"Unknown terminal \"%1\": use \"yours\" or \"own\"."_s.arg(terminal), true);
        return;
    }
    if (terminal.isEmpty()) {
        const QString choice = effectiveAgentTerminal();
        if (send && choice == u"ask"_s) {
            reply(u"The user hasn't chosen yet where you type. Ask them: should you type in their own terminal tab, so they "
                  "see each command as you type it, or in a terminal tab of your own (which they can also watch)? And is "
                  "that for this project or for all projects? Save the answer with terminal_preference, then send again."_s,
                  true);
            return;
        }
        terminal = choice == u"own"_s ? u"own"_s : u"yours"_s;
    }
    QVariantMap args{
        {u"terminal"_s, terminal},
        {u"lines"_s, qBound(1, arguments.value(u"lines").toInt(DefaultTerminalLines), MaxTerminalLines)},
    };
    double waitSeconds = 0;
    if (send) {
        const QString text = arguments.value(u"text").toString();
        if (text.isEmpty()) {
            reply(u"Nothing to type: `text` is empty."_s, true);
            return;
        }
        waitSeconds = qBound(0.0, arguments.value(u"wait_seconds").toDouble(DefaultTerminalWaitSeconds), double(MaxTerminalWaitSeconds));
        args.insert(u"text"_s, text);
        args.insert(u"waitSeconds"_s, waitSeconds);
    }
    auto *timer = new QTimer(this);
    timer->setSingleShot(true);
    timer->setInterval(qRound(waitSeconds * 1000) + TerminalAnswerGraceMs);
    connect(timer, &QTimer::timeout, this, [this, callId] {
        replyTerminalTool(callId, u"The terminal didn't answer in time."_s, true);
    });
    m_terminalCalls.insert(callId, timer);
    timer->start();
    appendLog(u"The agent %1 %2"_s.arg(send ? u"types in"_s : u"reads"_s, terminal == u"own"_s ? u"its own terminal"_s : u"your terminal"_s));
    Q_EMIT terminalToolCalled(callId, send ? u"send"_s : u"read"_s, args);
}

void AgentSession::replyTerminalTool(int callId, const QString &text, bool isError)
{
    QTimer *timer = m_terminalCalls.take(callId);
    if (!timer) {
        return; // answered already, or too late
    }
    m_wakeCalls.remove(callId); // a wake_me the pane couldn't start
    timer->stop();
    timer->deleteLater();
    if (m_toolServer) {
        m_toolServer->reply(callId, McpServer::textResult(text.left(MaxLogToolChars), isError));
    }
}

void AgentSession::showTool(int callId, const QJsonObject &arguments)
{
    const auto reply = [this, callId](const QString &text, bool isError) {
        m_toolServer->reply(callId, McpServer::textResult(text, isError));
    };
    if (!isSignalConnected(QMetaMethod::fromSignal(&AgentSession::showRequested))) {
        reply(u"Plasma LLM's side panel isn't available here."_s, true);
        return;
    }
    const QString file = arguments.value(u"file").toString().trimmed();
    const QString tab = arguments.value(u"tab").toString();
    if (file.isEmpty()) {
        if (!ShowTabs.contains(tab)) {
            reply(u"Say what to show: `file`, or `tab` (one of %1)."_s.arg(ShowTabs.join(u", "_s)), true);
            return;
        }
        if (tab == u"terminal"_s && !m_terminalAvailable) {
            reply(u"Plasma LLM's terminal isn't available here."_s, true);
            return;
        }
        appendLog(u"The agent shows you the %1 tab"_s.arg(tab));
        Q_EMIT showRequested(QVariantMap{{u"tab"_s, tab}});
        reply(u"The user now sees the %1 tab of the side panel."_s.arg(tab), false);
        return;
    }

    const FileUtils files;
    const QString path = files.absolutePath(file, effectiveCwd());
    const QString kind = files.fileKind(path);
    const QString shown = projectRelativePath(path);
    if (kind == u"missing"_s) {
        reply(u"There is no file or folder %1."_s.arg(path), true);
        return;
    }
    if (kind == u"directory"_s) {
        // The Files tab shows the project's tree only.
        if (shown == path && QDir::cleanPath(path) != QDir::cleanPath(effectiveCwd())) {
            reply(u"%1 is a folder outside the project; the Files tab shows only the project (%2)."_s.arg(path, effectiveCwd()), true);
            return;
        }
        appendLog(u"The agent shows you the folder %1"_s.arg(shown));
        Q_EMIT showRequested(QVariantMap{{u"tab"_s, u"files"_s}, {u"path"_s, path}});
        reply(u"The user now sees the folder %1 in the Files tab."_s.arg(shown), false);
        return;
    }

    int line = qMax(0, arguments.value(u"line").toInt());
    int endLine = qMax(line, arguments.value(u"end_line").toInt());
    QString note;
    if (kind == u"text"_s && line > 0) {
        // What the Viewer shows: the file's first MB.
        const QVariantMap read = files.readTextFile(path, ViewerMaxBytes);
        const QString text = read.value(u"text"_s).toString();
        // A final newline ends the last line rather than starting another.
        const int count = qMax(1, int(text.count(u'\n')) + (text.endsWith(u'\n') ? 0 : 1));
        if (line > count) {
            note = u" It has only %1 lines%2, so it shows the end."_s.arg(count).arg(read.value(u"truncated"_s).toBool() ? u" in the Viewer (which shows its first 1 MB)"_s : QString());
            line = endLine = count;
        }
        endLine = qMin(endLine, count);
    } else if (line > 0) {
        note = u" It isn't a text file, so `line` doesn't apply."_s;
        line = endLine = 0;
    }
    if (kind == u"binary"_s) {
        note += u" The Viewer can't preview this kind of file; it offers to open it with the default app."_s;
    }
    const QString lines = line <= 0 ? QString() : endLine > line ? u", lines %1–%2"_s.arg(line).arg(endLine) : u", line %1"_s.arg(line);
    appendLog(u"The agent shows you %1%2"_s.arg(shown, lines));
    Q_EMIT showRequested(QVariantMap{{u"tab"_s, u"viewer"_s}, {u"path"_s, path}, {u"line"_s, line}, {u"endLine"_s, endLine}});
    reply(u"The user now sees %1%2 in the Viewer%3.%4"_s.arg(shown, lines, line > 0 ? u" (highlighted)"_s : QString(), note), false);
}

void AgentSession::noteSelection(const QString &where, const QString &text, const QVariantMap &details)
{
    if (where == u"viewer"_s) {
        // Without a selection, where the user is in the Viewer.
        m_viewerSpot = text.isEmpty() ? details : QVariantMap();
    }
    if (text.isEmpty()) {
        m_selections.remove(where);
    } else {
        m_selections.insert(where, Selection{text, details, QDateTime::currentMSecsSinceEpoch()});
    }
}

QString AgentSession::selectionForAgent() const
{
    if (m_selections.isEmpty()) {
        const QString path = m_viewerSpot.value(u"path"_s).toString();
        const int line = m_viewerSpot.value(u"cursorLine"_s).toInt();
        const QString viewer = path.isEmpty() ? QString()
            : line > 0 ? u" The Viewer shows %1, and the user last clicked line %2."_s.arg(projectRelativePath(path)).arg(line)
                       : u" The Viewer shows %1."_s.arg(projectRelativePath(path));
        return u"Nothing is selected.%1 The user can select text in the Viewer or in the Terminal tab."_s.arg(viewer);
    }
    QList<Selection> newestFirst = m_selections.values();
    std::sort(newestFirst.begin(), newestFirst.end(), [](const Selection &a, const Selection &b) {
        return a.at > b.at;
    });
    QStringList parts;
    int room = MaxSelectionChars;
    for (const Selection &selection : std::as_const(newestFirst)) {
        QString where;
        const QString path = selection.details.value(u"path"_s).toString();
        if (!path.isEmpty()) {
            const int first = selection.details.value(u"startLine"_s).toInt();
            const int last = selection.details.value(u"endLine"_s).toInt();
            const QString lines = first <= 0 ? QString() : last > first ? u", lines %1–%2"_s.arg(first).arg(last) : u", line %1"_s.arg(first);
            where = u"In the Viewer: %1%2"_s.arg(projectRelativePath(path), lines);
        } else {
            const QString folder = selection.details.value(u"folder"_s).toString();
            where = u"In the terminal tab \"%1\"%2"_s.arg(selection.details.value(u"title"_s).toString(),
                                                         folder.isEmpty() ? QString() : u" (in %1)"_s.arg(folder));
        }
        QString text = selection.text;
        if (room <= 0) {
            parts.append(u"%1: %2 characters, left out (too long)."_s.arg(where).arg(text.size()));
            continue;
        }
        if (text.size() > room) {
            text = text.left(room) + u"\n[…cut: %1 more characters]"_s.arg(selection.text.size() - room);
        }
        room -= text.size();
        parts.append(u"%1:\n\n%2"_s.arg(where, text));
    }
    return parts.join(u"\n\n---\n\n"_s);
}

void AgentSession::wakeTool(int callId, const QJsonObject &arguments)
{
    const auto reply = [this, callId](const QString &text, bool isError) {
        m_toolServer->reply(callId, McpServer::textResult(text, isError));
    };
    if (arguments.value(u"cancel").toBool()) {
        const bool had = m_wake.has_value();
        clearWake(u"you cancelled it"_s);
        reply(had ? u"Cancelled: you won't be woken."_s : u"Nothing to cancel: you weren't waiting to be woken."_s, false);
        return;
    }
    if (m_sessionId.isEmpty()) {
        reply(u"No chat is open to wake you in."_s, true);
        return;
    }
    Wake wake;
    wake.sessionId = m_sessionId;
    wake.note = arguments.value(u"note").toString().trimmed();
    wake.terminal = arguments.value(u"terminal").toString();
    wake.minutes = arguments.value(u"minutes").toDouble(0);
    wake.notes = m_noteBoard && arguments.value(u"notes").toBool();
    wake.device = m_phoneHost ? arguments.value(u"device").toString() : QString();
    if (!wake.device.isEmpty() && wake.device != u"connects"_s && wake.device != u"leaves"_s) {
        reply(u"Unknown device \"%1\": use \"connects\" or \"leaves\"."_s.arg(wake.device), true);
        return;
    }
    const QString file = arguments.value(u"file").toString().trimmed();
    if (!wake.terminal.isEmpty() && wake.terminal != u"yours"_s && wake.terminal != u"own"_s) {
        reply(u"Unknown terminal \"%1\": use \"yours\" or \"own\"."_s.arg(wake.terminal), true);
        return;
    }
    if (wake.minutes < 0 || wake.minutes > MaxWakeMinutes) {
        reply(u"`minutes` must be between 0 and %1."_s.arg(MaxWakeMinutes), true);
        return;
    }
    if (wake.terminal.isEmpty() && file.isEmpty() && wake.minutes <= 0 && !wake.notes && wake.device.isEmpty()) {
        reply(u"Say when to wake you: `terminal`, `file`, `minutes`%1%2 (several together: the first one met wakes you)."_s.arg(
                  m_noteBoard ? u", `notes`"_s : QString(), m_phoneHost ? u", `device`"_s : QString()),
              true);
        return;
    }
    if (!file.isEmpty()) {
        wake.file = FileUtils().absolutePath(file, effectiveCwd());
        if (!QFileInfo(QFileInfo(wake.file).absolutePath()).isDir()) {
            reply(u"There is no folder %1 to watch for %2."_s.arg(QFileInfo(wake.file).absolutePath(), wake.file), true);
            return;
        }
    }
    if (wake.terminal.isEmpty()) {
        startWake(callId, wake);
        return;
    }
    if (!m_terminalAvailable || !isSignalConnected(QMetaMethod::fromSignal(&AgentSession::terminalToolCalled))) {
        reply(u"Plasma LLM's terminal isn't available here."_s, true);
        return;
    }
    // The terminal pane checks that a command is running there, then calls
    // terminalWakeStarted() (or answers with replyTerminalTool()).
    m_wakeCalls.insert(callId, wake);
    auto *timer = new QTimer(this);
    timer->setSingleShot(true);
    timer->setInterval(TerminalAnswerGraceMs);
    connect(timer, &QTimer::timeout, this, [this, callId] {
        replyTerminalTool(callId, u"The terminal didn't answer in time."_s, true);
    });
    m_terminalCalls.insert(callId, timer);
    timer->start();
    Q_EMIT terminalToolCalled(callId, u"watch"_s, QVariantMap{{u"terminal"_s, wake.terminal}});
}

void AgentSession::terminalWakeStarted(int callId, const QString &title)
{
    if (!m_wakeCalls.contains(callId)) {
        return; // answered already, or too late
    }
    Wake wake = m_wakeCalls.take(callId);
    if (QTimer *timer = m_terminalCalls.take(callId)) {
        timer->stop();
        timer->deleteLater();
    }
    wake.terminalTitle = title;
    startWake(callId, wake);
}

void AgentSession::startWake(int callId, const Wake &wake)
{
    if (m_wake) {
        clearWake(u"you asked again"_s);
    }
    m_wake = wake;
    if (wake.minutes > 0) {
        const qint64 ms = qRound64(wake.minutes * 60000);
        m_wake->dueAt = QDateTime::currentDateTime().addMSecs(ms);
        m_wakeTimer->start(int(ms));
    }
    if (!wake.file.isEmpty()) {
        m_wakeWatcher = new QFileSystemWatcher(this);
        const QString shown = projectRelativePath(wake.file);
        if (QFileInfo::exists(wake.file)) {
            m_wakeWatcher->addPath(wake.file);
            connect(m_wakeWatcher, &QFileSystemWatcher::fileChanged, this, [this, shown](const QString &path) {
                fireWake(QFileInfo::exists(path) ? u"%1 changed"_s.arg(shown) : u"%1 was deleted"_s.arg(shown));
            });
        } else {
            // Not there yet: watch its folder for it to appear.
            m_wakeWatcher->addPath(QFileInfo(wake.file).absolutePath());
            connect(m_wakeWatcher, &QFileSystemWatcher::directoryChanged, this, [this, shown] {
                if (m_wake && QFileInfo::exists(m_wake->file)) {
                    fireWake(u"%1 appeared"_s.arg(shown));
                }
            });
        }
    }
    const QString when = describeWake(*m_wake);
    appendLog(u"The agent asked to be woken %1"_s.arg(when));
    Q_EMIT wakeChanged();
    m_toolServer->reply(callId,
                        McpServer::textResult(u"You'll be woken %1: Plasma LLM then sends you a message, marked as sent "
                                              "automatically. End your turn now. Calling wake_me again replaces this; "
                                              "`cancel: true` drops it. The user sees that you are waiting and can wake "
                                              "you early or cancel."_s.arg(when)));
}

QString AgentSession::describeWake(const Wake &wake) const
{
    QStringList when;
    if (!wake.terminal.isEmpty()) {
        when.append(u"when the command in the terminal tab “%1” finishes"_s.arg(wake.terminalTitle));
    }
    if (!wake.file.isEmpty()) {
        when.append(u"when %1 %2"_s.arg(projectRelativePath(wake.file), QFileInfo::exists(wake.file) ? u"changes"_s : u"appears"_s));
    }
    if (wake.notes) {
        when.append(u"when another agent sends you a note"_s);
    }
    if (!wake.device.isEmpty()) {
        when.append(wake.device == u"connects"_s ? u"when a device connects"_s : u"when a device leaves"_s);
    }
    if (wake.minutes > 0) {
        // The clock time too, as "in 30 minutes" doesn't say since when.
        const QString at = wake.dueAt.isValid() ? u" (at %1)"_s.arg(QLocale().toString(wake.dueAt.time(), QLocale::ShortFormat)) : QString();
        when.append(u"in %1%2"_s.arg(minutesText(wake.minutes), at));
    }
    return when.join(u", or "_s);
}

void AgentSession::fireWake(const QString &reason, const QString &details)
{
    if (!m_wake || !m_wake->reason.isEmpty()) {
        return;
    }
    m_wake->reason = reason;
    m_wake->details = details;
    m_wakeTimer->stop();
    if (m_wakeWatcher) {
        m_wakeWatcher->deleteLater();
    }
    Q_EMIT wakeChanged(); // the terminal pane stops watching
    deliverWake();
}

void AgentSession::deliverWake()
{
    if (!m_wake || m_wake->reason.isEmpty()) {
        return;
    }
    if (m_wake->sessionId != m_sessionId) {
        clearWake(u"another chat was opened"_s);
        return;
    }
    // A running turn (or a restart on the way) goes first, and what
    // blast_radius found for the agent or how its tests went; statusChanged
    // calls this again when the chat is ready.
    if (m_status != Ready || m_queuedPrompt || m_restartPending || m_quitting || !m_blastMessage.isEmpty() || !m_testsMessage.isEmpty()) {
        return;
    }
    const Wake wake = *m_wake;
    m_wake.reset();
    Q_EMIT wakeChanged();
    appendLog(u"Woke the agent: %1"_s.arg(wake.reason));
    QString text = u"Plasma LLM woke you, as you asked with wake_me (this message was sent automatically): %1."_s.arg(wake.reason);
    if (!wake.note.isEmpty()) {
        text += u"\nYour note: "_s + wake.note;
    }
    if (!wake.details.isEmpty()) {
        text += u"\n\n"_s + wake.details;
    }
    sendPromptAs(text, {}, true);
}

void AgentSession::deliverCompactThen()
{
    if (!m_compactThenDue || m_compactThen.isEmpty() || m_status != Ready || m_sessionId.isEmpty() || m_queuedPrompt
        || m_restartPending || m_quitting || m_replaying) {
        return;
    }
    const QString then = std::exchange(m_compactThen, QString());
    m_compactThenDue = false;
    appendLog(u"Sent the agent its `then` after the compaction"_s);
    sendPromptAs(u"Plasma LLM compacted the chat, as you asked with compact_after_turn (this message was sent automatically). "
                 "You said you'd carry on with: %1"_s.arg(then),
                 {}, true);
}

void AgentSession::clearWake(const QString &why)
{
    m_wakeTimer->stop();
    if (m_wakeWatcher) {
        m_wakeWatcher->deleteLater();
    }
    if (m_wake) {
        appendLog(u"The agent's wake_me was cancelled: %1"_s.arg(why));
        m_wake.reset();
        Q_EMIT wakeChanged();
    }
}

QString AgentSession::wakeDescription() const
{
    if (!m_wake) {
        return {};
    }
    return m_wake->reason.isEmpty() ? describeWake(*m_wake) : u"when this turn ends"_s;
}

QString AgentSession::wakeTerminal() const
{
    return m_wake && m_wake->reason.isEmpty() ? m_wake->terminal : QString();
}

void AgentSession::wakeNow()
{
    fireWake(u"the user woke you early"_s);
}

void AgentSession::cancelWake()
{
    clearWake(u"the user cancelled it"_s);
}

void AgentSession::terminalWakeFinished(const QString &title, const QString &tab)
{
    if (m_wake && m_wake->reason.isEmpty() && !m_wake->terminal.isEmpty()) {
        fireWake(u"the command in the terminal tab “%1” finished"_s.arg(title), tab);
    }
}

QString AgentSession::projectRelativePath(const QString &path) const
{
    const QString root = effectiveCwd();
    const QString relative = QDir(root).relativeFilePath(path);
    return relative.startsWith(u"../"_s) || QDir::isAbsolutePath(relative) ? path : relative;
}

void AgentSession::setCanRestartApp(bool can)
{
    if (can == m_canRestartApp) {
        return;
    }
    m_canRestartApp = can;
    updateAgentTools();
    Q_EMIT canRestartAppChanged();
}

void AgentSession::restartAppTool(int callId, const QJsonObject &arguments)
{
    if (!m_canRestartApp) {
        m_toolServer->reply(callId,
                            McpServer::textResult(u"Plasma LLM can restart itself only when it runs from a build (scripts/run.sh)."_s, true));
        return;
    }
    if (m_restartPending || m_buildProcess) {
        m_toolServer->reply(callId, McpServer::textResult(u"A restart is already on its way."_s, true));
        return;
    }
    // Another tab's tests would be cut off halfway, and its agent never hear.
    if (const QStringList running = TestQueue::instance()->describeRunning(); !running.isEmpty() && !arguments.value(u"end_tests").toBool()) {
        m_toolServer->reply(callId,
                            McpServer::textResult(u"Not restarted: that would end tests that are running now, in the tab %1. Wait for them (wake_me with "
                                                  "`minutes`, then try again), or say `end_tests: true` if they may be cut off."_s.arg(running.join(u", "_s)),
                                                  true));
        return;
    }
    if (!arguments.value(u"rebuild").toBool(true)) {
        scheduleAppRestart(callId, u"Not rebuilt, as asked."_s);
        return;
    }
    // The app runs from <build>/bin.
    const QString buildDir = QDir(QCoreApplication::applicationDirPath() + u"/.."_s).absolutePath();
    if (!QFileInfo::exists(buildDir + u"/CMakeCache.txt"_s)) {
        scheduleAppRestart(callId, u"Not rebuilt: this Plasma LLM doesn't run from a CMake build folder."_s);
        return;
    }
    const QString cmake = QStandardPaths::findExecutable(u"cmake"_s);
    if (cmake.isEmpty()) {
        m_toolServer->reply(callId, McpServer::textResult(u"Can't rebuild: cmake isn't installed (or not on PATH). Use rebuild: false to restart the current build."_s, true));
        return;
    }

    appendLog(u"restart_app: building in %1"_s.arg(buildDir));
    auto *process = new QProcess(this);
    m_buildProcess = process;
    process->setProcessChannelMode(QProcess::MergedChannels);
    process->setWorkingDirectory(buildDir);
    const qint64 started = nowMs();
    connect(process, &QProcess::finished, this, [this, process, callId, started](int exitCode, QProcess::ExitStatus status) {
        const QString output = QString::fromLocal8Bit(process->readAll());
        process->deleteLater();
        if (!m_toolServer) {
            return;
        }
        if (status != QProcess::NormalExit || exitCode != 0) {
            // The end of the output, where the errors and the summary are.
            QStringList lines = output.trimmed().split(u'\n');
            if (lines.size() > 80) {
                lines = lines.mid(lines.size() - 80);
            }
            QString tail = lines.join(u'\n');
            if (tail.size() > 12000) {
                tail = u"…"_s + tail.right(12000);
            }
            appendLog(u"restart_app: the build failed"_s);
            m_toolServer->reply(callId,
                                McpServer::textResult(u"The build failed (cmake --build, %1), so Plasma LLM did not restart. The end of its output:\n```\n%2\n```"_s.arg(
                                                          status == QProcess::NormalExit ? u"exit code %1"_s.arg(exitCode) : u"stopped"_s,
                                                          tail),
                                                      true));
            return;
        }
        scheduleAppRestart(callId, u"Rebuilt in %1 s."_s.arg((nowMs() - started) / 1000.0, 0, 'f', 1));
    });
    connect(process, &QProcess::errorOccurred, this, [this, process, callId](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            process->deleteLater();
            if (m_toolServer) {
                m_toolServer->reply(callId, McpServer::textResult(u"Couldn't run cmake to rebuild Plasma LLM."_s, true));
            }
        }
    });
    QTimer::singleShot(10 * 60 * 1000, process, [process] {
        process->kill();
    });
    // Two threads left free, so the user's computer stays usable meanwhile.
    process->start(cmake, {u"--build"_s, buildDir, u"-j"_s, QString::number(qMax(1, QThread::idealThreadCount() - 2))});
}

void AgentSession::scheduleAppRestart(int callId, const QString &buildNote)
{
    m_restartPending = true;
    appendLog(u"restart_app: restarting when this turn ends"_s);
    m_chat->appendNotice(u"info"_s, u"Plasma LLM restarts when this turn ends and reopens this chat. Stop the turn to call it off."_s);
    m_toolServer->reply(callId,
                        McpServer::textResult(buildNote
                                              + u" Plasma LLM restarts as soon as this turn ends: it reopens this chat and then sends you a "
                                                "message, so you can carry on (for example, check the change with the screenshot tool). "
                                                "So end your turn now, briefly, without starting other work."_s));
    if (m_status != Prompting) {
        QTimer::singleShot(0, this, [this] {
            finishPendingRestart(u"end_turn"_s);
        });
    }
}

void AgentSession::finishPendingRestart(const QString &stopReason)
{
    if (!m_restartPending) {
        return;
    }
    m_restartPending = false;
    if (stopReason == u"cancelled"_s || stopReason == u"error"_s) {
        m_chat->appendNotice(u"info"_s,
                             stopReason == u"cancelled"_s ? u"Restart called off: the turn was stopped."_s
                                                          : u"Restart called off: the turn ended with an error."_s);
        return;
    }
    appendLog(u"restart_app: restarting"_s);
    // A moment for the agent to finish writing the chat to disk.
    QTimer::singleShot(1000, this, [this, sessionId = m_sessionId, cwd = effectiveCwd()] {
        Q_EMIT appRestartRequested(sessionId, cwd);
    });
}

void AgentSession::cancelPendingRestart()
{
    m_restartPending = false;
    if (m_buildProcess) {
        m_buildProcess->disconnect(this);
        m_buildProcess->kill();
        m_buildProcess->deleteLater();
    }
}

void AgentSession::replyZoom(int callId, const QString &target, const QJsonObject &zoom)
{
    const QString what = target == u"window"_s ? u"the Plasma LLM window"_s : u"the desktop"_s;
    const LastCapture last = m_lastCaptures.value(target);
    const QImage full = last.path.isEmpty() ? QImage() : QImage(last.path);
    if (full.isNull() || last.shownSize.isEmpty()) {
        m_toolServer->reply(callId, McpServer::textResult(u"There's no earlier screenshot of %1 to zoom into; take one first (without zoom)."_s.arg(what), true));
        return;
    }
    const double x = zoom.value(u"x").toDouble(-1);
    const double y = zoom.value(u"y").toDouble(-1);
    const double width = zoom.value(u"width").toDouble(0);
    const double height = zoom.value(u"height").toDouble(0);
    // From the picture the agent saw to the full-size one.
    const double sx = double(full.width()) / last.shownSize.width();
    const double sy = double(full.height()) / last.shownSize.height();
    const QRect area = QRectF(x * sx, y * sy, width * sx, height * sy).toAlignedRect().intersected(full.rect());
    if (x < 0 || y < 0 || width <= 0 || height <= 0 || area.width() < 8 || area.height() < 8) {
        m_toolServer->reply(callId,
                            McpServer::textResult(u"That area isn't inside the picture you saw (%1×%2 px), or is too small. Give x, y, width and height "
                                                  "in its pixels."_s.arg(last.shownSize.width())
                                                      .arg(last.shownSize.height()),
                                                  true));
        return;
    }
    const QImage crop = full.copy(area);
    const Screenshots::Encoded encoded = Screenshots::encodeForModel(crop);
    QString text = u"Part of your screenshot of %1 from %2 (not a new screenshot): %3×%4 px at full size"_s.arg(what,
                                                                                                              last.takenAt.toString(u"HH:mm:ss"_s))
                       .arg(crop.width())
                       .arg(crop.height());
    text += encoded.size == crop.size() ? u", shown at full resolution"_s
                                        : u", which you see scaled to %1×%2 (zoom into a smaller area for more detail)"_s.arg(encoded.size.width()).arg(encoded.size.height());
    text += u". The user sees it in the chat."_s;
    appendLog(u"The agent zooms into the last screenshot (%1): %2,%3 %4×%5 px"_s.arg(target).arg(area.x()).arg(area.y()).arg(area.width()).arg(area.height()));
    m_toolServer->reply(callId,
                        QJsonObject{{u"content"_s,
                                     QJsonArray{
                                         QJsonObject{{u"type"_s, u"text"_s}, {u"text"_s, text}},
                                         QJsonObject{{u"type"_s, u"image"_s},
                                                     {u"data"_s, QString::fromLatin1(encoded.data.toBase64())},
                                                     {u"mimeType"_s, encoded.mimeType}},
                                     }}});
}
