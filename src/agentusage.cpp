// How full the chat is and how much of the Claude plan is used, for the
// agent (TASKLIST item 45): the context_check and week_check tools, and a
// warning at 80 % (of where the chat gets compacted; of the plan's 5-hour
// session and of its week), once each time it's crossed. Agents seldom ask
// tools about themselves, so the warning is what counts. It goes into the
// running turn when the agent takes that (Claude's steering), else with the
// agent's next message: never as a turn of its own, as a plan's crossing is
// the whole account's and would start one in every idle tab.

#include "agentsession.h"
#include "chatmodel.h"
#include "jsonrpcpeer.h"
#include "mcpserver.h"
#include "planusage.h"
#include "toolnames.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLocale>
#include <QProcess>
#include <QStandardPaths>
#include <QTimer>

using namespace Qt::StringLiterals;

namespace
{
// Warned at this share, and again only after dropping below it.
constexpr int WarnPercent = 80;

// How the app's messages start, as agentblast.cpp's (MessageDelegate's fromApp).
const QString FromApp = u"[From Plasma LLM] "_s;

// As the header shows them (utils.js's formatTokens): 850k, 1.0M.
QString tokens(qint64 n)
{
    if (n >= 1000000) {
        return u"%1M"_s.arg(n / 1000000.0, 0, 'f', 1);
    }
    return n >= 1000 ? u"%1k"_s.arg(qRound64(n / 1000.0)) : QString::number(n);
}

int percentOf(qint64 used, qint64 point)
{
    return point > 0 ? int(qRound64(used * 100.0 / point)) : 0;
}

// "at 21:40, in 1 h 50 min", or "on Tue 2 Dec at 09:00, in 2 days".
QString resetText(qint64 ms)
{
    if (ms <= 0) {
        return {};
    }
    const QDateTime at = QDateTime::fromMSecsSinceEpoch(ms);
    const QDateTime now = QDateTime::currentDateTime();
    const QLocale locale = QLocale::system();
    const QString time = locale.toString(at.time(), QLocale::ShortFormat);
    const QString when = at.date() == now.date() ? u"at %1"_s.arg(time) : u"on %1 at %2"_s.arg(locale.toString(at.date(), u"ddd d MMM"_s), time);
    const qint64 minutes = qMax<qint64>(0, now.secsTo(at) / 60);
    QString in;
    if (minutes < 60) {
        in = u"%1 min"_s.arg(minutes);
    } else if (minutes < 48 * 60) {
        in = minutes % 60 ? u"%1 h %2 min"_s.arg(minutes / 60).arg(minutes % 60) : u"%1 h"_s.arg(minutes / 60);
    } else {
        in = u"%1 days"_s.arg(minutes / (24 * 60));
    }
    return u"%1, in %2"_s.arg(when, in);
}

// A tool's name as the agent reads it: mcp__plasmallm__screenshot or
// mcp_plasmallm_screenshot is "screenshot (plasmallm)".
QString toolLabel(const QString &name)
{
    const auto [server, tool] = ToolNames::splitMcpToolName(name);
    return !server.isEmpty() ? u"%1 (%2)"_s.arg(tool, server) : name;
}

// What this chat used, measured (TASKLIST item 65): the agent's own counts
// from its turns, and what tools' results added since the last compaction,
// by tool, the biggest first.
QStringList measuredLines(const QList<QJsonObject> &lines, const TokenLog::Tools &turnTools)
{
    QStringList out;
    qint64 input = 0, output = 0, read = 0, written = 0;
    double cost = 0;
    int counted = 0, costed = 0, uncosted = 0;
    for (const QJsonObject &line : lines) {
        if (line.value(u"cacheRead").isDouble() || line.value(u"input").isDouble()) {
            ++counted;
            if (line.contains(u"costTotal")) {
                ++uncosted; // the first turn of a reopened chat
            }
            input += line.value(u"input").toInteger();
            output += line.value(u"output").toInteger() + line.value(u"thought").toInteger();
            read += line.value(u"cacheRead").toInteger();
            written += line.value(u"cacheWrite").toInteger();
        }
        if (line.value(u"cost").isDouble()) {
            ++costed;
            cost += line.value(u"cost").toDouble();
        }
    }
    if (counted > 0) {
        out << u"Measured in this chat (%1 turn%2, the agent's own counts; this turn's come when it ends): %3 tokens read from the "
               "prompt cache, %4 written to it, %5 sent new, %6 written by the model%7."_s
                   .arg(QString::number(counted), counted == 1 ? QString() : u"s"_s, tokens(read), tokens(written), tokens(input),
                        tokens(output), costed == 0 ? QString()
                                        : uncosted == 0 ? u"; $%1 at API prices"_s.arg(cost, 0, 'f', 2)
                                                        : u"; $%1 at API prices, not counting %2 turn%3 just after the chat was reopened (the agent "
                                                          "gives only the chat's total then)"_s.arg(cost, 0, 'f', 2).arg(uncosted).arg(uncosted == 1 ? QString() : u"s"_s));
    } else if (costed > 0) {
        out << u"Measured in this chat (%1 turn%2): $%3 at API prices."_s.arg(QString::number(costed), costed == 1 ? QString() : u"s"_s)
                   .arg(cost, 0, 'f', 2);
    }
    bool compacted = false;
    TokenLog::Tools tools = TokenLog::toolsSinceCompaction(lines, &compacted);
    TokenLog::add(tools, turnTools);
    qint64 total = 0;
    QList<std::pair<QString, TokenLog::ToolUse>> ranked;
    for (auto it = tools.cbegin(); it != tools.cend(); ++it) {
        if (it->tokens() > 0) {
            total += it->tokens();
            ranked.append({it.key(), *it});
        }
    }
    if (total <= 0) {
        return out;
    }
    std::sort(ranked.begin(), ranked.end(), [](const auto &a, const auto &b) {
        return a.second.tokens() > b.second.tokens();
    });
    out << u"What tools' results added %1: about %2 tokens (estimated from their size, about 4 characters a token):"_s.arg(
        compacted ? u"since the last compaction"_s : u"in this chat so far"_s, tokens(total));
    constexpr int Shown = 5;
    for (int i = 0; i < std::min<int>(Shown, ranked.size()); ++i) {
        const TokenLog::ToolUse &use = ranked.at(i).second;
        QString what = u"%1 call%2"_s.arg(QString::number(use.calls), use.calls == 1 ? QString() : u"s"_s);
        if (use.images > 0) {
            what += u", %1 picture%2"_s.arg(QString::number(use.images), use.images == 1 ? QString() : u"s"_s);
        }
        out << u"- %1: %2%, about %3 (%4)"_s.arg(toolLabel(ranked.at(i).first), QString::number(percentOf(use.tokens(), total)),
                                                 tokens(use.tokens()), what);
    }
    if (ranked.size() > Shown) {
        qint64 rest = 0;
        for (int i = Shown; i < ranked.size(); ++i) {
            rest += ranked.at(i).second.tokens();
        }
        out << u"- %1 other tools: %2%, about %3"_s.arg(QString::number(ranked.size() - Shown), QString::number(percentOf(rest, total)),
                                                        tokens(rest));
    }
    return out;
}

// RTK's day (`rtk gain -p --daily`): the command output it shortened before
// agents read it, in this project, by its own count.
QString rtkLine(const QJsonObject &day)
{
    const qint64 before = day.value(u"input_tokens").toInteger();
    const qint64 saved = day.value(u"saved_tokens").toInteger();
    if (before <= 0) {
        return {};
    }
    return u"RTK, in this project today (every chat in it, by RTK's own count): command output of about %1 tokens reached the "
           "agents as %2, %3 (%4%) kept out."_s.arg(tokens(before), tokens(day.value(u"output_tokens").toInteger()), tokens(saved),
                                                   QString::number(percentOf(saved, before)));
}

struct PlanWindow {
    QString key; // PlanUsage::values()'s
    QString name;
};

const QList<PlanWindow> &planWindows()
{
    static const QList<PlanWindow> windows{{u"session"_s, u"5-hour session"_s}, {u"week"_s, u"week"_s}};
    return windows;
}
} // namespace

bool AgentSession::offersWeekCheck() const
{
    // Claude's adapter reports the plan's use; another agent once it has.
    return m_agentId == u"claude-acp"_s || m_reportsPlanUsage;
}

QString AgentSession::contextWhere() const
{
    const QString by = compactPointBy();
    if (by == u"app"_s) {
        // "After a turn" was read as "when this turn ends" (2026-12-04).
        return u"where Plasma LLM compacts it (the user's setting), after the first turn that ends past it, not before"_s;
    }
    if (by == u"agent"_s) {
        return u"where it's compacted automatically (the agent's own setting)"_s;
    }
    return u"the model's whole window, with nothing compacting it before"_s;
}

QString AgentSession::contextCheckText(const QJsonObject &rtkToday) const
{
    if (m_contextUsed <= 0) {
        return u"No usage reported in this chat yet: it comes with the agent's replies, so ask again after one."_s;
    }
    const qint64 point = compactPoint();
    const int percent = percentOf(m_contextUsed, point);
    QStringList lines;
    lines << u"This chat's context is at about %1 tokens%2. It's as of your last step: a turn's own work adds to it."_s.arg(
        tokens(m_contextUsed), m_contextSize > 0 ? u" of the model's %1 window"_s.arg(tokens(m_contextSize)) : QString());
    if (point > 0) {
        lines << u"That's %1% of the way to %2 tokens, %3. About %4 left."_s.arg(QString::number(percent), tokens(point), contextWhere(),
                                                                                tokens(qMax<qint64>(0, point - m_contextUsed)));
    }
    if (const QStringList measured = measuredLines(TokenLog::chatLines(m_sessionId), m_tokenLog.turnToolsSinceCompaction());
        !measured.isEmpty()) {
        lines << QString() << measured;
    }
    if (const QString rtk = rtkLine(rtkToday); !rtk.isEmpty()) {
        lines << QString() << rtk;
    }
    lines << QString() << (percent >= WarnPercent
                  ? u"Past %1%: write down where you are now (what's done, what's next), so nothing is lost when it's compacted. "
                    "compact_after_turn compacts it when this turn ends, at a good moment; give it `then` to carry on by "
                    "yourself afterwards."_s.arg(WarnPercent)
                  : u"compact_after_turn compacts it when this turn ends, e.g. after finishing a piece of work; Plasma LLM tells you "
                    "by itself at %1%."_s.arg(WarnPercent));
    return lines.join(u'\n');
}

QString AgentSession::weekCheckText() const
{
    const QVariantMap plan = PlanUsage::instance()->values();
    if (plan.isEmpty()) {
        return u"The Claude plan's use hasn't been reported yet: Claude sends it with its replies, so ask again after one."_s;
    }
    QStringList lines{u"The Claude plan's use, as claude.ai shows it: all of the user's Claude use, every chat and app, not only this one."_s};
    QStringList past;
    for (const PlanWindow &window : planWindows()) {
        if (!plan.contains(window.key)) {
            continue;
        }
        const int percent = plan.value(window.key).toInt();
        if (percent >= WarnPercent) {
            past << window.name;
        }
        const QString reset = resetText(plan.value(window.key + u"ResetsAt"_s).toLongLong());
        lines << u"- The %1: %2%%3."_s.arg(window.name, QString::number(percent), reset.isEmpty() ? QString() : u", resets "_s + reset);
    }
    lines << QString();
    if (past.isEmpty()) {
        lines << u"Plasma LLM tells you by itself at %1%."_s.arg(WarnPercent);
    } else {
        lines << u"The %1 %2 past %3%: finish the step you're on and save where you are; when it runs out, work stops until it "
                 "resets."_s.arg(past.join(u" and the "_s), past.size() > 1 ? u"are"_s : u"is"_s, QString::number(WarnPercent));
    }
    return lines.join(u'\n');
}

void AgentSession::checkUsageWarnings()
{
    if (m_replaying || m_sessionId.isEmpty()) {
        return;
    }
    bool fresh = false;
    if (const qint64 point = compactPoint(); point > 0 && m_contextUsed > 0) {
        const bool past = percentOf(m_contextUsed, point) >= WarnPercent;
        if (past && !m_contextWarned) {
            m_contextWarned = m_contextWarningDue = fresh = true;
        } else if (!past) {
            m_contextWarned = m_contextWarningDue = false; // compacted: warned again next time
        }
    }
    if (m_reportsPlanUsage) {
        const QVariantMap plan = PlanUsage::instance()->values();
        for (const PlanWindow &window : planWindows()) {
            if (!plan.contains(window.key)) {
                continue;
            }
            const bool past = plan.value(window.key).toInt() >= WarnPercent;
            if (past && !m_planWarned.contains(window.key)) {
                m_planWarned.insert(window.key);
                m_planWarningsDue.insert(window.key);
                fresh = true;
            } else if (!past) {
                m_planWarned.remove(window.key); // it reset
                m_planWarningsDue.remove(window.key);
            }
        }
    }
    if (fresh && m_status == Prompting && m_supportsSteering && !m_usageSteering) {
        steerUsageWarning();
    }
}

QStringList AgentSession::usageWarnings() const
{
    // As things are now: one a compaction or a reset made stale isn't sent.
    // The chat (MessageDelegate.qml's usageTold) and DroidACP from 0.1.131
    // fold a steered warning by how these two start ("This chat's context
    // is at about ", "The Claude plan's "): change them only together with
    // usageTold and DroidACP (docs/companion-protocol.md).
    // After the starts, they ask for a journal entry (TASKLIST item 59): a
    // file of the agent's own choosing would never be read back.
    const bool journal = journalOffered();
    QStringList parts;
    if (m_contextWarningDue) {
        const qint64 point = compactPoint();
        if (const int percent = percentOf(m_contextUsed, point); point > 0 && percent >= WarnPercent) {
            parts << (journal ? u"This chat's context is at about %1 tokens, %2% of the way to %3, %4. Write down where you are now "
                                "with journal_write (what's done, what's next, what you were in the middle of), not in a file of "
                                "your own: Plasma LLM keeps it in the project's journal and hands it back to you after the "
                                "compaction. context_check tells you more."_s
                              : u"This chat's context is at about %1 tokens, %2% of the way to %3, %4. Write down where you are now "
                                "(what's done, what's next, e.g. in the to-do list or a notes file), so nothing is lost when it's "
                                "compacted; context_check tells you more."_s)
                         .arg(tokens(m_contextUsed), QString::number(percent), tokens(point), contextWhere());
        }
    }
    // A plan's crossing reaches every tab at once. Agents took it for a
    // compaction coming in chats far from one (the user saw it, 2026-12-04),
    // so it says it isn't one, with how full this chat really is.
    const QVariantMap plan = PlanUsage::instance()->values();
    const qint64 point = compactPoint();
    const QString notThisChat = point > 0 && m_contextUsed > 0
        ? u" It's the plan's limit, shared by every chat, not this chat's context, which is at %1% of where it gets compacted."_s.arg(
              QString::number(percentOf(m_contextUsed, point)))
        : u" It's the plan's limit, shared by every chat, not this chat's context."_s;
    for (const PlanWindow &window : planWindows()) {
        if (!m_planWarningsDue.contains(window.key) || plan.value(window.key).toInt() < WarnPercent) {
            continue;
        }
        const QString reset = resetText(plan.value(window.key + u"ResetsAt"_s).toLongLong());
        parts << (journal ? u"The Claude plan's %1 is at %2% (all of the user's Claude use%3).%4 Finish the step you're on and write "
                            "down where you are with journal_write, not in a file of your own: when the plan runs out, work stops "
                            "until it resets, and the journal is how you pick up again. week_check tells you more."_s
                          : u"The Claude plan's %1 is at %2% (all of the user's Claude use%3).%4 Finish the step you're on and save "
                            "where you are: when the plan runs out, work stops until it resets. week_check tells you more."_s)
                     .arg(window.name, plan.value(window.key).toString(), reset.isEmpty() ? QString() : u"; it resets "_s + reset,
                          notThisChat);
    }
    return parts;
}

QString AgentSession::takeUsageWarning()
{
    const QStringList parts = usageWarnings();
    m_contextWarningDue = false;
    m_planWarningsDue.clear();
    if (parts.isEmpty()) {
        return {};
    }
    journalAsked(parts);
    m_chat->appendNotice(u"info"_s, u"Told the agent: "_s + parts.join(u' '));
    appendLog(u"Told the agent of its usage, with its message: %1"_s.arg(parts.join(u' ')));
    // In a reminder block, as the app's instructions for an agent without a
    // system prompt: a reopened chat shows the message without it.
    return u"<system-reminder>\nFrom Plasma LLM, sent automatically, not the user's message: "_s + parts.join(u' ')
        + u"\n</system-reminder>"_s;
}

void AgentSession::steerUsageWarning()
{
    const QStringList parts = usageWarnings();
    if (parts.isEmpty()) {
        m_contextWarningDue = false;
        m_planWarningsDue.clear();
        return;
    }
    const QString text = FromApp + parts.join(u' ') + u" Sent automatically: not the user's message or approval."_s;
    const QString sessionId = m_sessionId;
    const bool context = m_contextWarningDue;
    const QSet<QString> plan = m_planWarningsDue;
    m_usageSteering = true;
    // promptRequired: should the turn end on the way, the adapter says so,
    // and the warning goes with the next message instead.
    m_peer->sendRequest(
        u"_session/steering"_s,
        QJsonObject{{u"sessionId"_s, sessionId},
                    {u"prompt"_s, QJsonArray{QJsonObject{{u"type"_s, u"text"_s}, {u"text"_s, text}}}},
                    {u"_meta"_s, QJsonObject{{u"steering"_s, QJsonObject{{u"idleBehavior"_s, u"promptRequired"_s}}}}}},
        [this, sessionId, text, context, plan, parts](const QJsonValue &result) {
            m_usageSteering = false;
            if (sessionId != m_sessionId || result.toObject().value(u"outcome").toString() != u"injected"_s) {
                return;
            }
            if (context) {
                m_contextWarningDue = false;
            }
            for (const QString &key : plan) {
                m_planWarningsDue.remove(key);
            }
            journalAsked(parts);
            showSteeredMessage(sessionId, text);
        },
        [this](int, const QString &, const QJsonValue &) {
            m_usageSteering = false; // with the next message, then
        });
}

void AgentSession::usageTool(int callId, const QString &tool)
{
    if (tool == u"week_check"_s) {
        m_toolServer->reply(callId, McpServer::textResult(weekCheckText()));
        return;
    }
    // context_check, with RTK's day in this project when it's installed
    // (PLASMALLM_RTK_COMMAND for tests). Answered without it if RTK is slow.
    QStringList command = QProcess::splitCommand(qEnvironmentVariable("PLASMALLM_RTK_COMMAND"));
    if (command.isEmpty()) {
        if (const QString rtk = QStandardPaths::findExecutable(u"rtk"_s); !rtk.isEmpty()) {
            command = {rtk};
        }
    }
    if (command.isEmpty() || m_contextUsed <= 0) {
        m_toolServer->reply(callId, McpServer::textResult(contextCheckText()));
        return;
    }
    auto *process = new QProcess(this);
    auto answered = std::make_shared<bool>(false);
    auto answer = [this, callId, process, answered](const QJsonObject &day) {
        if (std::exchange(*answered, true)) {
            return;
        }
        m_toolServer->reply(callId, McpServer::textResult(contextCheckText(day)));
        process->deleteLater();
    };
    connect(process, &QProcess::finished, this, [process, answer](int code, QProcess::ExitStatus status) {
        QJsonObject today;
        if (status == QProcess::NormalExit && code == 0) {
            const QString date = QDate::currentDate().toString(Qt::ISODate);
            for (const QJsonValue &day : QJsonDocument::fromJson(process->readAllStandardOutput()).object().value(u"daily").toArray()) {
                if (day.toObject().value(u"date").toString() == date) {
                    today = day.toObject();
                }
            }
        }
        answer(today);
    });
    connect(process, &QProcess::errorOccurred, this, [answer](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            answer({}); // no finished() follows
        }
    });
    QTimer::singleShot(3000, process, [process] {
        process->kill(); // finished() answers, without RTK's line
    });
    process->setWorkingDirectory(effectiveCwd());
    process->setStandardInputFile(QProcess::nullDevice());
    const QString program = command.takeFirst();
    process->start(program, command + QStringList{u"gain"_s, u"-p"_s, u"--daily"_s, u"--format"_s, u"json"_s});
}
