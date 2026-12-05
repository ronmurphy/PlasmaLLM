#include "diagnosticlog.h"

#include "appstatus.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace
{
// Longer strings (a screenshot, a whole file read) are cut to their start.
constexpr int MaxString = 16 * 1024;
constexpr int KeptOfCut = 4000;
// A log stops growing at this size, saying so.
constexpr qint64 MaxBytes = 512LL * 1024 * 1024;
constexpr int MaxServerNotes = 60;

QString cutString(const QString &text, int *cut)
{
    if (text.size() <= MaxString) {
        return text;
    }
    if (cut) {
        ++*cut;
    }
    return text.left(KeptOfCut) + u" … [cut: %1 characters in all]"_s.arg(text.size());
}

QJsonValue cutValue(const QJsonValue &value, int *cut)
{
    if (value.isString()) {
        return cutString(value.toString(), cut);
    }
    if (value.isArray()) {
        QJsonArray out;
        for (const QJsonValue &item : value.toArray()) {
            out.append(cutValue(item, cut));
        }
        return out;
    }
    if (value.isObject()) {
        QJsonObject out;
        const QJsonObject object = value.toObject();
        for (auto it = object.begin(); it != object.end(); ++it) {
            out.insert(it.key(), cutValue(it.value(), cut));
        }
        return out;
    }
    return value;
}

// A JSON-RPC id, as a key.
QString idKey(const QJsonValue &id)
{
    return id.isString() ? u"s:"_s + id.toString() : u"n:"_s + QString::number(id.toInteger());
}

// A tool call's name: Claude Code's own name for it, another agent's, or
// its kind (read, edit, execute) as the last resort.
QString toolName(const QJsonObject &toolCall)
{
    QString name = toolCall.value(u"_meta").toObject().value(u"claudeCode").toObject().value(u"toolName").toString();
    if (name.isEmpty()) {
        name = toolCall.value(u"name").toString();
    }
    if (name.isEmpty()) {
        name = toolCall.value(u"kind").toString();
    }
    if (name.isEmpty()) {
        name = toolCall.value(u"title").toString().section(u' ', 0, 0);
    }
    return name.isEmpty() ? u"(unnamed)"_s : name;
}

// The parts of a command line, split at ;, &, | and line ends outside
// quotes, without the text of its here-documents (a script fed to python3
// isn't commands).
QStringList commandParts(const QString &command)
{
    static const QRegularExpression hereDocument(u"(?<!<)<<-?\\s*(['\"]?)([A-Za-z_][A-Za-z0-9_]*)\\1"_s);
    QStringList parts;
    QString current;
    QChar quote;
    QString hereEnd;
    for (const QString &line : command.split(u'\n')) {
        if (!hereEnd.isEmpty()) {
            if (line.trimmed() == hereEnd) {
                hereEnd.clear();
            }
            continue;
        }
        for (qsizetype i = 0; i < line.size(); ++i) {
            const QChar c = line.at(i);
            if (!quote.isNull()) {
                if (c == quote) {
                    quote = QChar();
                } else if (c == u'\\' && quote == u'"') {
                    current += c;
                    if (++i < line.size()) {
                        current += line.at(i);
                    }
                    continue;
                }
                current += c;
            } else if (c == u'\'' || c == u'"') {
                quote = c;
                current += c;
            } else if (c == u'\\') {
                current += c;
                if (++i < line.size()) {
                    current += line.at(i);
                }
            } else if (c == u'#' && (current.isEmpty() || current.back().isSpace())) {
                break; // a comment, to the line's end
            } else if (c == u'&' && (current.endsWith(u'>') || current.endsWith(u'<') || line.mid(i + 1, 1) == u">"_s)) {
                current += c; // 2>&1, &>file: a redirection
            } else if (c == u'$' && line.mid(i + 1, 1) == u"("_s && line.mid(i + 2, 1) != u"("_s) {
                parts.append(current); // n=$(grep …: the command inside is a part of its own
                current.clear();
                ++i;
            } else if (c == u';' || c == u'&' || c == u'|') {
                if (const auto here = hereDocument.match(current); here.hasMatch() && hereEnd.isEmpty()) {
                    hereEnd = here.captured(2);
                }
                parts.append(current);
                current.clear();
            } else {
                current += c;
            }
        }
        if (quote.isNull() && current.endsWith(u'\\')) {
            current.back() = u' '; // a line continued on the next
        } else if (quote.isNull()) {
            if (const auto here = hereDocument.match(current); here.hasMatch() && hereEnd.isEmpty()) {
                hereEnd = here.captured(2);
            }
            parts.append(current);
            current.clear();
        } else {
            current += u'\n';
        }
    }
    parts.append(current);
    parts.removeIf([](const QString &part) {
        return part.trimmed().isEmpty();
    });
    return parts;
}

// The programs a command line runs: the first word of each part, past any
// VAR=value and the shell's own words (if, then, do, time, …). cd isn't
// counted: nearly every command starts with one.
QStringList programs(const QString &command)
{
    static const QRegularExpression assignment(u"^[A-Za-z_][A-Za-z0-9_]*="_s);
    static const QSet<QString> prefixes{u"if"_s, u"then"_s, u"else"_s, u"elif"_s, u"do"_s, u"while"_s, u"until"_s, u"time"_s, u"!"_s,
                                        u"{"_s, u"("_s, u"exec"_s, u"command"_s, u"nohup"_s};
    static const QSet<QString> notPrograms{u"cd"_s, u"for"_s, u"case"_s, u"done"_s, u"fi"_s, u"esac"_s, u"}"_s, u")"_s, u"in"_s,
                                           u"export"_s, u"set"_s, u"local"_s, u"true"_s, u"false"_s, u"return"_s, u"exit"_s};
    QStringList out;
    for (const QString &part : commandParts(command)) {
        for (QString word : part.split(QRegularExpression(u"\\s+"_s), Qt::SkipEmptyParts)) {
            while (word.size() > 1 && (word.startsWith(u'(') || word.startsWith(u'{'))) {
                word.remove(0, 1); // (cd x → cd
            }
            while (word.size() > 1 && word.endsWith(u')')) {
                word.chop(1); // $(pwd) → pwd
            }
            if (prefixes.contains(word) || assignment.match(word).hasMatch()) {
                continue;
            }
            if (notPrograms.contains(word)) {
                break;
            }
            const QString program = QFileInfo(word).fileName(); // /usr/bin/grep → grep
            static const QRegularExpression name(u"^[A-Za-z0-9_.+-]+$"_s);
            if (name.match(program).hasMatch()) {
                out.append(program);
            }
            break;
        }
    }
    return out;
}

// How go_to_definition, find_references or find_implementations was
// answered, as the summary counts it.
QString lspAnswer(const QString &text, bool error)
{
    const QString first = text.section(u'\n', 0, 0).trimmed();
    if (error) {
        return u"An error: "_s + first.left(100);
    }
    static const QRegularExpression place(u"^\\S+:\\d+:\\d+"_s);
    static const QRegularExpression references(u"^\\d+ (?:references?|implementations?) in "_s);
    if (place.match(first).hasMatch() || references.match(first).hasMatch()) {
        return u"Answered by the language server"_s;
    }
    if (first.contains(u"found no definition there"_s) || first.contains(u"found no references there"_s)
        || first.contains(u"found nothing implementing it there"_s)) {
        return u"The language server found nothing there"_s;
    }
    return first.left(120);
}

QString duration(qint64 ms)
{
    if (ms < 0) {
        return u"?"_s;
    }
    if (ms < 10000) {
        return QLocale::c().toString(ms / 1000.0, 'f', 1) + u" s"_s;
    }
    const qint64 s = ms / 1000;
    if (s < 60) {
        return u"%1 s"_s.arg(s);
    }
    if (s < 3600) {
        return u"%1 min %2 s"_s.arg(s / 60).arg(s % 60, 2, 10, QChar(u'0'));
    }
    return u"%1 h %2 min"_s.arg(s / 3600).arg((s % 3600) / 60, 2, 10, QChar(u'0'));
}

qint64 median(QList<qint64> values)
{
    if (values.isEmpty()) {
        return -1;
    }
    std::sort(values.begin(), values.end());
    return values.at(values.size() / 2);
}

qint64 longest(const QList<qint64> &values)
{
    return values.isEmpty() ? -1 : *std::max_element(values.begin(), values.end());
}

// "a 3, b 2" from counts, the most first.
QString counted(const QMap<QString, int> &counts, int most = 1000)
{
    QList<std::pair<QString, int>> sorted;
    for (auto it = counts.begin(); it != counts.end(); ++it) {
        sorted.append({it.key(), it.value()});
    }
    std::stable_sort(sorted.begin(), sorted.end(), [](const auto &a, const auto &b) {
        return a.second > b.second;
    });
    QStringList out;
    for (const auto &[name, count] : sorted.mid(0, most)) {
        out.append(u"%1 %2"_s.arg(name).arg(count));
    }
    if (sorted.size() > most) {
        out.append(u"and %1 more"_s.arg(sorted.size() - most));
    }
    return out.join(u", "_s);
}
}

DiagnosticLog::~DiagnosticLog()
{
    finish();
}

QString DiagnosticLog::folder()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + u"/plasmallm/diagnostics"_s;
}

bool DiagnosticLog::start(const QString &projectFolder, QString *error)
{
    finish();
    QString project = QFileInfo(QDir::cleanPath(projectFolder)).fileName();
    static const QRegularExpression unsafe(u"[^A-Za-z0-9._ -]"_s);
    project.replace(unsafe, u"_"_s);
    if (project.isEmpty() || project.startsWith(u'.')) {
        project = u"chat"_s;
    }
    const QDir dir(folder() + u'/' + project);
    if (!dir.mkpath(u"."_s)) {
        if (error) {
            *error = u"couldn't make the folder %1"_s.arg(dir.path());
        }
        return false;
    }
    const QString stamp = QDateTime::currentDateTime().toString(u"yyyy-MM-dd_HH-mm-ss"_s);
    QString base = dir.filePath(stamp);
    for (int n = 2; QFileInfo::exists(base + u".jsonl"_s); ++n) {
        base = dir.filePath(u"%1_%2"_s.arg(stamp).arg(n));
    }
    // Nothing of a log before.
    m_bytes = 0;
    m_lines = 0;
    m_cut = 0;
    m_full = false;
    m_sessions.clear();
    m_nextTurnBy.clear();
    m_prompts.clear();
    m_loads.clear();
    m_turns.clear();
    m_toolCalls.clear();
    m_agentTools.clear();
    m_appCalls.clear();
    m_appTools.clear();
    m_lspAnswers.clear();
    m_commands.clear();
    m_commandCalls.clear();
    m_commandLines = 0;
    m_permissions.clear();
    m_permissionWaits.clear();
    m_permissionAnswers.clear();
    m_serverNotes.clear();
    m_stderrLines = 0;
    m_lastStderr.clear();
    m_contextUsed = m_contextMost = m_contextSize = 0;
    m_cost = 0;
    m_firstCost = -1;
    m_costCurrency.clear();
    m_file.setFileName(base + u".jsonl"_s);
    if (!m_file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        if (error) {
            *error = m_file.errorString();
        }
        return false;
    }
    m_summaryPath = base + u".md"_s;
    m_project = project;
    m_started = QDateTime::currentDateTime();
    m_clock.start();
    write(QJsonObject{{u"type"_s, u"start"_s}, {u"project"_s, projectFolder}});
    writeSummary();
    return true;
}

void DiagnosticLog::finish()
{
    if (!m_file.isOpen()) {
        return;
    }
    write(QJsonObject{{u"type"_s, u"end"_s}});
    m_file.close();
    writeSummary(); // which then says it ended
}

void DiagnosticLog::write(const QJsonObject &entry)
{
    if (!m_file.isOpen() || m_full) {
        return;
    }
    QJsonObject line = entry;
    line.insert(u"t"_s, QDateTime::currentDateTime().toString(Qt::ISODateWithMs));
    QByteArray bytes = QJsonDocument(line).toJson(QJsonDocument::Compact) + '\n';
    if (m_bytes + bytes.size() > MaxBytes) {
        m_full = true;
        bytes = QJsonDocument(QJsonObject{{u"t"_s, line.value(u"t"_s)}, {u"type"_s, u"full"_s}}).toJson(QJsonDocument::Compact) + '\n';
    }
    m_file.write(bytes);
    m_file.flush(); // whole lines, should the app stop
    m_bytes += bytes.size();
    ++m_lines;
}

void DiagnosticLog::traffic(bool outgoing, const QString &line)
{
    if (!m_file.isOpen()) {
        return;
    }
    const QString type = outgoing ? u"acp-out"_s : u"acp-in"_s;
    const QJsonDocument doc = QJsonDocument::fromJson(line.toUtf8());
    if (!doc.isObject()) {
        write(QJsonObject{{u"type"_s, type}, {u"text"_s, cutString(line, &m_cut)}});
        return;
    }
    const QJsonObject message = doc.object();
    write(QJsonObject{{u"type"_s, type}, {u"msg"_s, cutValue(message, &m_cut)}});
    if (outgoing) {
        this->outgoing(message);
    } else {
        incoming(message);
    }
}

void DiagnosticLog::outgoing(const QJsonObject &message)
{
    const QString method = message.value(u"method"_s).toString();
    if (method == u"session/prompt"_s && message.contains(u"id"_s)) {
        m_prompts.insert(idKey(message.value(u"id"_s)), Open{m_nextTurnBy.isEmpty() ? u"person"_s : m_nextTurnBy, now()});
        m_nextTurnBy.clear();
        return;
    }
    if ((method == u"session/load"_s || method == u"session/resume"_s) && message.contains(u"id"_s)) {
        m_loads.insert(idKey(message.value(u"id"_s)));
        return;
    }
    if (method.isEmpty() && message.contains(u"id"_s)) {
        // The app's answer to the agent's request: a permission's?
        const auto it = m_permissions.constFind(idKey(message.value(u"id"_s)));
        if (it == m_permissions.cend()) {
            return;
        }
        m_permissionWaits.append(now() - it->at);
        const QJsonObject outcome = message.value(u"result"_s).toObject().value(u"outcome"_s).toObject();
        const QString option = outcome.value(u"optionId"_s).toString();
        ++m_permissionAnswers[option.isEmpty() ? outcome.value(u"outcome"_s).toString(u"(no answer)"_s) : option];
        m_permissions.erase(it);
    }
}

void DiagnosticLog::incoming(const QJsonObject &message)
{
    const QString method = message.value(u"method"_s).toString();
    if (method.isEmpty() && message.contains(u"id"_s)) {
        // The agent's answer to a request: a prompt's means the turn ended.
        m_loads.remove(idKey(message.value(u"id"_s)));
        const auto it = m_prompts.constFind(idKey(message.value(u"id"_s)));
        if (it == m_prompts.cend()) {
            return;
        }
        const QString stop = message.contains(u"error"_s) ? u"error"_s
                                                          : message.value(u"result"_s).toObject().value(u"stopReason"_s).toString(u"?"_s);
        m_turns.append(Turn{it->name, stop, now() - it->at});
        m_prompts.erase(it);
        writeSummary();
        return;
    }
    const QJsonObject params = message.value(u"params"_s).toObject();
    if (const QString session = params.value(u"sessionId"_s).toString(); !session.isEmpty()) {
        m_sessions.insert(session);
    }
    if (method == u"session/request_permission"_s && message.contains(u"id"_s)) {
        m_permissions.insert(idKey(message.value(u"id"_s)), Open{toolName(params.value(u"toolCall"_s).toObject()), now()});
    } else if (method == u"session/update"_s && m_loads.isEmpty()) {
        // Not while a chat is loading: the agent replays its history.
        sessionUpdate(params.value(u"update"_s).toObject());
    }
}

void DiagnosticLog::sessionUpdate(const QJsonObject &update)
{
    const QString kind = update.value(u"sessionUpdate"_s).toString();
    if (kind == u"usage_update"_s) {
        m_contextUsed = update.value(u"used"_s).toInteger();
        m_contextMost = std::max(m_contextMost, m_contextUsed);
        m_contextSize = update.value(u"size"_s).toInteger(m_contextSize);
        const QJsonObject cost = update.value(u"cost"_s).toObject();
        if (cost.contains(u"amount"_s)) {
            m_cost = cost.value(u"amount"_s).toDouble();
            if (m_firstCost < 0) {
                m_firstCost = m_cost;
            }
            m_costCurrency = cost.value(u"currency"_s).toString();
        }
        return;
    }
    if (kind != u"tool_call"_s && kind != u"tool_call_update"_s) {
        return;
    }
    const QString id = update.value(u"toolCallId"_s).toString();
    const QString status = update.value(u"status"_s).toString();
    const bool done = status == u"completed"_s || status == u"failed"_s;
    // Claude's adapter sends a command in an update after the tool_call,
    // sometimes twice: counted once.
    if (const QString command = update.value(u"rawInput"_s).toObject().value(u"command"_s).toString();
        !command.isEmpty() && !m_commandCalls.contains(id)) {
        m_commandCalls.insert(id);
        ++m_commandLines;
        for (const QString &program : programs(command)) {
            ++m_commands[program];
        }
    }
    if (kind == u"tool_call"_s) {
        const QString name = toolName(update);
        if (!done) {
            m_toolCalls.insert(id, Open{name, now()});
            return;
        }
        Timings &timings = m_agentTools[name];
        ++timings.calls;
        timings.failed += status == u"failed"_s;
        timings.ms.append(0);
        return;
    }
    if (!done) {
        return;
    }
    const auto it = m_toolCalls.constFind(id);
    if (it == m_toolCalls.cend()) {
        return; // begun before the log was
    }
    Timings &timings = m_agentTools[it->name];
    ++timings.calls;
    timings.failed += status == u"failed"_s;
    timings.ms.append(now() - it->at);
    m_toolCalls.erase(it);
}

void DiagnosticLog::stderrLine(const QString &line)
{
    if (!m_file.isOpen()) {
        return;
    }
    write(QJsonObject{{u"type"_s, u"stderr"_s}, {u"text"_s, cutString(line, &m_cut)}});
    ++m_stderrLines;
    m_lastStderr.append(line.left(300));
    while (m_lastStderr.size() > 5) {
        m_lastStderr.removeFirst();
    }
}

void DiagnosticLog::note(const QString &line)
{
    if (!m_file.isOpen()) {
        return;
    }
    write(QJsonObject{{u"type"_s, u"app"_s}, {u"text"_s, cutString(line, &m_cut)}});
    if (line.startsWith(u"Language server"_s) && m_serverNotes.size() < MaxServerNotes) {
        m_serverNotes.append(QTime::currentTime().toString(u"HH:mm:ss "_s) + line.section(u'\n', 0, 0).left(300));
    }
}

void DiagnosticLog::turnStarting(const QString &by)
{
    m_nextTurnBy = by;
}

void DiagnosticLog::toolCalled(int callId, const QString &tool, const QJsonObject &arguments)
{
    if (!m_file.isOpen()) {
        return;
    }
    write(QJsonObject{{u"type"_s, u"tool-call"_s}, {u"call"_s, callId}, {u"tool"_s, tool}, {u"arguments"_s, cutValue(arguments, &m_cut)}});
    m_appCalls.insert(callId, Open{tool, now()});
}

void DiagnosticLog::toolAnswered(int callId, const QJsonObject &result, bool error)
{
    if (!m_file.isOpen()) {
        return;
    }
    const Open call = m_appCalls.take(callId);
    const qint64 ms = call.name.isEmpty() ? -1 : now() - call.at;
    QString text;
    if (error) {
        text = result.value(u"message"_s).toString();
    } else {
        for (const QJsonValue &item : result.value(u"content"_s).toArray()) {
            const QJsonObject part = item.toObject();
            if (part.value(u"type"_s).toString() == u"text"_s) {
                text += part.value(u"text"_s).toString();
            } else {
                text += u"[%1]"_s.arg(part.value(u"type"_s).toString());
            }
        }
    }
    const bool failed = error || result.value(u"isError"_s).toBool();
    write(QJsonObject{{u"type"_s, u"tool-answer"_s}, {u"call"_s, callId}, {u"tool"_s, call.name}, {u"ms"_s, ms},
                      {u"error"_s, failed}, {u"chars"_s, text.size()}, {u"text"_s, cutString(text, &m_cut)}});
    if (call.name.isEmpty()) {
        return; // asked before the log began
    }
    Timings &timings = m_appTools[call.name];
    ++timings.calls;
    timings.failed += failed;
    timings.ms.append(ms);
    if (call.name == u"go_to_definition"_s || call.name == u"find_references"_s || call.name == u"find_implementations"_s) {
        ++m_lspAnswers[lspAnswer(text, failed)];
    }
}

void DiagnosticLog::toolCancelled(int callId)
{
    if (!m_file.isOpen()) {
        return;
    }
    const Open call = m_appCalls.take(callId);
    write(QJsonObject{{u"type"_s, u"tool-cancelled"_s}, {u"call"_s, callId}, {u"tool"_s, call.name}});
    if (!call.name.isEmpty()) {
        ++m_appTools[call.name].cancelled;
    }
}

QString DiagnosticLog::summary() const
{
    // The same on every computer, with thousands grouped (42,000).
    QLocale c = QLocale::c();
    c.setNumberOptions(QLocale::DefaultNumberOptions);
    QStringList out;
    const QDateTime until = QDateTime::currentDateTime();
    out << u"# Diagnostic log: %1"_s.arg(m_project) << QString();
    out << u"From %1 to %2 (%3)%4. Plasma LLM (%5) wrote it while its switch was on (the chat's More menu)."_s.arg(
        m_started.toString(u"yyyy-MM-dd HH:mm"_s), until.toString(u"HH:mm"_s), duration(m_clock.isValid() ? m_clock.elapsed() : 0),
        m_file.isOpen() ? QString() : u", ended"_s, AppStatus::versionText());
    if (!m_sessions.isEmpty()) {
        QStringList sessions = m_sessions.values();
        sessions.sort();
        out << u"Chats: %1."_s.arg(sessions.join(u", "_s));
    }
    out << u"The full log is %1: %2 lines, %3 MB%4%5."_s.arg(QFileInfo(m_file.fileName()).fileName())
               .arg(m_lines)
               .arg(c.toString(m_bytes / 1048576.0, 'f', 1))
               .arg(m_cut > 0 ? u", %1 long strings cut"_s.arg(m_cut) : QString())
               .arg(m_full ? u", stopped at its size limit"_s : QString());

    out << QString() << u"## Turns"_s << QString();
    if (m_turns.isEmpty()) {
        out << u"None ended yet."_s;
    } else {
        QMap<QString, int> by;
        QMap<QString, int> stops;
        QList<qint64> times;
        for (const Turn &turn : m_turns) {
            ++by[turn.by];
            ++stops[turn.stop];
            times.append(turn.ms);
        }
        out << u"%1 turns, started by: %2. Median %3, longest %4. How they ended: %5."_s.arg(m_turns.size())
                   .arg(counted(by), duration(median(times)), duration(longest(times)), counted(stops));
    }
    if (!m_prompts.isEmpty()) {
        out << u"One still running."_s;
    }
    if (m_contextSize > 0) {
        out << u"Context: %1 of %2 tokens now, at most %3."_s.arg(c.toString(m_contextUsed), c.toString(m_contextSize), c.toString(m_contextMost))
                   + (m_costCurrency.isEmpty() ? QString()
                                               : u" The chat's cost: %1 %3 in all, %2 %3 more than when the log first heard it (after its first turn)."_s
                                                     .arg(c.toString(m_cost, 'f', 2), c.toString(m_cost - m_firstCost, 'f', 2), m_costCurrency));
    }

    const auto table = [&out](const QMap<QString, Timings> &tools, const QString &failedWord) {
        out << u"| Tool | Calls | %1 | Median | Longest |"_s.arg(failedWord) << u"|---|---:|---:|---:|---:|"_s;
        QList<std::pair<QString, Timings>> sorted;
        for (auto it = tools.begin(); it != tools.end(); ++it) {
            sorted.append({it.key(), it.value()});
        }
        std::stable_sort(sorted.begin(), sorted.end(), [](const auto &a, const auto &b) {
            return a.second.calls > b.second.calls;
        });
        for (const auto &[name, timings] : sorted) {
            QString failed = QString::number(timings.failed);
            if (timings.cancelled > 0) {
                failed += u" (+%1 cancelled)"_s.arg(timings.cancelled);
            }
            out << u"| %1 | %2 | %3 | %4 | %5 |"_s.arg(name).arg(timings.calls).arg(failed, duration(median(timings.ms)), duration(longest(timings.ms)));
        }
    };

    out << QString() << u"## The agent's tool calls"_s << QString();
    out << u"Every tool the agent ran, its own and MCP's, from ACP's tool calls: the time from the call to its end."_s << QString();
    if (m_agentTools.isEmpty()) {
        out << u"None yet."_s;
    } else {
        table(m_agentTools, u"Failed"_s);
    }
    if (!m_toolCalls.isEmpty()) {
        out << QString() << u"Still running: %1."_s.arg(m_toolCalls.size());
    }

    out << QString() << u"## Plasma LLM's own tools"_s << QString();
    out << u"Timed by the app, from the call reaching it to its answer."_s << QString();
    if (m_appTools.isEmpty()) {
        out << u"None yet."_s;
    } else {
        table(m_appTools, u"Errors"_s);
    }
    if (!m_lspAnswers.isEmpty()) {
        out << QString() << u"go_to_definition, find_references and find_implementations were answered:"_s << QString();
        QList<std::pair<QString, int>> sorted;
        for (auto it = m_lspAnswers.begin(); it != m_lspAnswers.end(); ++it) {
            sorted.append({it.key(), it.value()});
        }
        std::stable_sort(sorted.begin(), sorted.end(), [](const auto &a, const auto &b) {
            return a.second > b.second;
        });
        for (const auto &[how, count] : sorted) {
            out << u"- %1: %2"_s.arg(how).arg(count);
        }
    }

    out << QString() << u"## Commands run"_s << QString();
    out << (m_commandLines == 0 ? u"None."_s
                                 : u"%1 %2. By program (each part of a line, cd left out): %3."_s
                                       .arg(c.toString(m_commandLines), m_commandLines == 1 ? u"command line"_s : u"command lines"_s,
                                            counted(m_commands, 40)));

    out << QString() << u"## Permissions"_s << QString();
    if (m_permissionWaits.isEmpty() && m_permissions.isEmpty()) {
        out << u"None asked."_s;
    } else {
        out << u"%1 answered: %2. Waited a median %3, at most %4."_s.arg(m_permissionWaits.size())
                   .arg(counted(m_permissionAnswers), duration(median(m_permissionWaits)), duration(longest(m_permissionWaits)));
        if (!m_permissions.isEmpty()) {
            out << u"%1 waiting."_s.arg(m_permissions.size());
        }
    }

    out << QString() << u"## Language servers"_s << QString();
    if (m_serverNotes.isEmpty()) {
        out << u"Nothing in the app's log."_s;
    } else {
        for (const QString &line : m_serverNotes) {
            out << u"- "_s + line;
        }
    }

    out << QString() << u"## The adapter's stderr"_s << QString();
    if (m_stderrLines == 0) {
        out << u"Nothing."_s;
    } else {
        out << u"%1 lines. The last:"_s.arg(m_stderrLines) << QString() << u"```"_s << m_lastStderr << u"```"_s;
    }
    return out.join(u'\n') + u'\n';
}

void DiagnosticLog::writeSummary()
{
    if (m_summaryPath.isEmpty()) {
        return;
    }
    QSaveFile file(m_summaryPath);
    if (file.open(QIODevice::WriteOnly)) {
        file.write(summary().toUtf8());
        file.commit();
    }
}
