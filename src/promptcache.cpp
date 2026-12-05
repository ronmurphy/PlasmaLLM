#include "promptcache.h"

#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>

using namespace Qt::StringLiterals;

namespace PromptCache
{
namespace
{
// Enough for the last few requests, even after a large tool result; a chat's
// transcript can reach gigabytes, so only its end is read.
constexpr qint64 TailBytes = 1024 * 1024;
constexpr int DefaultTtl = 5 * 60; // Anthropic's own default
}

std::optional<State> fromTranscript(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return std::nullopt;
    }
    const qint64 start = qMax<qint64>(0, file.size() - TailBytes);
    file.seek(start);
    const QByteArray tail = file.readAll();
    // A line cut by the start is left out.
    const qsizetype first = start > 0 ? tail.indexOf('\n') + 1 : 0;

    std::optional<State> state;
    qsizetype end = tail.size();
    while (end > first) {
        const qsizetype from = qMax(first, tail.lastIndexOf('\n', end - 1) + 1);
        const QByteArrayView line = QByteArrayView(tail).sliced(from, end - from);
        end = from - 1;
        // Compacted after its last request (the compaction's own request
        // isn't written down as one).
        if (!state && line.contains("\"compact_boundary\"")) {
            const QJsonObject entry = QJsonDocument::fromJson(line.toByteArray()).object();
            const QDateTime when = QDateTime::fromString(entry.value(u"timestamp").toString(), Qt::ISODateWithMs);
            if (entry.value(u"subtype").toString() == u"compact_boundary"_s && when.isValid()) {
                return State{when, DefaultTtl, 0, true};
            }
        }
        // Cheap checks first: most lines are messages and tool results.
        if (!line.contains("\"usage\"") || !line.contains("\"assistant\"")) {
            continue;
        }
        const QJsonObject entry = QJsonDocument::fromJson(line.toByteArray()).object();
        // A subagent's requests have a cache of their own.
        if (entry.value(u"type").toString() != u"assistant"_s || entry.value(u"isSidechain").toBool()) {
            continue;
        }
        const QJsonObject usage = entry.value(u"message").toObject().value(u"usage").toObject();
        const qint64 read = usage.value(u"cache_read_input_tokens").toInteger();
        const qint64 written = usage.value(u"cache_creation_input_tokens").toInteger();
        const qint64 tokens = read + written + usage.value(u"input_tokens").toInteger();
        if (tokens <= 0) {
            continue; // the app's own placeholder replies, with no request
        }
        if (!state) {
            const QDateTime when = QDateTime::fromString(entry.value(u"timestamp").toString(), Qt::ISODateWithMs);
            if (!when.isValid()) {
                continue;
            }
            state = State{when, 0, tokens};
        }
        // Its TTL: what the newest request that wrote to the cache used.
        const QJsonObject creation = usage.value(u"cache_creation").toObject();
        if (creation.value(u"ephemeral_1h_input_tokens").toInteger() > 0) {
            state->ttlSeconds = 60 * 60;
            return state;
        }
        if (creation.value(u"ephemeral_5m_input_tokens").toInteger() > 0) {
            state->ttlSeconds = DefaultTtl;
            return state;
        }
    }
    if (state) {
        state->ttlSeconds = DefaultTtl;
    }
    return state;
}
}
