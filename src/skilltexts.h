#pragma once

#include <QDateTime>
#include <QString>
#include <QStringList>

#include <optional>

// The skills a Claude chat has loaded: Claude Code attaches their texts again
// after every compaction (`invoked_skills` in its transcript), and only a new
// chat drops them (measured 2026-12-24: 107,000 characters in one long chat).
namespace SkillTexts
{
struct Attached {
    QDateTime compacted; // when the compaction that brought them back was
    QStringList names; // the biggest first
    qint64 tokens = 0; // an estimate, about 4 characters a token; 0: none came back
};

// The newest compaction near the end of a Claude Code transcript (a session's
// .jsonl); nothing when there is none.
std::optional<Attached> fromTranscript(const QString &path);
}
