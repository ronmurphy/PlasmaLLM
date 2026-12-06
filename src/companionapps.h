#pragma once

#include <QDateTime>
#include <QJsonArray>
#include <QObject>
#include <QSet>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

class QJSEngine;
class QQmlEngine;

// The apps on the user's devices that offered the agent their own tools
// (companion protocol 34, src/phoneapps.cpp), remembered between runs so a
// chat that starts before the device reconnects still lists them: each app's
// tools and its MCP instructions as last read, and whether the user turned
// it off. Settings → Phone and tablet shows them; there the user turns one
// off or forgets it. The app asked the user itself before offering them.
class CompanionApps : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

    // For Settings: [{kind, name, device, connected, on, lastSeen, tools:
    // [{name, summary}]}], in the order they first came.
    Q_PROPERTY(QVariantList apps READ apps NOTIFY appsChanged)

public:
    struct App {
        QString kind; // its MCP server's name towards the agent, e.g. "characters"
        QString name; // the app's, as it declared it
        QString device; // the device it was last on
        QString serverId;
        QString version; // of its tool list, as it declared it (may be empty)
        QJsonArray tools; // checked (usableTools)
        QString instructions; // checked (usableInstructions)
        bool on = true;
        QDateTime firstSeen;
        QDateTime lastSeen;
    };

    static CompanionApps *instance();
    // QML's, the same one.
    static CompanionApps *create(QQmlEngine *, QJSEngine *);

    QVariantList apps() const;
    const QList<App> &all() const
    {
        return m_apps;
    }
    const App *find(const QString &kind) const;
    // Keeps what was read, and whether it was on; saved at once.
    void remember(App app);
    bool isConnected(const QString &kind) const
    {
        return m_connected.contains(kind);
    }
    void setConnected(const QString &kind, bool connected);

    Q_INVOKABLE void setOn(const QString &kind, bool on);
    // Gone until the app offers its tools again.
    Q_INVOKABLE void forget(const QString &kind);

    // What an app may send. Empty when `kind` is usable.
    static QString kindProblem(const QString &kind);
    // The tools as the agent gets them: at most 64, each with a plain name
    // (with "mcp__<kind>__" it stays within the API's 64 characters), an
    // object's inputSchema, a description cut at 2000 characters and no more
    // than 16 KB; only the annotations MCP defines, and of `_meta` only the
    // timing keys (io.github.plasmallm/longest_ms, …/plus_argument). What
    // was left out goes in `dropped`, a line each.
    static QJsonArray usableTools(const QJsonArray &tools, QStringList *dropped = nullptr);
    // At most 4000 characters, without control characters.
    static QString usableInstructions(const QString &text);
    // ~/.local/share/plasmallm/apps.json
    static QString filePath();

Q_SIGNALS:
    void appsChanged();
    // Turned off or forgotten: calls running end.
    void appTurnedOff(const QString &kind);

private:
    explicit CompanionApps(QObject *parent = nullptr);
    void load();
    void save() const;

    QList<App> m_apps;
    QSet<QString> m_connected;
};
