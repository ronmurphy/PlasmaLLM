#include "skilltexts.h"

#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace SkillTexts
{
namespace
{
// Read just after a compaction, whose lines are then near the end; the skills'
// line alone was 220 KB.
constexpr qint64 TailBytes = 4 * 1024 * 1024;
}

std::optional<Attached> fromTranscript(const QString &path)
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

    Attached found;
    bool haveSkills = false;
    qsizetype end = tail.size();
    while (end > first) {
        const qsizetype from = qMax(first, tail.lastIndexOf('\n', end - 1) + 1);
        const QByteArrayView line = QByteArrayView(tail).sliced(from, end - from);
        end = from - 1;
        const bool boundary = line.contains("\"compact_boundary\"");
        if (!boundary && (haveSkills || !line.contains("\"invoked_skills\""))) {
            continue;
        }
        const QJsonObject entry = QJsonDocument::fromJson(line.toByteArray()).object();
        if (entry.value(u"isSidechain").toBool()) {
            continue; // a subagent's
        }
        if (boundary && entry.value(u"subtype").toString() == u"compact_boundary"_s) {
            found.compacted = QDateTime::fromString(entry.value(u"timestamp").toString(), Qt::ISODateWithMs);
            return found.compacted.isValid() ? std::optional(found) : std::nullopt;
        }
        const QJsonObject attachment = entry.value(u"attachment").toObject();
        if (haveSkills || attachment.value(u"type").toString() != u"invoked_skills"_s) {
            continue; // a message that only mentions them
        }
        haveSkills = true;
        QList<std::pair<qint64, QString>> skills;
        qint64 characters = 0;
        for (const QJsonValue &value : attachment.value(u"skills").toArray()) {
            const QJsonObject skill = value.toObject();
            const qint64 size = skill.value(u"content").toString().size();
            characters += size;
            skills.append({size, skill.value(u"name").toString()});
        }
        std::stable_sort(skills.begin(), skills.end(), [](const auto &a, const auto &b) {
            return a.first > b.first;
        });
        for (const auto &skill : std::as_const(skills)) {
            found.names << skill.second;
        }
        found.tokens = characters / 4;
    }
    return std::nullopt;
}
}
