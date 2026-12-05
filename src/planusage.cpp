#include "planusage.h"

#include <QCoreApplication>
#include <cmath>

using namespace Qt::StringLiterals;

PlanUsage *PlanUsage::instance()
{
    static PlanUsage *usage = new PlanUsage(QCoreApplication::instance());
    return usage;
}

void PlanUsage::update(const QJsonObject &rateLimit)
{
    const QJsonObject windows = rateLimit.value(u"unifiedWindows").toObject();
    QVariantMap values;
    // utilization is a fraction (0.12 for 12 %); resetsAt is in seconds.
    const auto take = [&values, &windows](const QString &window, const QString &key) {
        const QJsonObject data = windows.value(window).toObject();
        if (!data.value(u"utilization").isDouble()) {
            return;
        }
        values.insert(key, int(std::lround(data.value(u"utilization").toDouble() * 100)));
        if (data.value(u"resetsAt").isDouble()) {
            values.insert(key + u"ResetsAt"_s, qint64(data.value(u"resetsAt").toDouble()) * 1000);
        }
    };
    take(u"five_hour"_s, u"session"_s);
    take(u"seven_day"_s, u"week"_s);
    if (values.isEmpty() || values == m_values) {
        return;
    }
    m_values = values;
    Q_EMIT changed();
}
