#include "chatsearch.h"
#include "claudesessions.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSet>
#include <QStringList>

#include <algorithm>
#include <cstring>
#include <optional>

using namespace Qt::StringLiterals;

namespace
{
// Lines bigger than this are tool results and files, not messages.
constexpr qsizetype MaxMessageLine = 2 * 1024 * 1024;
constexpr qsizetype ExcerptChars = 500;
constexpr qsizetype MaxAnswerChars = 16 * 1024;

QString textOf(const QJsonValue &content)
{
    if (content.isString()) {
        return content.toString();
    }
    QStringList parts;
    for (const QJsonValue &v : content.toArray()) {
        const QJsonObject block = v.toObject();
        if (block.value(u"type").toString() == u"text"_s) {
            parts << block.value(u"text").toString();
        }
    }
    return parts.join(u"\n"_s);
}

QString localTime(const QString &iso)
{
    const QDateTime when = QDateTime::fromString(iso, Qt::ISODateWithMs);
    return when.isValid() ? when.toLocalTime().toString(u"yyyy-MM-dd HH:mm"_s) : QString();
}

// Around the first word found: the message itself when short.
QString excerpt(const QString &text, const QStringList &words, qsizetype chars = ExcerptChars)
{
    const QString flat = text.simplified();
    if (flat.size() <= chars) {
        return flat;
    }
    qsizetype at = flat.indexOf(words.value(0), 0, Qt::CaseInsensitive);
    at = qMax<qsizetype>(0, at - chars / 3);
    QString out = flat.mid(at, chars);
    return (at > 0 ? u"…"_s : QString()) + out + (at + chars < flat.size() ? u"…"_s : QString());
}

// One transcript line as a message the user typed or the agent wrote; nothing
// for tool calls and results, side chains, notices and summaries.
struct Entry {
    ChatSearch::Message message;
    QString uuid;
    QString iso; // its UTC timestamp, which sorts as text
};
std::optional<Entry> entryOf(QByteArrayView line)
{
    if (line.size() > MaxMessageLine || (!line.contains("\"type\":\"user\"") && !line.contains("\"type\":\"assistant\""))) {
        return {};
    }
    const QJsonObject entry = QJsonDocument::fromJson(line.toByteArray()).object();
    if (entry.value(u"isSidechain").toBool() || entry.value(u"isMeta").toBool() || entry.value(u"isCompactSummary").toBool()) {
        return {};
    }
    const QString type = entry.value(u"type").toString();
    if (type != u"user"_s && type != u"assistant"_s) {
        return {};
    }
    QString text = textOf(entry.value(u"message").toObject().value(u"content"));
    if (type == u"user"_s) {
        text = ClaudeSessions::typedText(text); // not command echoes or notices
    }
    if (text.trimmed().isEmpty()) {
        return {};
    }
    const QString iso = entry.value(u"timestamp").toString();
    return Entry{{type == u"user"_s, text, localTime(iso)}, entry.value(u"uuid").toString(), iso};
}

// The project's transcripts, newest first.
// Calls `each` with every line of `file` (without its newline), stopping when
// it returns false. The file is mapped, not read line by line: readLine()
// took 5 of the 6.5 s a search of 2.5 GB of transcripts needed, mapping
// takes about 1.5 s in all.
template<typename Each>
void eachLine(QFile &file, Each &&each)
{
    const qint64 size = file.size();
    uchar *mapped = size > 0 ? file.map(0, size) : nullptr;
    if (!mapped) {
        while (!file.atEnd()) {
            const QByteArray line = file.readLine();
            if (!each(QByteArrayView(line))) {
                return;
            }
        }
        return;
    }
    const char *at = reinterpret_cast<const char *>(mapped);
    const char *const end = at + size;
    while (at < end) {
        const char *newline = static_cast<const char *>(std::memchr(at, '\n', end - at));
        if (!newline) {
            newline = end;
        }
        const QByteArrayView line(at, newline - at);
        at = newline + 1;
        if (!each(line)) {
            break;
        }
    }
    file.unmap(mapped);
}

QFileInfoList transcripts(const QStringList &folders)
{
    QFileInfoList files;
    QStringList seen;
    for (const QString &folder : folders) {
        const QFileInfoList here = QDir(ClaudeSessions::projectDir(folder)).entryInfoList({u"*.jsonl"_s}, QDir::Files);
        for (const QFileInfo &file : here) {
            if (!seen.contains(file.absoluteFilePath())) {
                seen << file.absoluteFilePath();
                files << file;
            }
        }
    }
    std::sort(files.begin(), files.end(), [](const QFileInfo &a, const QFileInfo &b) { return a.lastModified() > b.lastModified(); });
    return files;
}

QString firstLine(const QString &text, qsizetype chars)
{
    const QString line = text.trimmed().section(u'\n', 0, 0).simplified();
    return line.size() > chars ? line.left(chars) + u"…"_s : line;
}

constexpr qsizetype ProjectExcerptChars = 250;
constexpr qsizetype MaxFullChars = 40 * 1024;
}

namespace ChatSearch
{
QList<Message> claudeTranscript(const QString &cwd, const QString &sessionId)
{
    QList<Message> out;
    if (sessionId.isEmpty()) {
        return out;
    }
    QFile file(ClaudeSessions::projectDir(cwd) + u'/' + sessionId + u".jsonl"_s);
    if (!file.open(QIODevice::ReadOnly)) {
        return out;
    }
    eachLine(file, [&out](QByteArrayView line) {
        if (const std::optional<Entry> entry = entryOf(line)) {
            out.append(entry->message);
        }
        return true;
    });
    return out;
}

QList<Message> fromLog(const QJsonArray &log)
{
    // A replay's summaries and command echoes are already left out (cleanReplayedUserText).
    QList<Message> out;
    QString lastKind;
    QJsonValue lastId;
    for (const QJsonValue &entry : log) {
        const QJsonObject update = entry.toObject().value(u"update").toObject();
        const QString kind = update.value(u"sessionUpdate").toString();
        if (kind != u"user_message_chunk"_s && kind != u"agent_message_chunk"_s) {
            lastKind.clear();
            continue;
        }
        const QString text = update.value(u"content").toObject().value(u"text").toString();
        // One message's parts in a row (the same kind and messageId) go together.
        if (!out.isEmpty() && kind == lastKind && update.value(u"messageId") == lastId) {
            out.last().text += text;
        } else {
            out.append({kind == u"user_message_chunk"_s, text, {}});
        }
        lastKind = kind;
        lastId = update.value(u"messageId");
    }
    return out;
}

QString search(const QList<Message> &messages, const QString &query, const QString &who, int limit)
{
    const QStringList words = query.simplified().split(u' ', Qt::SkipEmptyParts);
    if (words.isEmpty()) {
        return u"Give some words to look for."_s;
    }
    QStringList found;
    qsizetype matches = 0;
    qsizetype size = 0;
    for (qsizetype i = messages.size() - 1; i >= 0; --i) {
        const Message &message = messages.at(i);
        if ((who == u"user"_s && !message.fromUser) || (who == u"agent"_s && message.fromUser)) {
            continue;
        }
        const bool all = std::all_of(words.cbegin(), words.cend(), [&message](const QString &word) {
            return message.text.contains(word, Qt::CaseInsensitive);
        });
        if (!all) {
            continue;
        }
        ++matches;
        if (found.size() >= limit || size > MaxAnswerChars) {
            continue;
        }
        const QString head = u"- %1, message %2 of %3%4:"_s.arg(message.fromUser ? u"The user"_s : u"You"_s)
                                 .arg(i + 1)
                                 .arg(messages.size())
                                 .arg(message.when.isEmpty() ? QString() : u", "_s + message.when);
        const QString item = head + u"\n  "_s + excerpt(message.text, words);
        size += item.size();
        found << item;
    }
    if (found.isEmpty()) {
        return u"No message in this chat (%1 messages) has all of: %2."_s.arg(messages.size()).arg(words.join(u", "_s));
    }
    QString head = matches > found.size() ? u"%1 messages match; the newest %2:"_s.arg(matches).arg(found.size())
                                          : u"%1 matching message%2, newest first:"_s.arg(matches).arg(matches == 1 ? QString() : u"s"_s);
    return head + u"\n"_s + found.join(u"\n"_s);
}

QString searchProject(const QStringList &folders, const QString &current, const QString &asked, const QString &query,
                      const QString &who, int limit)
{
    const QStringList words = query.simplified().split(u' ', Qt::SkipEmptyParts);
    if (words.isEmpty()) {
        return u"Give some words to look for."_s;
    }
    // A line without every word (any case) is skipped before it's parsed: a
    // project's transcripts can be gigabytes. Words JSON may write otherwise
    // (quotes, backslashes, letters beyond ASCII) are checked after parsing only.
    QList<QByteArray> raw;
    for (const QString &word : words) {
        const bool plain = std::all_of(word.cbegin(), word.cend(), [](QChar c) { return c.unicode() < 128 && c != u'"' && c != u'\\'; });
        if (plain) {
            raw << word.toLatin1();
        }
    }
    struct Hit {
        QString chat;
        QString ref;
        QString iso;
        Message message;
    };
    // Only the newest `limit` are kept: a common word can match tens of
    // thousands of messages. The rest are counted.
    QList<Hit> hits;
    qsizetype matches = 0;
    QSet<QString> chats; // those with a match
    QHash<QString, QString> labels; // a chat's first prompt
    const QFileInfoList files = transcripts(folders);
    qsizetype searched = 0;
    for (const QFileInfo &info : files) {
        // No message is newer than its file (they're added as they happen), and
        // the files come newest first: once the kept hits are all newer than
        // this file, it and the older ones can't change them.
        const QString changed = info.lastModified().toUTC().toString(Qt::ISODateWithMs);
        if (hits.size() >= limit && std::all_of(hits.cbegin(), hits.cend(), [&changed](const Hit &hit) { return hit.iso > changed; })) {
            break;
        }
        ++searched;
        QFile file(info.absoluteFilePath());
        if (!file.open(QIODevice::ReadOnly)) {
            continue;
        }
        const QString chat = info.completeBaseName();
        QString label;
        eachLine(file, [&](QByteArrayView line) {
            // Most of a transcript is tool results: skipped before the words are looked for.
            const bool user = line.contains("\"type\":\"user\"");
            if (line.size() > MaxMessageLine || (!user && !line.contains("\"type\":\"assistant\""))) {
                return true;
            }
            const QLatin1StringView view(line.data(), line.size());
            const bool look = std::all_of(raw.cbegin(), raw.cend(), [&view](const QByteArray &w) {
                return view.contains(QLatin1StringView(w), Qt::CaseInsensitive);
            });
            if (!look && (!label.isEmpty() || !user)) {
                return true;
            }
            const std::optional<Entry> entry = entryOf(line);
            if (!entry) {
                return true;
            }
            const Message &message = entry->message;
            if (label.isEmpty() && message.fromUser) {
                label = firstLine(message.text, 60);
            }
            if (!look || (who == u"user"_s && !message.fromUser) || (who == u"agent"_s && message.fromUser)) {
                return true;
            }
            const bool all = std::all_of(words.cbegin(), words.cend(), [&message](const QString &word) {
                return message.text.contains(word, Qt::CaseInsensitive);
            });
            // Not the running turn's prompt, which may have the very words.
            if (!all || (chat == current && message.fromUser && !asked.isEmpty() && message.text.simplified().startsWith(asked))) {
                return true;
            }
            ++matches;
            chats.insert(chat);
            hits.append({chat, chat.left(8) + u':' + entry->uuid.left(8), entry->iso, message});
            if (hits.size() > limit) {
                hits.erase(std::min_element(hits.begin(), hits.end(), [](const Hit &a, const Hit &b) { return a.iso < b.iso; }));
            }
            return true;
        });
        labels.insert(chat, label);
    }
    if (files.isEmpty()) {
        return u"This project has no past chats to search: Claude keeps them in ~/.claude/projects, and other agents keep none."_s;
    }
    if (hits.isEmpty()) {
        return u"No message in this project's %1 chats has all of: %2."_s.arg(files.size()).arg(words.join(u", "_s));
    }
    std::stable_sort(hits.begin(), hits.end(), [](const Hit &a, const Hit &b) { return a.iso > b.iso; });
    QStringList found;
    qsizetype size = 0;
    for (const Hit &hit : std::as_const(hits)) {
        if (found.size() >= limit || size > MaxAnswerChars) {
            break;
        }
        const QString where = hit.chat == current ? u"this chat"_s : u"chat \"%1\""_s.arg(labels.value(hit.chat));
        const QString speaker = hit.message.fromUser ? u"The user"_s : hit.chat == current ? u"You"_s : u"The agent"_s;
        const QString item = u"- %1, %2, %3 [ref %4]:\n  %5"_s.arg(speaker, hit.message.when, where, hit.ref,
                                                                    excerpt(hit.message.text, words, ProjectExcerptChars));
        size += item.size();
        found << item;
    }
    QString head;
    if (searched < files.size()) {
        const qsizetype rest = files.size() - searched;
        head = u"The newest %1, newest first (from this project's %2; %3):"_s.arg(
            found.size() == 1 ? u"matching message"_s : u"%1 matching messages"_s.arg(found.size()),
            searched == 1 ? u"newest chat"_s : u"%1 newest chats"_s.arg(searched),
            rest == 1 ? u"the other chat can't hold newer ones, so it wasn't searched"_s
                      : u"the other %1 chats can't hold newer ones, so they weren't searched"_s.arg(rest));
    } else if (matches > found.size()) {
        head = u"%1 messages match, in %2 of this project's %3 chats; the newest %4:"_s.arg(matches).arg(chats.size()).arg(files.size()).arg(found.size());
    } else {
        head = u"%1 matching message%2, in %3 of this project's %4 chats, newest first:"_s.arg(matches)
                   .arg(matches == 1 ? QString() : u"s"_s)
                   .arg(chats.size())
                   .arg(files.size());
    }
    return head + u"\n"_s + found.join(u"\n"_s) + u"\nA whole message: chat_search with its ref."_s;
}

QString fullMessage(const QStringList &folders, const QString &ref)
{
    const QStringList parts = ref.trimmed().split(u':');
    if (parts.size() != 2 || parts.at(0).size() < 4 || parts.at(1).size() < 4) {
        return u"Give a ref as a search of the project's chats wrote it, e.g. be6d298c:9f3a2b1c."_s;
    }
    const QByteArray needle = "\"uuid\":\"" + parts.at(1).toLatin1();
    for (const QFileInfo &info : transcripts(folders)) {
        if (!info.completeBaseName().startsWith(parts.at(0))) {
            continue;
        }
        QFile file(info.absoluteFilePath());
        if (!file.open(QIODevice::ReadOnly)) {
            continue;
        }
        QString found;
        eachLine(file, [&](QByteArrayView line) {
            if (!line.contains(needle)) {
                return true;
            }
            const std::optional<Entry> entry = entryOf(line);
            if (!entry || !entry->uuid.startsWith(parts.at(1))) {
                return true;
            }
            QString text = entry->message.text;
            if (text.size() > MaxFullChars) {
                text = text.left(MaxFullChars) + u"\n… (cut at %1 characters)"_s.arg(MaxFullChars);
            }
            found = u"%1, %2, chat %3:\n%4"_s.arg(entry->message.fromUser ? u"The user"_s : u"The agent"_s, entry->message.when,
                                                 info.completeBaseName().left(8), text);
            return false;
        });
        if (!found.isEmpty()) {
            return found;
        }
    }
    return u"No message with ref %1 in this project's chats."_s.arg(ref.trimmed());
}

LastChat lastChat(const QString &folder, const QStringList &skip, int count)
{
    // Its end only: the last messages are there, and a transcript can be huge.
    constexpr qint64 TailBytes = 8 * 1024 * 1024;
    const QFileInfoList files = QDir(ClaudeSessions::projectDir(folder)).entryInfoList({u"*.jsonl"_s}, QDir::Files, QDir::Time);
    int tried = 0;
    for (const QFileInfo &info : files) {
        if (skip.contains(info.completeBaseName())) {
            continue;
        }
        if (++tried > 3) {
            break;
        }
        QFile file(info.absoluteFilePath());
        if (!file.open(QIODevice::ReadOnly)) {
            continue;
        }
        const qint64 from = qMax<qint64>(0, file.size() - TailBytes);
        file.seek(from);
        QByteArray data = file.readAll();
        if (from > 0) {
            data.remove(0, data.indexOf('\n') + 1); // a line cut in two
        }
        LastChat last{info.completeBaseName(), info.lastModified().toString(u"yyyy-MM-dd HH:mm"_s), {}};
        const QList<QByteArray> lines = data.split('\n');
        for (qsizetype i = lines.size() - 1; i >= 0 && last.messages.size() < count; --i) {
            if (const std::optional<Entry> entry = entryOf(lines.at(i))) {
                last.messages.prepend(entry->message);
            }
        }
        if (!last.messages.isEmpty()) {
            return last;
        }
    }
    return {};
}
}
