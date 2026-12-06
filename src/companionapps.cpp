#include "companionapps.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJSEngine>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QStandardPaths>

using namespace Qt::StringLiterals;

namespace
{
constexpr int MaxTools = 64;
constexpr int MaxToolBytes = 16 * 1024;
constexpr int MaxListBytes = 256 * 1024;
constexpr int MaxDescription = 2000;
constexpr int MaxTitle = 100;
constexpr int MaxInstructions = 4000;

// The first sentence of a description, for Settings' list.
QString summaryOf(const QString &description)
{
    const QString text = description.simplified();
    static const QRegularExpression end(u"[.!?](\\s|$)"_s);
    const QRegularExpressionMatch match = end.match(text);
    const QString first = match.hasMatch() ? text.left(match.capturedStart() + 1) : text;
    return first.size() > 160 ? first.left(157) + u"…"_s : first;
}

QString withoutControls(const QString &text, bool keepLines)
{
    QString out;
    out.reserve(text.size());
    for (const QChar c : text) {
        if (c.category() == QChar::Other_Control && !(keepLines && (c == u'\n' || c == u'\t'))) {
            continue;
        }
        out.append(c);
    }
    return out;
}
}

CompanionApps::CompanionApps(QObject *parent)
    : QObject(parent)
{
    load();
}

CompanionApps *CompanionApps::instance()
{
    static CompanionApps *apps = new CompanionApps();
    return apps;
}

CompanionApps *CompanionApps::create(QQmlEngine *, QJSEngine *)
{
    CompanionApps *apps = instance();
    QJSEngine::setObjectOwnership(apps, QJSEngine::CppOwnership);
    return apps;
}

QString CompanionApps::filePath()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + u"/plasmallm/apps.json"_s;
}

QVariantList CompanionApps::apps() const
{
    QVariantList out;
    for (const App &app : m_apps) {
        QVariantList tools;
        for (const QJsonValue &v : app.tools) {
            const QJsonObject tool = v.toObject();
            tools.append(QVariantMap{{u"name"_s, tool.value(u"name").toString()}, {u"summary"_s, summaryOf(tool.value(u"description").toString())}});
        }
        out.append(QVariantMap{
            {u"kind"_s, app.kind},
            {u"name"_s, app.name},
            {u"device"_s, app.device},
            {u"connected"_s, m_connected.contains(app.kind)},
            {u"on"_s, app.on},
            {u"lastSeen"_s, app.lastSeen},
            {u"tools"_s, tools},
        });
    }
    return out;
}

const CompanionApps::App *CompanionApps::find(const QString &kind) const
{
    for (const App &app : m_apps) {
        if (app.kind == kind) {
            return &app;
        }
    }
    return nullptr;
}

void CompanionApps::remember(App app)
{
    app.lastSeen = QDateTime::currentDateTime();
    bool found = false;
    for (App &known : m_apps) {
        if (known.kind == app.kind) {
            app.on = known.on; // the user's choice stays
            app.firstSeen = known.firstSeen;
            known = app;
            found = true;
            break;
        }
    }
    if (!found) {
        app.on = true; // the app asked the user before offering them
        app.firstSeen = app.lastSeen;
        m_apps.append(app);
    }
    save();
    Q_EMIT appsChanged();
}

void CompanionApps::setConnected(const QString &kind, bool connected)
{
    if (connected == m_connected.contains(kind)) {
        return;
    }
    if (connected) {
        m_connected.insert(kind);
    } else {
        m_connected.remove(kind);
    }
    Q_EMIT appsChanged();
}

void CompanionApps::setOn(const QString &kind, bool on)
{
    for (App &app : m_apps) {
        if (app.kind == kind && app.on != on) {
            app.on = on;
            save();
            Q_EMIT appsChanged();
            if (!on) {
                Q_EMIT appTurnedOff(kind);
            }
            return;
        }
    }
}

void CompanionApps::forget(const QString &kind)
{
    const qsizetype removed = m_apps.removeIf([&kind](const App &app) {
        return app.kind == kind;
    });
    if (removed) {
        save();
        Q_EMIT appsChanged();
        Q_EMIT appTurnedOff(kind);
    }
}

QString CompanionApps::kindProblem(const QString &kind)
{
    // With "mcp__" and "__" around it, and a tool name of up to 40, a tool's
    // name stays within the 64 characters the API takes.
    static const QRegularExpression pattern(u"^[a-z][a-z0-9_]{1,15}$"_s);
    if (!pattern.match(kind).hasMatch() || kind.contains(u"__"_s) || kind.endsWith(u'_')) {
        return u"a kind is 2 to 16 small letters, digits or single _, starting with a letter"_s;
    }
    // The tablet's and Plasma LLM's own servers (and names an approval's
    // check would take for the tablet's).
    if (kind.startsWith(u"tablet"_s) || kind.startsWith(u"plasmallm"_s)) {
        return u"“%1” is Plasma LLM's own"_s.arg(kind);
    }
    return {};
}

QJsonArray CompanionApps::usableTools(const QJsonArray &tools, QStringList *dropped)
{
    static const QRegularExpression namePattern(u"^[A-Za-z0-9_-]{1,40}$"_s);
    static const QStringList hints{u"readOnlyHint"_s, u"destructiveHint"_s, u"idempotentHint"_s, u"openWorldHint"_s};
    const auto drop = [dropped](const QString &line) {
        if (dropped) {
            dropped->append(line);
        }
    };
    QJsonArray out;
    QSet<QString> names;
    qsizetype total = 0;
    for (const QJsonValue &v : tools) {
        const QJsonObject given = v.toObject();
        const QString name = given.value(u"name").toString();
        if (!namePattern.match(name).hasMatch()) {
            drop(u"a tool whose name isn't 1 to 40 letters, digits, _ or -"_s);
            continue;
        }
        if (names.contains(name)) {
            drop(u"%1 (listed twice)"_s.arg(name));
            continue;
        }
        if (out.size() >= MaxTools) {
            drop(u"%1 (more than %2 tools)"_s.arg(name).arg(MaxTools));
            continue;
        }
        QJsonObject schema = given.value(u"inputSchema").toObject();
        if (!given.contains(u"inputSchema"_s)) {
            schema = QJsonObject{{u"type"_s, u"object"_s}};
        }
        if (schema.value(u"type").toString() != u"object"_s) {
            drop(u"%1 (its inputSchema isn't an object's)"_s.arg(name));
            continue;
        }
        QJsonObject tool{{u"name"_s, name}, {u"inputSchema"_s, schema}};
        if (const QString title = withoutControls(given.value(u"title").toString(), false).simplified(); !title.isEmpty()) {
            tool.insert(u"title"_s, title.left(MaxTitle));
        }
        QString description = withoutControls(given.value(u"description").toString(), true).trimmed();
        if (description.size() > MaxDescription) {
            description = description.left(MaxDescription - 2) + u" …"_s;
        }
        if (!description.isEmpty()) {
            tool.insert(u"description"_s, description);
        }
        const QJsonObject annotations = given.value(u"annotations").toObject();
        QJsonObject kept;
        for (const QString &hint : hints) {
            if (annotations.value(hint).isBool()) {
                kept.insert(hint, annotations.value(hint));
            }
        }
        if (const QString title = annotations.value(u"title").toString().simplified(); !title.isEmpty()) {
            kept.insert(u"title"_s, title.left(MaxTitle));
        }
        if (!kept.isEmpty()) {
            tool.insert(u"annotations"_s, kept);
        }
        // Only what Plasma LLM reads: how long a call may take.
        const QJsonObject meta = given.value(u"_meta").toObject();
        QJsonObject timing;
        if (const int ms = meta.value(u"io.github.plasmallm/longest_ms").toInt(); ms > 0) {
            timing.insert(u"io.github.plasmallm/longest_ms"_s, ms);
        }
        if (const QString plus = meta.value(u"io.github.plasmallm/plus_argument").toString(); !plus.isEmpty() && plus.size() <= 64) {
            timing.insert(u"io.github.plasmallm/plus_argument"_s, plus);
        }
        if (!timing.isEmpty()) {
            tool.insert(u"_meta"_s, timing);
        }
        const qsizetype bytes = QJsonDocument(tool).toJson(QJsonDocument::Compact).size();
        if (bytes > MaxToolBytes) {
            drop(u"%1 (over 16 KB)"_s.arg(name));
            continue;
        }
        if (total + bytes > MaxListBytes) {
            drop(u"%1 (the list is over 256 KB)"_s.arg(name));
            continue;
        }
        total += bytes;
        names.insert(name);
        out.append(tool);
    }
    return out;
}

QString CompanionApps::usableInstructions(const QString &text)
{
    QString out = withoutControls(text, true).trimmed();
    if (out.size() > MaxInstructions) {
        // At a line's end when there's one near.
        const qsizetype cut = out.lastIndexOf(u'\n', MaxInstructions - 2);
        out = out.left(cut > MaxInstructions / 2 ? cut : MaxInstructions - 2).trimmed() + u"\n…"_s;
    }
    return out;
}

void CompanionApps::load()
{
    QFile file(filePath());
    if (!file.open(QIODevice::ReadOnly)) {
        return;
    }
    const QJsonArray apps = QJsonDocument::fromJson(file.readAll()).object().value(u"apps").toArray();
    for (const QJsonValue &v : apps) {
        const QJsonObject o = v.toObject();
        App app;
        app.kind = o.value(u"kind").toString();
        if (!kindProblem(app.kind).isEmpty() || find(app.kind)) {
            continue;
        }
        app.name = o.value(u"name").toString();
        app.device = o.value(u"device").toString();
        app.serverId = o.value(u"serverId").toString();
        app.version = o.value(u"version").toString();
        // Checked again, in case the file was edited by hand.
        app.tools = usableTools(o.value(u"tools").toArray());
        app.instructions = usableInstructions(o.value(u"instructions").toString());
        app.on = o.value(u"on").toBool(true);
        app.firstSeen = QDateTime::fromString(o.value(u"firstSeen").toString(), Qt::ISODate);
        app.lastSeen = QDateTime::fromString(o.value(u"lastSeen").toString(), Qt::ISODate);
        m_apps.append(app);
    }
}

void CompanionApps::save() const
{
    QJsonArray apps;
    for (const App &app : m_apps) {
        apps.append(QJsonObject{
            {u"kind"_s, app.kind},
            {u"name"_s, app.name},
            {u"device"_s, app.device},
            {u"serverId"_s, app.serverId},
            {u"version"_s, app.version},
            {u"tools"_s, app.tools},
            {u"instructions"_s, app.instructions},
            {u"on"_s, app.on},
            {u"firstSeen"_s, app.firstSeen.toString(Qt::ISODate)},
            {u"lastSeen"_s, app.lastSeen.toString(Qt::ISODate)},
        });
    }
    QDir().mkpath(QFileInfo(filePath()).absolutePath());
    QSaveFile file(filePath());
    if (file.open(QIODevice::WriteOnly)) {
        file.write(QJsonDocument(QJsonObject{{u"apps"_s, apps}}).toJson());
        file.commit();
    }
}
