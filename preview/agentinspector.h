#pragma once

#include <QHash>
#include <QJsonObject>
#include <QList>
#include <QPointer>
#include <QRectF>
#include <QString>
#include <QStringList>
#include <functional>

class QAccessibleInterface;
class QLocalServer;
class QLocalSocket;
class QQuickItem;
class QQuickWindow;

// The test window's side of the agent's ui_* tools (plasmallm-preview
// --agent-tools SOCKET; the app's side is src/agenttestwindow.*). It answers
// requests on a local socket, one JSON object a line: {"id", "tool",
// "arguments"} in, {"id", "result"} out, the result being an MCP tool result
// (plus "png", a screenshot, which the app turns into an image for the model).
//
// The window's items are what a screen reader sees (Qt's accessibility tree,
// plus plain Text items and scrolling areas), in the shapes of TabDesk's
// tablet tools (tabLauncher's docs/agent-control.md, "Items" and "Locators"),
// so an agent learns one set of rules. Actions are the window's own mouse and
// key events, as a person's would be.
class AgentInspector : public QObject
{
    Q_OBJECT

public:
    explicit AgentInspector(const QString &socketName, QObject *parent = nullptr);
    bool listen();
    QString errorString() const;

private:
    using Reply = std::function<void(const QJsonObject &)>;

    struct Node {
        QString id;
        QString role;
        QString label;
        QString value;
        QString description;
        QString icon; // an icon-only item's icon, when it has no name
        QStringList state;
        QStringList actions;
        QString className;
        QRectF rect; // the part showing, in the window's coordinates
        int window = 0;
        QPointer<QQuickWindow> quickWindow;
        QPointer<QQuickItem> item;
        int parent = -1;
        QList<int> children;
    };
    struct Read {
        QList<Node> nodes;
        QList<int> roots; // one per window
        QList<QPointer<QQuickWindow>> windows;
        int indexOf(const QString &id) const;
    };
    struct Located {
        Node node;
        QJsonObject error; // set when nothing was found
        bool ok() const
        {
            return error.isEmpty();
        }
    };

    void onConnection();
    void onReadyRead(QLocalSocket *socket);
    void call(const QString &tool, const QJsonObject &arguments, const Reply &reply);

    Read read() const;
    void walk(Read &read, QQuickItem *item, int parent, const QRectF &clip, int window, const QHash<QObject *, QAccessibleInterface *> &accessible) const;
    int addNode(Read &read, Node node, int parent) const;
    QJsonObject itemJson(const Read &read, int index, int &budget) const;
    QJsonObject flatJson(const Node &node, bool whole = false) const;
    static bool matches(const Node &node, const QString &contains, const QString &role);
    Located locate(const QJsonValue &locator, bool idAllowed = true);

    QJsonObject screen(const QJsonObject &arguments);
    QJsonObject getItem(const QJsonObject &arguments);
    void tap(const QJsonObject &arguments, const Reply &reply);
    void type(const QJsonObject &arguments, const Reply &reply);
    QJsonObject scroll(const QJsonObject &arguments);
    QJsonObject key(const QJsonObject &arguments);
    void waitFor(const QJsonObject &arguments, const Reply &reply);

    QQuickWindow *mainWindow() const;
    static QString describe(const Node &node);

    QLocalServer *m_server = nullptr;
    QString m_socketName;
    Read m_last; // the last read: the one ids refer to
};
