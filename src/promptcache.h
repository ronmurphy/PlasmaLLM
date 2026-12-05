#pragma once

#include <QDateTime>
#include <QString>

#include <optional>

// A Claude chat's prompt cache (TASKLIST item 60). Each request re-sends the
// whole chat; what's unchanged since the last one is read from Anthropic's
// cache at about a tenth of the price, and every request keeps it for one
// more TTL (an hour on a Claude plan, five minutes by default with an API
// key). Once it's gone, the next request writes the whole chat again at 1.25
// to 2 times the price. Claude Code's transcript says when the last request
// was, how many tokens it held and which TTL it used, so the app can show it
// and compact a big chat while its cache is still warm.
namespace PromptCache
{
struct State {
    QDateTime lastUse; // the last request's time
    int ttlSeconds = 0; // how long its cache lasts after that
    qint64 tokens = 0; // the chat that request sent: read, written and new
    // Compacted since that request: the next one sends only the summary, so
    // what the cache holds no longer matters (tokens is 0).
    bool compacted = false;
    QDateTime coldAt() const { return lastUse.addSecs(ttlSeconds); }
};

// From the end of a Claude Code transcript (a session's .jsonl); nothing when
// it has no request with usage near its end.
std::optional<State> fromTranscript(const QString &path);
}
