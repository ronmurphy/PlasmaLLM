#pragma once

#include <QJsonObject>
#include <QObject>
#include <QVariantMap>

// How much of the Claude plan's limits is used, as claude.ai's usage page shows
// it: the 5-hour session and the week, for all of the account's Claude use.
// Claude's adapter sends it with its usage updates
// (_meta["_claude/rateLimit"].unifiedWindows); one store for every tab, since
// it is the account's, not a chat's.
class PlanUsage : public QObject
{
    Q_OBJECT
public:
    static PlanUsage *instance();

    // {session, sessionResetsAt, week, weekResetsAt}: percentages (0-100+) and
    // reset times in ms since the epoch; a window not reported is left out.
    // Empty until a Claude reported it.
    QVariantMap values() const
    {
        return m_values;
    }
    // From an update's _meta["_claude/rateLimit"]; ignores one without windows.
    void update(const QJsonObject &rateLimit);

Q_SIGNALS:
    void changed();

private:
    using QObject::QObject;
    QVariantMap m_values;
};
