#include "workplaces.h"

#include <QDir>
#include <QRegularExpression>

using namespace Qt::StringLiterals;

namespace
{
QString absolute(const QString &path, const QString &base)
{
    QString p = path;
    if (p == u"~"_s || p.startsWith(u"~/"_s)) {
        p = QDir::homePath() + p.mid(1);
    } else if (p == u"$HOME"_s || p.startsWith(u"$HOME/"_s)) {
        p = QDir::homePath() + p.mid(5);
    } else if (p == u"${HOME}"_s || p.startsWith(u"${HOME}/"_s)) {
        p = QDir::homePath() + p.mid(7);
    }
    if (p.isEmpty() || p.contains(u'$') || p.contains(u'`')) {
        return {};
    }
    return QDir::cleanPath(QDir::isAbsolutePath(p) ? p : QDir(base).filePath(p));
}
} // namespace

void WorkPlaces::reset(const QString &tabFolder)
{
    m_places.clear();
    m_tracker = Git::Tracker();
    m_tracker.setTabFolder(tabFolder);
}

void WorkPlaces::edited(const QString &path)
{
    if (const QString p = absolute(path, tabFolder()); !p.isEmpty()) {
        add(p, true);
        m_tracker.edited(p);
    }
}

void WorkPlaces::commandRan(const QString &command)
{
    if (const QString dir = leadingCd(command, tabFolder()); !dir.isEmpty()) {
        add(dir, false);
        m_tracker.movedTo(dir);
    }
}

QList<WorkPlaces::Place> WorkPlaces::since(int mark) const
{
    QList<Place> out;
    for (const Place &place : m_places) {
        if (place.serial <= mark) {
            break;
        }
        out.append(place);
    }
    return out;
}

QString WorkPlaces::leadingCd(const QString &command, const QString &base)
{
    // cd, then one word (quoted or not), then the end or what joins commands.
    static const QRegularExpression cd(uR"re(^\s*cd\s+(?:'([^']*)'|"([^"$`]*)"|([^\s;&|'"()]+))\s*(?:$|&&|;|\n|\|\|))re"_s);
    const QRegularExpressionMatch m = cd.match(command);
    if (!m.hasMatch()) {
        return {};
    }
    const QString dir = m.captured(1) + m.captured(2) + m.captured(3);
    return dir == u"-"_s ? QString() : absolute(dir, base);
}

void WorkPlaces::add(const QString &path, bool edit)
{
    if (!m_places.isEmpty() && m_places.first().path == path && m_places.first().edit == edit) {
        return;
    }
    m_places.prepend(Place{path, edit, ++m_serial});
    while (m_places.size() > 500) {
        m_places.removeLast();
    }
}
