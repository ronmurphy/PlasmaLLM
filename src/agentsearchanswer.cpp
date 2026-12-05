// The code map's answer to a repeated search (TASKLIST item 56,
// docs/code-map.md, "A search's short answer").
//
// Agents rarely ask code_map themselves: they search. So when an agent
// searches a second time for a code name the map defines, its short answer
// (where it's defined, how many uses in which files) goes into the running
// turn, as the usage warning does (Claude's steering), at most once per name
// per chat and three times per turn. Then what came of it: followed (a read
// of a place it named), searched anyway, and whether it was right as far as
// the app can tell (the search's own hits, a language server already
// running). Each answer is written to SearchAnswers' file when its turn
// ends, with the places as they were sent: lines move when files are edited,
// so later reads are compared with what the agent was told, and a read of a
// file edited since counts wherever it starts.

#include "agentsession.h"
#include "codemap/codemap.h"
#include "jsonrpcpeer.h"
#include "lsp/answers.h"
#include "lsp/manager.h"
#include "lsp/server.h"
#include "searchanswers.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonArray>
#include <QPointer>
#include <QThreadPool>

using namespace Qt::StringLiterals;

namespace
{

const QString FromApp = u"[From Plasma LLM] "_s;
// The chat folds the message by how it starts (MessageDelegate.qml's
// searchTold): change them together.
const QString AnswerStart = u"[From Plasma LLM] You searched for "_s;
constexpr int MaxAnswersPerTurn = 3;
// Lines of a definition's start a search hit may be on: a signature written
// over a few lines, or a C++ return type on the line above the name.
constexpr int DefinitionStartLines = 2;

// `path` (absolute, `./…`, or from the folder) from `root`.
QString relativeTo(const QString &root, const QString &path)
{
    QString p = QDir::cleanPath(path.startsWith(u"~/"_s) ? QDir::homePath() + path.mid(1) : path);
    if (QDir::isAbsolutePath(p)) {
        const QString base = QDir::cleanPath(root) + u'/';
        return p.startsWith(base) ? p.mid(base.size()) : p;
    }
    return p;
}

// The same file, but the other half of a header and source pair
// (agentsession.h and agentsession.cpp): where a declaration of a function
// defined in one of them is.
bool pairedFiles(const QString &a, const QString &b)
{
    const QFileInfo fa(a);
    const QFileInfo fb(b);
    return fa.path() == fb.path() && fa.completeBaseName() == fb.completeBaseName();
}

bool codeFile(const QString &path)
{
    static const QSet<QString> suffixes{u"c"_s,  u"cc"_s, u"cpp"_s,  u"cxx"_s, u"h"_s,   u"hh"_s,    u"hpp"_s,   u"hxx"_s,
                                        u"qml"_s, u"js"_s, u"mjs"_s, u"ts"_s,  u"tsx"_s, u"jsx"_s,   u"py"_s,    u"rs"_s,
                                        u"gd"_s, u"kt"_s, u"kts"_s, u"java"_s, u"go"_s, u"cs"_s,     u"swift"_s, u"rb"_s,
                                        u"php"_s, u"lua"_s, u"dart"_s, u"scala"_s};
    return suffixes.contains(QFileInfo(path).suffix().toLower());
}

// A comment or a preprocessor line: grep finds the name there too.
bool commentLine(const QString &text)
{
    const QString t = text.trimmed();
    return t.startsWith(u"//"_s) || t.startsWith(u'#') || t.startsWith(u"/*"_s) || t.startsWith(u'*') || t.startsWith(u"--"_s);
}

QString lastPart(const QString &name)
{
    const qsizetype colons = name.lastIndexOf(u"::"_s);
    const qsizetype dot = name.lastIndexOf(u'.');
    return colons >= 0 && colons > dot ? name.mid(colons + 2) : dot >= 0 ? name.mid(dot + 1) : name;
}

} // namespace

void AgentSession::searchAnswerToolUpdate(const QString &toolCallId, const QJsonObject &update, const QString &status,
                                          const QStringList &edited)
{
    const QJsonObject claude = update.value(u"_meta").toObject().value(u"claudeCode").toObject();
    // A subagent's search is its own: the answer would reach the wrong agent.
    if (!claude.value(u"parentToolUseId").toString().isEmpty()) {
        return;
    }
    const QString toolName = claude.value(u"toolName").toString();
    if (update.value(u"rawInput").isObject()) {
        const QJsonObject input = update.value(u"rawInput").toObject();
        const QString command = input.value(u"command").toString();
        if (input.value(u"pattern").isString() && command.isEmpty() && toolName != u"Glob"_s) {
            // Claude's Grep.
            auto call = std::make_shared<SearchCall>();
            call->pattern = input.value(u"pattern").toString();
            if (const QString path = input.value(u"path").toString(); !path.isEmpty()) {
                call->paths = {path};
            }
            m_searchCalls.insert(toolCallId, call);
        } else if (!command.isEmpty()) {
            if (const std::optional<SearchAnswers::Search> search = SearchAnswers::fromCommand(command)) {
                auto call = std::make_shared<SearchCall>();
                call->pattern = search->pattern;
                call->paths = search->paths;
                m_searchCalls.insert(toolCallId, call);
            } else if (const std::optional<SearchAnswers::Read> read = SearchAnswers::readFromCommand(command)) {
                searchAnswerRead(read->path, read->from, read->to);
            }
        } else if (input.value(u"file_path").isString() && (toolName == u"Read"_s || m_chat->toolKind(toolCallId) == u"read"_s)) {
            // Claude's Read: `offset` is the first line, `limit` how many.
            const int offset = input.value(u"offset").toInt();
            const int limit = input.value(u"limit").toInt();
            const int from = std::max(offset, 1);
            searchAnswerRead(input.value(u"file_path").toString(), from, limit > 0 ? from + limit - 1 : 0);
        }
    }
    // What a search found, before it's done: Bash's stdout, Grep's lines or
    // files.
    if (const QJsonValue response = claude.value(u"toolResponse"); response.isObject() && m_searchCalls.contains(toolCallId)) {
        const QJsonObject r = response.toObject();
        QStringList parts{r.value(u"stdout").toString(), r.value(u"content").toString()};
        for (const QJsonValue &file : r.value(u"filenames").toArray()) {
            parts.append(file.toString());
        }
        m_searchCalls.value(toolCallId)->output = parts.join(u'\n');
    }
    for (const QString &path : edited) {
        for (const std::shared_ptr<SearchAnswer> &answer : std::as_const(m_searchAnswersOpen)) {
            const QString rel = relativeTo(answer->root, path);
            for (const SearchPlace &place : std::as_const(answer->defs)) {
                if (place.rel == rel) {
                    answer->edited.insert(rel);
                }
            }
        }
    }
    if (status == u"completed"_s || status == u"failed"_s) { // a grep that finds nothing fails
        if (const std::shared_ptr<SearchCall> call = m_searchCalls.take(toolCallId)) {
            searchSeen(*call);
        }
    }
}

void AgentSession::searchSeen(const SearchCall &call)
{
    ++m_turnSearches;
    const QString name = CodeMap::searchedName(call.pattern);
    if (name.isEmpty()) {
        return;
    }
    for (const std::shared_ptr<SearchAnswer> &answer : std::as_const(m_searchAnswersOpen)) {
        if (answer->name == name && !answer->searchedAgain) {
            answer->searchedAgain = true;
            showSearchAnswerOutcome(*answer);
        }
    }
    const int seen = ++m_searchCounts[name];
    if (seen < 2 || m_searchAnswered.contains(name) || !m_searchAnswers || !m_supportsSteering || m_status != Prompting
        || m_sessionId.isEmpty() || m_replaying || m_searchAnswersThisTurn >= MaxAnswersPerTurn) {
        return;
    }
    const QString root = pickCodeFolder({}, {}).folder;
    if (root.isEmpty()) {
        return;
    }
    m_searchAnswered.insert(name);
    ++m_searchAnswersThisTurn;
    auto answer = std::make_shared<SearchAnswer>();
    answer->name = name;
    answer->root = root;
    answer->tab = QFileInfo(projectFolder(m_workingDirectory)).fileName();
    answer->sessionId = m_sessionId;
    // The map is read again only if a file changed, then answers; tens of
    // milliseconds on a big project, so off the window's thread.
    const QPointer<AgentSession> self(this);
    QThreadPool::globalInstance()->start([self, answer, call]() {
        const std::shared_ptr<const CodeMap> map = CodeMap::shared(answer->root);
        if (map->defines(answer->name)) {
            const CodeMap::NameBrief brief = map->briefAboutName(answer->name);
            answer->text = brief.text;
            for (const CodeMap::BriefPlace &place : brief.defs) {
                answer->defs.append({place.rel, place.line, std::max(place.lastLine, place.line)});
            }
            answer->usedIn = brief.usedIn;
        }
        QMetaObject::invokeMethod(QCoreApplication::instance(), [self, answer, call]() {
            if (self) {
                self->sendSearchAnswer(answer, call);
            }
        });
    });
}

void AgentSession::sendSearchAnswer(const std::shared_ptr<SearchAnswer> &answer, const SearchCall &call)
{
    if (answer->text.isEmpty() || answer->sessionId != m_sessionId || m_status != Prompting) {
        return; // not the project's own name, or the turn has ended
    }
    // The search's own hits, from the same moment as the map: one on the
    // definition's first lines agrees; hits in code files the map didn't
    // name mean it found more (comments and strings too, so not "wrong").
    // A use the map counts is where a language server is asked from.
    const QList<SearchAnswers::Hit> hits = SearchAnswers::hitsIn(call.output, call.paths);
    QSet<QString> named(answer->usedIn.cbegin(), answer->usedIn.cend());
    bool agrees = false;
    bool more = false;
    QString useFile;
    int useLine = 0;
    const QString shortName = lastPart(answer->name);
    for (const SearchAnswers::Hit &hit : hits) {
        const QString rel = relativeTo(answer->root, hit.path);
        bool inDefinition = false;
        bool nearDefinition = false;
        for (const SearchPlace &place : std::as_const(answer->defs)) {
            if (place.rel != rel) {
                continue;
            }
            nearDefinition = true;
            if (hit.line == 0 || (hit.line >= place.line - 1 && hit.line <= std::min(place.lastLine, place.line + DefinitionStartLines))) {
                agrees = true;
            }
            inDefinition = inDefinition || (hit.line >= place.line && hit.line <= place.lastLine);
        }
        const bool paired = std::any_of(answer->defs.cbegin(), answer->defs.cend(), [&](const SearchPlace &place) {
            return pairedFiles(place.rel, rel);
        });
        if (!nearDefinition && !named.contains(rel) && !paired && codeFile(rel) && !commentLine(hit.text)) {
            more = true;
        }
        if (useFile.isEmpty() && hit.line > 0 && named.contains(rel) && !inDefinition && !commentLine(hit.text) && hit.text.contains(shortName)) {
            useFile = QDir(answer->root).filePath(rel);
            useLine = hit.line;
        }
    }
    answer->search = agrees ? u"agrees"_s : more ? u"more"_s : QString();

    const QString text = AnswerStart + answer->name + u" again, so here is the code map's answer: "_s + answer->text
        + u"\nSent automatically: not the user's message or approval."_s;
    const QString sessionId = m_sessionId;
    const QPointer<AgentSession> self(this);
    // promptRequired: should the turn end on the way, the adapter says so,
    // and the answer is dropped: by then it's late.
    m_peer->sendRequest(
        u"_session/steering"_s,
        QJsonObject{{u"sessionId"_s, sessionId},
                    {u"prompt"_s, QJsonArray{QJsonObject{{u"type"_s, u"text"_s}, {u"text"_s, text}}}},
                    {u"_meta"_s, QJsonObject{{u"steering"_s, QJsonObject{{u"idleBehavior"_s, u"promptRequired"_s}}}}}},
        [this, answer, sessionId, text, useFile, useLine](const QJsonValue &result) {
            if (sessionId != m_sessionId || result.toObject().value(u"outcome").toString() != u"injected"_s) {
                m_searchAnswered.remove(answer->name); // not heard: the next search may try again
                return;
            }
            answer->sent = QDateTime::currentDateTimeUtc();
            answer->messageId = showSteeredMessage(sessionId, text);
            appendLog(u"Gave the agent the code map's answer about %1, after its second search for it"_s.arg(answer->name));
            m_searchAnswersOpen.append(answer);
            showSearchAnswerOutcome(*answer);
            if (!useFile.isEmpty()) {
                checkSearchAnswerWithLsp(answer, useFile, useLine);
            }
        },
        [this, answer](int, const QString &, const QJsonValue &) {
            m_searchAnswered.remove(answer->name);
        });
}

// Only with a server already running and ready for the file: starting one
// (a gigabyte or more for clangd) only to check is too much.
void AgentSession::checkSearchAnswerWithLsp(const std::shared_ptr<SearchAnswer> &answer, const QString &file, int line)
{
    const std::shared_ptr<Lsp::Manager> lsp = m_lsp.value(answer->root);
    if (!lsp) {
        return;
    }
    const QString id = lsp->serverFor(file);
    const Lsp::Server *server = id.isEmpty() ? nullptr : lsp->server(id);
    if (!server || server->state() != Lsp::Server::State::Ready) {
        return;
    }
    answer->lspPending = true;
    const QPointer<AgentSession> self(this);
    lsp->definitionPlaces(file, line, lastPart(answer->name), 0,
                          [self, answer](Lsp::Manager::Status status, const QList<Lsp::Answers::Place> &places, const QString &) {
                              answer->lspPending = false;
                              if (status == Lsp::Manager::Status::Ok && !places.isEmpty()) {
                                  bool inside = false;
                                  for (const Lsp::Answers::Place &place : places) {
                                      const QString rel = relativeTo(answer->root, place.path);
                                      for (const SearchPlace &def : std::as_const(answer->defs)) {
                                          // In a file edited since, the lines sent may have moved.
                                          const bool lines = answer->edited.contains(rel)
                                              || (place.line >= def.line - 1 && place.line <= def.lastLine);
                                          inside = inside || (def.rel == rel && lines) || pairedFiles(def.rel, rel);
                                      }
                                  }
                                  answer->languageServer = inside ? u"agrees"_s : u"disagrees"_s;
                                  if (!inside) {
                                      answer->lspPlace = relativeTo(answer->root, places.first().path) + u':'
                                          + QString::number(places.first().line);
                                  }
                              }
                              if (self) {
                                  self->showSearchAnswerOutcome(*answer);
                              }
                              if (answer->settled && !answer->written) {
                                  writeSearchAnswer(*answer);
                              }
                          });
}

void AgentSession::searchAnswerRead(const QString &path, int from, int to)
{
    for (const std::shared_ptr<SearchAnswer> &answer : std::as_const(m_searchAnswersOpen)) {
        if (answer->followed) {
            continue;
        }
        const QString rel = relativeTo(answer->root, path);
        for (const SearchPlace &place : std::as_const(answer->defs)) {
            if (place.rel == rel && (answer->edited.contains(rel) || (from <= place.lastLine && (to == 0 || to >= place.line)))) {
                answer->followed = true;
                showSearchAnswerOutcome(*answer);
                break;
            }
        }
    }
}

void AgentSession::showSearchAnswerOutcome(const SearchAnswer &answer)
{
    // MessageDelegate.qml's searchOutcome reads these.
    QStringList keys;
    if (answer.followed) {
        keys << u"followed"_s;
    } else if (answer.searchedAgain) {
        keys << u"searchedAgain"_s;
    } else if (answer.settled) {
        keys << u"notUsed"_s;
    }
    if (answer.search == u"agrees"_s) {
        keys << u"searchAgrees"_s;
    } else if (answer.search == u"more"_s) {
        keys << u"searchMore"_s;
    }
    if (answer.languageServer == u"agrees"_s) {
        keys << u"lspAgrees"_s;
    } else if (answer.languageServer == u"disagrees"_s) {
        keys << u"lspDisagrees"_s;
    }
    m_chat->setUserOutcome(answer.messageId, keys.join(u','));
}

void AgentSession::writeSearchAnswer(SearchAnswer &answer)
{
    answer.written = true;
    QJsonArray defs;
    for (const SearchPlace &place : std::as_const(answer.defs)) {
        defs.append(QJsonObject{{u"file"_s, place.rel}, {u"line"_s, place.line}, {u"lastLine"_s, place.lastLine}});
    }
    QJsonObject line{{u"time"_s, answer.sent.toString(Qt::ISODate)},
                     {u"kind"_s, u"answer"_s},
                     {u"tab"_s, answer.tab},
                     {u"session"_s, answer.sessionId},
                     {u"name"_s, answer.name},
                     {u"defs"_s, defs},
                     {u"usedIn"_s, int(answer.usedIn.size())},
                     {u"followed"_s, answer.followed},
                     {u"searchedAgain"_s, answer.searchedAgain},
                     {u"search"_s, answer.search},
                     {u"languageServer"_s, answer.languageServer}};
    if (!answer.lspPlace.isEmpty()) {
        line.insert(u"lspPlace"_s, answer.lspPlace);
    }
    SearchAnswers::append(line);
}

void AgentSession::settleSearchAnswers(bool chatEnds)
{
    for (const std::shared_ptr<SearchAnswer> &answer : std::as_const(m_searchAnswersOpen)) {
        answer->settled = true;
        showSearchAnswerOutcome(*answer);
        // One a language server still checks is written when it answers.
        if (!answer->lspPending && !answer->written) {
            writeSearchAnswer(*answer);
        }
    }
    m_searchAnswersOpen.clear();
    if (m_turnSearches > 0 || m_turnCodeMapCalls > 0) {
        SearchAnswers::append(QJsonObject{{u"time"_s, QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
                                          {u"kind"_s, u"turn"_s},
                                          {u"tab"_s, QFileInfo(projectFolder(m_workingDirectory)).fileName()},
                                          {u"searches"_s, m_turnSearches},
                                          {u"codeMap"_s, m_turnCodeMapCalls}});
    }
    m_turnSearches = 0;
    m_turnCodeMapCalls = 0;
    m_searchAnswersThisTurn = 0;
    m_searchCalls.clear();
    if (chatEnds) {
        m_searchCounts.clear();
        m_searchAnswered.clear();
    }
}
