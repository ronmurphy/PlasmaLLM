#include "agentinspector.h"

#include <QAccessible>
#include <QBuffer>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QHash>
#include <QImage>
#include <QInputMethodEvent>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeySequence>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMetaEnum>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QStyleHints>
#include <QTest>
#include <QTextDocument>
#include <QTextDocumentFragment>
#include <QTimer>

#include <memory>

using namespace Qt::StringLiterals;

namespace
{
constexpr int MaxItems = 400; // in one read's answer, as TabDesk's
constexpr int CutAt = 100; // longer text ends in " […]"
constexpr int MaxListed = 10; // items named in not_found, ambiguous, found
constexpr int MaxTypedText = 2000;
constexpr int FocusWaitMs = 1500;
constexpr int PollMs = 250;
constexpr int MaxWaitMs = 15000;
constexpr int MaxAccessibleNodes = 20000; // a runaway tree stops here

QJsonObject textResult(const QString &text)
{
    return {{u"content"_s, QJsonArray{QJsonObject{{u"type"_s, u"text"_s}, {u"text"_s, text}}}}};
}

// TabDesk's error codes: not_found, ambiguous, stale, bad_arguments, focus,
// not_editable, not_scrollable, outside, failed.
QJsonObject errorResult(const QString &code, const QString &text)
{
    QJsonObject result = textResult(code + u": "_s + text);
    result.insert(u"isError"_s, true);
    result.insert(u"_meta"_s, QJsonObject{{u"dev.plasmallm/error"_s, code}});
    return result;
}

// Compact JSON with an item's keys in reading order (id, role, label, …,
// children last), where QJsonDocument would sort them.
QString compact(const QJsonValue &value)
{
    static const QStringList order{u"id"_s,     u"title"_s,      u"type"_s,       u"role"_s,        u"label"_s,       u"value"_s,
                                   u"description"_s, u"icon"_s,  u"state"_s,      u"bounds"_s,      u"window"_s,      u"parent"_s,
                                   u"child_count"_s, u"actions"_s, u"qml_type"_s, u"object_name"_s, u"declared_in"_s, u"scroll"_s,
                                   u"width"_s,  u"height"_s,     u"windows"_s,    u"screenshot"_s,  u"found"_s,       u"more_matches"_s,
                                   u"omitted_children"_s, u"items"_s, u"children"_s};
    if (value.isObject()) {
        const QJsonObject object = value.toObject();
        QStringList keys = object.keys();
        std::stable_sort(keys.begin(), keys.end(), [](const QString &a, const QString &b) {
            const qsizetype ra = order.indexOf(a) < 0 ? order.size() - 3 : order.indexOf(a);
            const qsizetype rb = order.indexOf(b) < 0 ? order.size() - 3 : order.indexOf(b);
            return ra < rb;
        });
        QStringList parts;
        for (const QString &key : std::as_const(keys)) {
            parts << compact(QJsonValue(key)) + u':' + compact(object.value(key));
        }
        return u'{' + parts.join(u',') + u'}';
    }
    if (value.isArray()) {
        QStringList parts;
        for (const QJsonValue &item : value.toArray()) {
            parts << compact(item);
        }
        return u'[' + parts.join(u',') + u']';
    }
    const QString wrapped = QString::fromUtf8(QJsonDocument(QJsonArray{value}).toJson(QJsonDocument::Compact));
    return wrapped.mid(1, wrapped.size() - 2);
}

QString cut(const QString &text)
{
    return text.size() > CutAt ? text.left(CutAt) + u" […]"_s : text;
}

// Arguments the tool doesn't know are refused, so a misspelt one isn't
// silently ignored.
QString unknownArguments(const QJsonObject &arguments, const QStringList &known)
{
    QStringList unknown;
    for (auto it = arguments.begin(); it != arguments.end(); ++it) {
        if (!known.contains(it.key())) {
            unknown << it.key();
        }
    }
    if (unknown.isEmpty()) {
        return {};
    }
    return u"Unknown argument%1 %2; this tool takes %3."_s.arg(unknown.size() == 1 ? QString() : u"s"_s,
                                                                unknown.join(u", "_s),
                                                                known.isEmpty() ? u"none"_s : known.join(u", "_s));
}

bool isA(const QObject *object, const char *className)
{
    return object && object->inherits(className);
}

// A QML type's class is "Button_QMLTYPE_64": the name is what QML files use.
QString qmlTypeName(const QObject *object)
{
    QString name = QString::fromLatin1(object->metaObject()->className());
    const qsizetype at = name.indexOf(u"_QMLTYPE_"_s);
    if (at > 0) {
        name.truncate(at);
    }
    const qsizetype at2 = name.indexOf(u"_QML_"_s);
    if (at2 > 0) {
        name.truncate(at2);
    }
    return name;
}

QString roleName(QAccessible::Role role, QAccessible::State state)
{
    switch (role) {
    case QAccessible::Button:
    case QAccessible::ButtonMenu:
    case QAccessible::ButtonDropDown:
    case QAccessible::ButtonDropGrid:
        return u"button"_s;
    case QAccessible::CheckBox:
        return u"checkbox"_s;
    case QAccessible::RadioButton:
        return u"radio"_s;
    case QAccessible::StaticText:
        return u"text"_s;
    case QAccessible::EditableText:
        return state.readOnly ? u"text"_s : u"text_field"_s;
    case QAccessible::Graphic:
        return u"image"_s;
    case QAccessible::PageTab:
        return u"tab"_s;
    case QAccessible::PageTabList:
        return u"tab_list"_s;
    case QAccessible::List:
        return u"list"_s;
    case QAccessible::ListItem:
    case QAccessible::TreeItem:
        return u"item"_s;
    case QAccessible::ComboBox:
        return u"combobox"_s;
    case QAccessible::MenuItem:
        return u"menu_item"_s;
    case QAccessible::PopupMenu:
        return u"menu"_s;
    case QAccessible::ProgressBar:
        return u"progress"_s;
    case QAccessible::ScrollBar:
        return u"scrollbar"_s;
    case QAccessible::Link:
        return u"link"_s;
    case QAccessible::Window:
        return u"window"_s;
    case QAccessible::Client:
    case QAccessible::Pane:
    case QAccessible::Grouping:
    case QAccessible::Section:
    case QAccessible::Form:
        return u"view"_s;
    default:
        break;
    }
    const char *key = QMetaEnum::fromType<QAccessible::Role>().valueToKey(role);
    return key ? QString::fromLatin1(key).toLower() : u"role_%1"_s.arg(int(role));
}

// The Flickable an item scrolls with: itself, or a ScrollView's contentItem.
QQuickItem *flickableOf(QQuickItem *item)
{
    if (isA(item, "QQuickFlickable")) {
        return item;
    }
    if (isA(item, "QQuickScrollView")) {
        auto *content = qobject_cast<QQuickItem *>(item->property("contentItem").value<QObject *>());
        if (isA(content, "QQuickFlickable")) {
            return content;
        }
    }
    return nullptr;
}

struct ScrollRange {
    double min = 0;
    double max = 0;
    double at = 0;
    double page = 0;
    bool any() const
    {
        return max - min > 1;
    }
};

ScrollRange scrollRange(QQuickItem *flickable, bool vertical)
{
    ScrollRange range;
    if (!flickable) {
        return range;
    }
    const char *origin = vertical ? "originY" : "originX";
    const char *before = vertical ? "topMargin" : "leftMargin";
    const char *after = vertical ? "bottomMargin" : "rightMargin";
    const char *content = vertical ? "contentHeight" : "contentWidth";
    range.page = vertical ? flickable->height() : flickable->width();
    range.min = flickable->property(origin).toDouble() - flickable->property(before).toDouble();
    range.max = qMax(range.min,
                     flickable->property(origin).toDouble() + flickable->property(content).toDouble() + flickable->property(after).toDouble()
                         - range.page);
    range.at = flickable->property(vertical ? "contentY" : "contentX").toDouble();
    return range;
}

bool canScroll(QQuickItem *flickable)
{
    return flickable && (scrollRange(flickable, true).any() || scrollRange(flickable, false).any());
}

bool isTextField(QQuickItem *item)
{
    return (isA(item, "QQuickTextInput") || isA(item, "QQuickTextEdit")) && !item->property("readOnly").toBool();
}

// A TextEdit's whole text without its formatting (rich text's "text" is HTML).
QString plainText(QQuickItem *item)
{
    if (isA(item, "QQuickTextEdit")) {
        QString text;
        QMetaObject::invokeMethod(item, "getText", Q_RETURN_ARG(QString, text), Q_ARG(int, 0), Q_ARG(int, item->property("length").toInt()));
        return text;
    }
    return item->property("text").toString();
}

// An icon-only button's name: its tooltip (ToolTip.text, an attached object
// that is the item's child), else its icon's name.
QString toolTipOf(QQuickItem *item)
{
    const QList<QObject *> children = item->children();
    for (QObject *child : children) {
        if (isA(child, "QQuickToolTipAttached")) {
            return child->property("text").toString().simplified();
        }
    }
    return {};
}

QString iconNameOf(QQuickItem *item)
{
    const QVariant icon = item->property("icon");
    const QMetaObject *meta = icon.metaType().metaObject();
    // Only a gadget (QQuickIcon) can be read in place: an `icon` that is an
    // object pointer has a metaObject too, and reading that as a gadget crashed.
    if (!icon.isValid() || !meta || !icon.metaType().flags().testFlag(QMetaType::IsGadget)) {
        return {};
    }
    const int name = meta->indexOfProperty("name");
    return name < 0 ? QString() : meta->property(name).readOnGadget(icon.constData()).toString();
}

// Where an item was declared, relative to the source folder.
QString declaredIn(QQuickItem *item)
{
    const QQmlContext *context = QQmlEngine::contextForObject(item);
    if (!context || !context->baseUrl().isLocalFile()) {
        return {};
    }
    return QDir(QStringLiteral(PLASMALLM_SOURCE_DIR)).relativeFilePath(context->baseUrl().toLocalFile());
}

QString plural(int n, const QString &one, const QString &many)
{
    return u"%1 %2"_s.arg(n).arg(n == 1 ? one : many);
}
}

AgentInspector::AgentInspector(const QString &socketName, QObject *parent)
    : QObject(parent)
    , m_socketName(socketName)
{
}

bool AgentInspector::listen()
{
    QLocalServer::removeServer(m_socketName);
    m_server = new QLocalServer(this);
    m_server->setSocketOptions(QLocalServer::UserAccessOption);
    connect(m_server, &QLocalServer::newConnection, this, &AgentInspector::onConnection);
    return m_server->listen(m_socketName);
}

QString AgentInspector::errorString() const
{
    return m_server ? m_server->errorString() : QString();
}

void AgentInspector::onConnection()
{
    while (QLocalSocket *socket = m_server->nextPendingConnection()) {
        connect(socket, &QLocalSocket::readyRead, this, [this, socket] {
            onReadyRead(socket);
        });
        connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
    }
}

void AgentInspector::onReadyRead(QLocalSocket *socket)
{
    while (socket->canReadLine()) {
        const QJsonObject request = QJsonDocument::fromJson(socket->readLine()).object();
        const QJsonValue id = request.value(u"id"_s);
        const QPointer<QLocalSocket> guard(socket);
        call(request.value(u"tool"_s).toString(), request.value(u"arguments"_s).toObject(), [guard, id](const QJsonObject &result) {
            if (guard) {
                guard->write(QJsonDocument(QJsonObject{{u"id"_s, id}, {u"result"_s, result}}).toJson(QJsonDocument::Compact) + '\n');
                guard->flush();
            }
        });
    }
}

void AgentInspector::call(const QString &tool, const QJsonObject &arguments, const Reply &reply)
{
    if (tool == u"screen") {
        reply(screen(arguments));
    } else if (tool == u"get_item") {
        reply(getItem(arguments));
    } else if (tool == u"tap") {
        tap(arguments, reply);
    } else if (tool == u"type") {
        type(arguments, reply);
    } else if (tool == u"scroll") {
        reply(scroll(arguments));
    } else if (tool == u"key") {
        reply(key(arguments));
    } else if (tool == u"wait_for") {
        waitFor(arguments, reply);
    } else if (tool == u"quit") {
        reply(textResult(u"Closing."_s));
        QTimer::singleShot(0, qApp, &QCoreApplication::quit);
    } else {
        reply(errorResult(u"bad_arguments"_s, u"No tool \"%1\"."_s.arg(tool)));
    }
}

// ---- Reading the window -------------------------------------------------

int AgentInspector::Read::indexOf(const QString &id) const
{
    for (int i = 0; i < nodes.size(); ++i) {
        if (nodes.at(i).id == id) {
            return i;
        }
    }
    return -1;
}

QQuickWindow *AgentInspector::mainWindow() const
{
    for (QWindow *window : QGuiApplication::topLevelWindows()) {
        if (auto *quick = qobject_cast<QQuickWindow *>(window); quick && quick->isVisible()) {
            return quick;
        }
    }
    return nullptr;
}

AgentInspector::Read AgentInspector::read() const
{
    Read read;
    for (QWindow *window : QGuiApplication::topLevelWindows()) {
        auto *quick = qobject_cast<QQuickWindow *>(window);
        if (!quick || !quick->isVisible() || quick->width() <= 0) {
            continue;
        }
        const int index = read.windows.size();
        read.windows << quick;

        // What a screen reader would list (controls, labels, fields, text
        // edits): the rest of the items are layout.
        QHash<QObject *, QAccessibleInterface *> accessible;
        QList<QAccessibleInterface *> queue{QAccessible::queryAccessibleInterface(quick)};
        while (!queue.isEmpty() && accessible.size() < MaxAccessibleNodes) {
            QAccessibleInterface *iface = queue.takeFirst();
            if (!iface || !iface->isValid()) {
                continue;
            }
            if (iface->object() && iface->object() != quick) {
                accessible.insert(iface->object(), iface);
            }
            for (int i = 0; i < iface->childCount(); ++i) {
                queue << iface->child(i);
            }
        }

        Node root;
        root.id = QString::number(index);
        root.role = u"window"_s;
        root.label = quick->title();
        root.rect = QRectF(0, 0, quick->width(), quick->height());
        root.window = index;
        root.quickWindow = quick;
        root.item = quick->contentItem();
        root.className = qmlTypeName(quick);
        if (quick->isActive()) {
            root.state << u"focused"_s;
        }
        const int rootIndex = addNode(read, root, -1);
        read.roots << rootIndex;
        const QList<QQuickItem *> top = quick->contentItem()->childItems();
        for (QQuickItem *child : top) {
            walk(read, child, rootIndex, root.rect, index, accessible);
        }
    }
    return read;
}

int AgentInspector::addNode(Read &read, Node node, int parent) const
{
    if (parent >= 0) {
        node.parent = parent;
        node.id = read.nodes.at(parent).id + u'.' + QString::number(read.nodes.at(parent).children.size());
    }
    read.nodes << node;
    const int index = read.nodes.size() - 1;
    if (parent >= 0) {
        read.nodes[parent].children << index;
    }
    return index;
}

void AgentInspector::walk(Read &read, QQuickItem *item, int parent, const QRectF &clip, int window, const QHash<QObject *, QAccessibleInterface *> &accessible) const
{
    if (!item->isVisible() || item->opacity() <= 0.01) {
        return;
    }
    const QRectF scene = item->mapRectToScene(QRectF(0, 0, item->width(), item->height()));
    const QRectF shown = scene & clip;
    const QRectF childClip = item->clip() ? shown : clip;

    Node node;
    QAccessibleInterface *iface = accessible.value(item);
    QQuickItem *flickable = nullptr;
    if (iface) {
        const QAccessible::State state = iface->state();
        if (state.invisible) {
            return;
        }
        node.role = roleName(iface->role(), state);
        node.label = iface->text(QAccessible::Name).trimmed();
        node.value = state.passwordEdit ? QString() : iface->text(QAccessible::Value);
        if (isA(item, "QQuickTextEdit") && !state.passwordEdit) {
            node.value = plainText(item);
        }
        if (node.value == node.label) {
            node.value.clear();
        }
        if (Qt::mightBeRichText(node.label)) {
            node.label = QTextDocumentFragment::fromHtml(node.label).toPlainText().trimmed();
        }
        node.description = iface->text(QAccessible::Description).trimmed();
        if (node.label.isEmpty() && node.role == u"text_field") {
            node.label = item->property("placeholderText").toString().simplified();
        }
        if (state.focused || item->hasActiveFocus()) {
            node.state << u"focused"_s;
        }
        if (state.checkable) {
            node.state << (state.checked ? u"checked"_s : u"unchecked"_s);
        }
        if (state.selected) {
            node.state << u"selected"_s;
        }
        if (state.expandable) {
            node.state << (state.expanded ? u"expanded"_s : u"collapsed"_s);
        }
        if (state.pressed) {
            node.state << u"pressed"_s;
        }
        if (state.disabled || !item->isEnabled()) {
            node.state << u"disabled"_s;
        }
        if (state.editable && !state.readOnly && node.role == u"text_field") {
            node.state << u"editable"_s;
        }
        if (state.passwordEdit) {
            node.state << u"password"_s;
        }
        if (QAccessibleActionInterface *actions = iface->actionInterface()) {
            node.actions = actions->actionNames();
            if (node.actions.contains(QAccessibleActionInterface::pressAction()) || node.actions.contains(QAccessibleActionInterface::toggleAction())) {
                node.state.prepend(u"clickable"_s);
            }
        }
        flickable = flickableOf(item);
        if (canScroll(flickable)) {
            node.state << u"scrollable"_s;
        }
    } else if (isA(item, "QQuickText")) {
        // Plain Text isn't in the accessibility tree, but people read it.
        node.role = u"text"_s;
        node.label = item->property("text").toString().trimmed();
        if (Qt::mightBeRichText(node.label)) {
            node.label = QTextDocumentFragment::fromHtml(node.label).toPlainText().trimmed();
        }
        if (node.label.isEmpty()) {
            return;
        }
    } else if (isA(item, "QQuickFlickable") && canScroll(item) && !(read.nodes.at(parent).item && flickableOf(read.nodes.at(parent).item) == item)) {
        node.role = u"scroll"_s;
        node.state << u"scrollable"_s;
    } else {
        // Layout only: its items belong to the parent's node.
        const QList<QQuickItem *> children = item->childItems();
        for (QQuickItem *child : children) {
            walk(read, child, parent, childClip, window, accessible);
        }
        return;
    }

    // A control's own text item (a button's label, a field's hint) says
    // nothing more than the control does.
    if (node.role == u"text" && parent >= 0) {
        const Node &owner = read.nodes.at(parent);
        const QString text = node.label.isEmpty() ? node.value : node.label;
        if (owner.parent >= 0 && !text.isEmpty() && (text.simplified() == owner.label.simplified() || text.simplified() == owner.value.simplified())) {
            return;
        }
    }

    node.rect = shown;
    node.window = window;
    node.quickWindow = read.windows.value(window);
    node.item = item;
    node.className = qmlTypeName(item);
    const int index = addNode(read, node, parent);
    const QList<QQuickItem *> children = item->childItems();
    for (QQuickItem *child : children) {
        walk(read, child, index, childClip, window, accessible);
    }
    // Not showing (scrolled away, clipped, zero size), and nothing in it is.
    if ((shown.width() < 1 || shown.height() < 1) && read.nodes.at(index).children.isEmpty()) {
        read.nodes.removeLast();
        read.nodes[parent].children.removeLast();
        return;
    }
    if (!iface) {
        return;
    }
    // A nameless control is named by the text in it, as a screen reader
    // reads it; then by its tooltip, then its icon.
    Node &made = read.nodes[index];
    static const QStringList named{u"button"_s, u"tab"_s, u"item"_s, u"menu_item"_s, u"checkbox"_s, u"radio"_s, u"combobox"_s, u"link"_s};
    if (made.label.isEmpty() && made.value.isEmpty() && !made.children.isEmpty() && named.contains(made.role)) {
        QStringList texts;
        for (int child : std::as_const(made.children)) {
            const Node &inside = read.nodes.at(child);
            if (inside.role != u"text" || !inside.children.isEmpty()) {
                texts.clear();
                break;
            }
            texts << (inside.label.isEmpty() ? inside.value : inside.label);
        }
        if (!texts.isEmpty()) {
            // Its children are the last nodes made, as none has any of its own.
            made.label = texts.join(u' ').simplified();
            made.children.clear();
            read.nodes.resize(index + 1);
        }
    }
    Node &done = read.nodes[index];
    const QString toolTip = toolTipOf(item);
    if (done.label.isEmpty()) {
        done.label = !toolTip.isEmpty() ? toolTip : done.description;
    } else if (!toolTip.isEmpty() && toolTip != done.label && done.description.isEmpty()) {
        done.description = toolTip;
    }
    if (done.label.isEmpty()) {
        done.icon = iconNameOf(item);
    }
}

QJsonObject AgentInspector::flatJson(const Node &node, bool whole) const
{
    QJsonObject json{{u"id"_s, node.id}, {u"role"_s, node.role}};
    if (!node.label.isEmpty()) {
        json.insert(u"label"_s, whole ? node.label : cut(node.label));
    }
    if (!node.value.isEmpty()) {
        json.insert(u"value"_s, whole ? node.value : cut(node.value));
    }
    if (!node.icon.isEmpty()) {
        json.insert(u"icon"_s, node.icon);
    }
    if (!node.state.isEmpty()) {
        json.insert(u"state"_s, QJsonArray::fromStringList(node.state));
    }
    return json;
}

QJsonObject AgentInspector::itemJson(const Read &read, int index, int &budget) const
{
    const Node &node = read.nodes.at(index);
    // A container with no text, no action and one item is that item.
    if (node.role == u"view" && node.parent >= 0 && node.label.isEmpty() && node.value.isEmpty() && node.state.isEmpty() && node.children.size() == 1) {
        return itemJson(read, node.children.constFirst(), budget);
    }
    QJsonObject json = flatJson(node);
    --budget;
    QJsonArray children;
    int omitted = 0;
    for (int child : node.children) {
        if (budget <= 0) {
            ++omitted;
            continue;
        }
        children << itemJson(read, child, budget);
    }
    if (!children.isEmpty()) {
        json.insert(u"children"_s, children);
    }
    if (omitted > 0) {
        json.insert(u"omitted_children"_s, omitted);
    }
    return json;
}

bool AgentInspector::matches(const Node &node, const QString &contains, const QString &role)
{
    if (!role.isEmpty() && node.role.compare(role, Qt::CaseInsensitive) != 0) {
        return false;
    }
    if (contains.isEmpty()) {
        return true;
    }
    return node.label.contains(contains, Qt::CaseInsensitive) || node.value.contains(contains, Qt::CaseInsensitive);
}

QString AgentInspector::describe(const Node &node)
{
    QString name = node.label;
    if (name.isEmpty()) {
        name = node.value;
    }
    if (name.isEmpty()) {
        name = node.description;
    }
    name = name.simplified();
    if (name.size() > 60) {
        name = name.left(60) + u'…';
    }
    if (name.isEmpty() && !node.icon.isEmpty()) {
        return u"the %1 with the icon %2"_s.arg(node.role, node.icon);
    }
    return name.isEmpty() ? u"%1 %2"_s.arg(node.role, node.id) : u"\"%1\" (%2)"_s.arg(name, node.role);
}

AgentInspector::Located AgentInspector::locate(const QJsonValue &value, bool idAllowed)
{
    Located found;
    if (!value.isObject()) {
        found.error = errorResult(u"bad_arguments"_s, u"A target is an object: {\"id\": \"0.3.1\"} or {\"content_contains\": \"Send\", \"role\": \"button\"}."_s);
        return found;
    }
    const QJsonObject locator = value.toObject();
    const QStringList keys = idAllowed ? QStringList{u"id"_s, u"content_contains"_s, u"role"_s} : QStringList{u"content_contains"_s, u"role"_s};
    if (const QString unknown = unknownArguments(locator, keys); !unknown.isEmpty()) {
        found.error = errorResult(u"bad_arguments"_s, u"In the target: "_s + unknown);
        return found;
    }
    const QString id = locator.value(u"id"_s).toString();
    const QString contains = locator.value(u"content_contains"_s).toString();
    const QString role = locator.value(u"role"_s).toString();

    if (!id.isEmpty()) {
        if (!contains.isEmpty() || !role.isEmpty()) {
            found.error = errorResult(u"bad_arguments"_s, u"Give the target's id, or content_contains (with role), not both."_s);
            return found;
        }
        const int last = m_last.indexOf(id);
        if (last < 0) {
            found.error = errorResult(u"not_found"_s, u"No item %1 in the last read: read the window with screen."_s.arg(id));
            return found;
        }
        // The item at that place must be the one that was read.
        const Read now = read();
        const int index = now.indexOf(id);
        const Node &before = m_last.nodes.at(last);
        if (index < 0 || !before.item || now.nodes.at(index).item != before.item || now.nodes.at(index).role != before.role
            || now.nodes.at(index).label != before.label || (now.nodes.at(index).value != before.value && !before.state.contains(u"editable"_s))) {
            found.error = errorResult(u"stale"_s, u"Item %1 has changed since the window was read: read it again."_s.arg(id));
            return found;
        }
        found.node = now.nodes.at(index);
        return found;
    }
    if (contains.isEmpty() && role.isEmpty()) {
        found.error = errorResult(u"bad_arguments"_s, u"The target needs an id, or content_contains (with an optional role)."_s);
        return found;
    }

    // Read again: that read becomes the last one, so the ids in an
    // "ambiguous" answer can be used straight away.
    m_last = read();
    QList<int> hits;
    for (int i = 0; i < m_last.nodes.size(); ++i) {
        if (m_last.nodes.at(i).parent >= 0 && matches(m_last.nodes.at(i), contains, role)) {
            hits << i;
        }
    }
    // "Allow" next to "Always allow edits": the one that is exactly it.
    if (hits.size() > 1 && !contains.isEmpty()) {
        QList<int> exact;
        for (int hit : std::as_const(hits)) {
            const Node &node = m_last.nodes.at(hit);
            if (node.label.compare(contains, Qt::CaseInsensitive) == 0 || node.value.compare(contains, Qt::CaseInsensitive) == 0) {
                exact << hit;
            }
        }
        if (exact.size() == 1) {
            hits = exact;
        }
    }
    if (hits.size() == 1) {
        found.node = m_last.nodes.at(hits.constFirst());
        return found;
    }
    QJsonArray listed;
    if (hits.isEmpty()) {
        // What comes close: the text with another role, or items with the role.
        for (int i = 0; i < m_last.nodes.size() && listed.size() < MaxListed && !role.isEmpty() && !contains.isEmpty(); ++i) {
            const Node &node = m_last.nodes.at(i);
            if (node.parent >= 0 && matches(node, contains, {})) {
                listed << flatJson(node);
            }
        }
        QString text = contains.isEmpty() ? u"No item with the role %1."_s.arg(role)
                                          : u"No item contains \"%1\"%2."_s.arg(contains, role.isEmpty() ? QString() : u" with the role "_s + role);
        if (!listed.isEmpty()) {
            text += u" With other roles: "_s + compact(listed);
        }
        found.error = errorResult(u"not_found"_s, text);
        return found;
    }
    for (int i = 0; i < hits.size() && i < MaxListed; ++i) {
        listed << flatJson(m_last.nodes.at(hits.at(i)));
    }
    found.error = errorResult(u"ambiguous"_s,
                              u"%1 match; give one's id, or a narrower target (a role, longer text): %2%3"_s.arg(hits.size())
                                  .arg(compact(listed), hits.size() > MaxListed ? u" (and %1 more)"_s.arg(hits.size() - MaxListed) : QString()));
    return found;
}

// ---- The tools ----------------------------------------------------------

QJsonObject AgentInspector::screen(const QJsonObject &arguments)
{
    if (const QString unknown = unknownArguments(arguments, {u"root"_s, u"content_contains"_s, u"role"_s, u"screenshot"_s}); !unknown.isEmpty()) {
        return errorResult(u"bad_arguments"_s, unknown);
    }
    const QString shot = arguments.value(u"screenshot"_s).toString(u"none"_s);
    if (shot != u"none" && shot != u"small" && shot != u"large") {
        return errorResult(u"bad_arguments"_s, u"screenshot is none, small or large."_s);
    }
    m_last = read();
    if (m_last.roots.isEmpty()) {
        return errorResult(u"failed"_s, u"The test window has no window showing."_s);
    }

    const QString rootId = arguments.value(u"root"_s).toString();
    int root = -1;
    if (!rootId.isEmpty()) {
        root = m_last.indexOf(rootId);
        if (root < 0) {
            return errorResult(u"not_found"_s, u"No item %1 now: read the whole window."_s.arg(rootId));
        }
    }

    QJsonArray windows;
    for (int i = 0; i < m_last.windows.size(); ++i) {
        QQuickWindow *window = m_last.windows.at(i);
        windows << QJsonObject{{u"id"_s, QString::number(i)},
                               {u"title"_s, window->title()},
                               {u"type"_s, qmlTypeName(window)},
                               {u"width"_s, window->width()},
                               {u"height"_s, window->height()}};
    }
    QJsonObject answer{{u"windows"_s, windows}};

    const QString contains = arguments.value(u"content_contains"_s).toString();
    const QString role = arguments.value(u"role"_s).toString();
    if (!contains.isEmpty() || !role.isEmpty()) {
        QJsonArray items;
        int more = 0;
        for (int i = 0; i < m_last.nodes.size(); ++i) {
            const Node &node = m_last.nodes.at(i);
            if (node.parent < 0 || !matches(node, contains, role)) {
                continue;
            }
            if (root >= 0 && node.id != rootId && !node.id.startsWith(rootId + u'.')) {
                continue;
            }
            if (items.size() >= MaxItems) {
                ++more;
            } else {
                items << flatJson(node);
            }
        }
        answer.insert(u"items"_s, items);
        if (more > 0) {
            answer.insert(u"more_matches"_s, more);
        }
    } else {
        int budget = MaxItems;
        QJsonArray items;
        if (root >= 0) {
            items << itemJson(m_last, root, budget);
        } else {
            for (int index : std::as_const(m_last.roots)) {
                items << itemJson(m_last, index, budget);
            }
        }
        answer.insert(u"items"_s, items);
    }

    QJsonObject result;
    if (shot != u"none") {
        const int windowIndex = root >= 0 ? m_last.nodes.at(root).window : 0;
        QQuickWindow *window = m_last.windows.value(windowIndex);
        const QImage image = window ? window->grabWindow() : QImage();
        if (image.isNull()) {
            answer.insert(u"screenshot"_s, QJsonValue::Null);
        } else {
            QBuffer buffer;
            buffer.open(QIODevice::WriteOnly);
            image.save(&buffer, "PNG");
            result.insert(u"png"_s, QString::fromLatin1(buffer.data().toBase64()));
            result.insert(u"png_size"_s, shot);
            answer.insert(u"screenshot"_s, QJsonObject{{u"window"_s, QString::number(windowIndex)}, {u"width"_s, image.width()}, {u"height"_s, image.height()}});
        }
    }
    result.insert(u"content"_s, QJsonArray{QJsonObject{{u"type"_s, u"text"_s}, {u"text"_s, compact(answer)}}});
    return result;
}

QJsonObject AgentInspector::getItem(const QJsonObject &arguments)
{
    if (const QString unknown = unknownArguments(arguments, {u"id"_s}); !unknown.isEmpty()) {
        return errorResult(u"bad_arguments"_s, unknown);
    }
    if (!arguments.value(u"id"_s).isString()) {
        return errorResult(u"bad_arguments"_s, u"get_item needs an item's id from screen."_s);
    }
    const Located found = locate(QJsonObject{{u"id"_s, arguments.value(u"id"_s)}});
    if (!found.ok()) {
        return found.error;
    }
    const Node &node = found.node;
    QJsonObject json = flatJson(node, true);
    if (!node.description.isEmpty() && node.description != node.label) {
        json.insert(u"description"_s, node.description);
    }
    json.insert(u"bounds"_s, QJsonArray{qRound(node.rect.left()), qRound(node.rect.top()), qRound(node.rect.right()), qRound(node.rect.bottom())});
    json.insert(u"window"_s, QString::number(node.window));
    if (node.parent >= 0) {
        json.insert(u"parent"_s, node.id.left(node.id.lastIndexOf(u'.')));
    }
    json.insert(u"child_count"_s, node.children.size());
    if (!node.actions.isEmpty()) {
        json.insert(u"actions"_s, QJsonArray::fromStringList(node.actions));
    }
    if (node.item) {
        json.insert(u"qml_type"_s, node.className);
        if (!node.item->objectName().isEmpty()) {
            json.insert(u"object_name"_s, node.item->objectName());
        }
        if (const QString file = declaredIn(node.item); !file.isEmpty()) {
            json.insert(u"declared_in"_s, file);
        }
        if (QQuickItem *flickable = flickableOf(node.item); canScroll(flickable)) {
            const ScrollRange vertical = scrollRange(flickable, true);
            json.insert(u"scroll"_s, QJsonObject{{u"at"_s, qRound(vertical.at - vertical.min)}, {u"of"_s, qRound(vertical.max - vertical.min)}});
        }
    }
    return textResult(compact(json));
}

void AgentInspector::tap(const QJsonObject &arguments, const Reply &reply)
{
    if (const QString unknown = unknownArguments(arguments, {u"target"_s, u"x"_s, u"y"_s, u"long"_s}); !unknown.isEmpty()) {
        reply(errorResult(u"bad_arguments"_s, unknown));
        return;
    }
    const bool hasTarget = arguments.contains(u"target"_s);
    const bool hasPoint = arguments.contains(u"x"_s) || arguments.contains(u"y"_s);
    if (hasTarget == hasPoint) {
        reply(errorResult(u"bad_arguments"_s, u"Give a target, or x and y, one or the other."_s));
        return;
    }
    QPointer<QQuickWindow> window;
    QPointF at;
    QString what;
    if (hasTarget) {
        const Located found = locate(arguments.value(u"target"_s));
        if (!found.ok()) {
            reply(found.error);
            return;
        }
        if (found.node.rect.width() < 1 || found.node.rect.height() < 1) {
            reply(errorResult(u"outside"_s, u"%1 isn't showing: scroll to it first."_s.arg(describe(found.node))));
            return;
        }
        window = found.node.quickWindow;
        at = found.node.rect.center();
        what = describe(found.node);
    } else {
        if (!arguments.value(u"x"_s).isDouble() || !arguments.value(u"y"_s).isDouble()) {
            reply(errorResult(u"bad_arguments"_s, u"x and y are numbers, in the main window's coordinates."_s));
            return;
        }
        window = mainWindow();
        at = QPointF(arguments.value(u"x"_s).toDouble(), arguments.value(u"y"_s).toDouble());
        what = u"at %1, %2"_s.arg(qRound(at.x())).arg(qRound(at.y()));
    }
    if (!window || !QRectF(0, 0, window->width(), window->height()).contains(at)) {
        reply(errorResult(u"outside"_s, u"That point isn't inside the window."_s));
        return;
    }
    const QPoint point = at.toPoint();
    QTest::mouseMove(window, point);
    if (arguments.value(u"long"_s).toBool()) {
        // Held past Qt's press-and-hold time (0.8 s by default), not just to it.
        const int holdMs = QGuiApplication::styleHints()->mousePressAndHoldInterval() + 200;
        QTest::mousePress(window, Qt::LeftButton, {}, point);
        QTimer::singleShot(holdMs, this, [window, point, what, reply, holdMs] {
            if (window) {
                QTest::mouseRelease(window, Qt::LeftButton, {}, point, holdMs);
            }
            reply(textResult(u"Long-pressed %1."_s.arg(what)));
        });
        return;
    }
    QTest::mouseClick(window, Qt::LeftButton, {}, point);
    // A moment for what the tap starts (a menu opening, a page changing).
    QTimer::singleShot(100, this, [what, reply] {
        reply(textResult(u"Tapped %1."_s.arg(what)));
    });
}

void AgentInspector::type(const QJsonObject &arguments, const Reply &reply)
{
    if (const QString unknown = unknownArguments(arguments, {u"text"_s, u"target"_s, u"replace"_s, u"submit"_s}); !unknown.isEmpty()) {
        reply(errorResult(u"bad_arguments"_s, unknown));
        return;
    }
    if (!arguments.value(u"text"_s).isString()) {
        reply(errorResult(u"bad_arguments"_s, u"type needs text."_s));
        return;
    }
    const QString text = arguments.value(u"text"_s).toString();
    if (text.size() > MaxTypedText) {
        reply(errorResult(u"bad_arguments"_s, u"At most %1 characters at a time."_s.arg(MaxTypedText)));
        return;
    }
    const bool replace = arguments.value(u"replace"_s).toBool();
    const bool submit = arguments.value(u"submit"_s).toBool();

    // Types into the field with the focus, once it has it.
    auto typeNow = [this, text, replace, submit, reply](QQuickWindow *window, const QString &fieldName) {
        QQuickItem *field = window ? window->activeFocusItem() : nullptr;
        if (!field) {
            reply(errorResult(u"focus"_s, u"No field has the keyboard's focus: give a target."_s));
            return;
        }
        if (!isTextField(field)) {
            reply(errorResult(u"not_editable"_s, u"The item with the focus (%1) isn't a text field."_s.arg(qmlTypeName(field))));
            return;
        }
        QString name = fieldName;
        if (name.isEmpty()) {
            QAccessibleInterface *iface = QAccessible::queryAccessibleInterface(field);
            const QString label = iface ? iface->text(QAccessible::Name).simplified() : QString();
            const QString hint = field->property("placeholderText").toString().simplified();
            name = !label.isEmpty() ? u"\"%1\" (text_field)"_s.arg(label.left(60))
                : !hint.isEmpty()   ? u"\"%1\" (text_field)"_s.arg(hint.left(60))
                                    : u"the focused field"_s;
        }
        if (replace) {
            QMetaObject::invokeMethod(field, "selectAll");
        } else {
            QMetaObject::invokeMethod(field, "deselect");
            field->setProperty("cursorPosition", field->property("length").toInt());
        }
        if (!text.isEmpty() || replace) {
            QInputMethodEvent event;
            event.setCommitString(text);
            QCoreApplication::sendEvent(field, &event);
        }
        if (submit) {
            QTest::keyClick(window, Qt::Key_Return);
        }
        const QString count = plural(text.size(), u"character"_s, u"characters"_s);
        QString answer = replace ? u"Replaced the text in %1 with %2"_s.arg(name, count) : u"Typed %1 into %2"_s.arg(count, name);
        answer += submit ? u" and pressed Enter."_s : u"."_s;
        QTimer::singleShot(50, this, [reply, answer] {
            reply(textResult(answer));
        });
    };

    if (!arguments.contains(u"target"_s)) {
        QQuickWindow *window = qobject_cast<QQuickWindow *>(QGuiApplication::focusWindow());
        typeNow(window ? window : mainWindow(), {});
        return;
    }
    const Located found = locate(arguments.value(u"target"_s));
    if (!found.ok()) {
        reply(found.error);
        return;
    }
    const QPointer<QQuickWindow> window = found.node.quickWindow;
    if (!window || found.node.rect.width() < 1 || found.node.rect.height() < 1) {
        reply(errorResult(u"outside"_s, u"%1 isn't showing: scroll to it first."_s.arg(describe(found.node))));
        return;
    }
    QTest::mouseMove(window, found.node.rect.center().toPoint());
    QTest::mouseClick(window, Qt::LeftButton, {}, found.node.rect.center().toPoint());

    // Wait for the focus to be in the field that was tapped (or inside it).
    const QPointer<QQuickItem> target = found.node.item;
    const QString name = describe(found.node);
    auto *timer = new QTimer(this);
    auto clock = std::make_shared<QElapsedTimer>();
    clock->start();
    timer->setInterval(50);
    connect(timer, &QTimer::timeout, this, [timer, clock, window, target, name, typeNow, reply] {
        QQuickItem *focus = window ? window->activeFocusItem() : nullptr;
        const bool inside = focus && target && (focus == target || target->isAncestorOf(focus));
        if (!inside && clock->elapsed() < FocusWaitMs) {
            return;
        }
        timer->stop();
        timer->deleteLater();
        if (!inside) {
            reply(errorResult(u"focus"_s, u"Tapped %1, but the keyboard's focus didn't go into it."_s.arg(name)));
            return;
        }
        typeNow(window, name);
    });
    timer->start();
}

QJsonObject AgentInspector::scroll(const QJsonObject &arguments)
{
    if (const QString unknown = unknownArguments(arguments, {u"target"_s, u"direction"_s, u"amount"_s}); !unknown.isEmpty()) {
        return errorResult(u"bad_arguments"_s, unknown);
    }
    const QString direction = arguments.value(u"direction"_s).toString();
    if (!QStringList{u"up"_s, u"down"_s, u"left"_s, u"right"_s}.contains(direction)) {
        return errorResult(u"bad_arguments"_s, u"direction is up, down, left or right."_s);
    }
    const QString amount = arguments.value(u"amount"_s).toString(u"page"_s);
    if (amount != u"page" && amount != u"half") {
        return errorResult(u"bad_arguments"_s, u"amount is page or half."_s);
    }
    const bool vertical = direction == u"up" || direction == u"down";

    QQuickItem *flickable = nullptr;
    QString what;
    if (arguments.contains(u"target"_s)) {
        const Located found = locate(arguments.value(u"target"_s));
        if (!found.ok()) {
            return found.error;
        }
        // The target, the scrolling part inside it, or the one it's in.
        QQuickItem *item = found.node.item;
        flickable = flickableOf(item);
        if (!scrollRange(flickable, vertical).any()) {
            flickable = nullptr;
            QList<QQuickItem *> queue{item};
            while (!queue.isEmpty() && !flickable) {
                QQuickItem *next = queue.takeFirst();
                if (next != item && next->isVisible() && isA(next, "QQuickFlickable") && scrollRange(next, vertical).any()) {
                    flickable = next;
                }
                queue << next->childItems();
            }
        }
        for (QQuickItem *up = item ? item->parentItem() : nullptr; !flickable && up; up = up->parentItem()) {
            if (isA(up, "QQuickFlickable") && scrollRange(up, vertical).any()) {
                flickable = up;
            }
        }
        if (!flickable) {
            return errorResult(u"not_scrollable"_s, u"Nothing in or around %1 scrolls %2: read the window for an item with the state scrollable."_s.arg(describe(found.node), vertical ? u"up and down"_s : u"sideways"_s));
        }
        what = u"in "_s + describe(found.node);
    } else {
        // The biggest part of the window that scrolls that way.
        double biggest = 0;
        QList<QQuickItem *> queue;
        if (QQuickWindow *window = mainWindow()) {
            queue << window->contentItem();
        }
        while (!queue.isEmpty()) {
            QQuickItem *next = queue.takeFirst();
            if (!next->isVisible()) {
                continue;
            }
            if (isA(next, "QQuickFlickable") && scrollRange(next, vertical).any()) {
                const double area = next->width() * next->height();
                if (area > biggest) {
                    biggest = area;
                    flickable = next;
                }
            }
            queue << next->childItems();
        }
        if (!flickable) {
            return errorResult(u"not_scrollable"_s, u"Nothing in the window scrolls %1."_s.arg(vertical ? u"up and down"_s : u"sideways"_s));
        }
        what = u"in the window's biggest scrolling part (%1)"_s.arg(qmlTypeName(flickable));
    }

    const ScrollRange range = scrollRange(flickable, vertical);
    const double step = range.page * (amount == u"page" ? 0.7 : 0.35);
    const bool forward = direction == u"down" || direction == u"right";
    const double to = qBound(range.min, range.at + (forward ? step : -step), range.max);
    if (qAbs(to - range.at) < 1) {
        const QString end = direction == u"down" ? u"bottom"_s : direction == u"up" ? u"top"_s : direction == u"left" ? u"left end"_s : u"right end"_s;
        return textResult(u"Already at the %1 %2."_s.arg(end, what));
    }
    flickable->setProperty(vertical ? "contentY" : "contentX", to);
    QMetaObject::invokeMethod(flickable, "returnToBounds");
    return textResult(u"Scrolled %1 %2 %3."_s.arg(direction, amount == u"page" ? u"a page"_s : u"half a page"_s, what));
}

QJsonObject AgentInspector::key(const QJsonObject &arguments)
{
    if (const QString unknown = unknownArguments(arguments, {u"key"_s}); !unknown.isEmpty()) {
        return errorResult(u"bad_arguments"_s, unknown);
    }
    const QString name = arguments.value(u"key"_s).toString().trimmed();
    // Our names, then Qt's (Ctrl+Shift+T, F5, PgDown, a single character).
    static const QHash<QString, QString> names{{u"enter"_s, u"Return"_s},      {u"return"_s, u"Return"_s},     {u"escape"_s, u"Esc"_s},
                                               {u"esc"_s, u"Esc"_s},           {u"page_up"_s, u"PgUp"_s},      {u"page_down"_s, u"PgDown"_s},
                                               {u"backspace"_s, u"Backspace"_s}, {u"delete"_s, u"Del"_s},      {u"backtab"_s, u"Backtab"_s},
                                               {u"space"_s, u"Space"_s}};
    QStringList parts = name.split(u'+');
    for (QString &part : parts) {
        const QString lower = part.trimmed().toLower();
        if (names.contains(lower)) {
            part = names.value(lower);
        } else if (lower.size() > 1) {
            part = lower.left(1).toUpper() + lower.mid(1);
        } else {
            part = lower.toUpper();
        }
    }
    const QKeySequence sequence = QKeySequence::fromString(parts.join(u'+'), QKeySequence::PortableText);
    if (name.isEmpty() || sequence.count() != 1 || sequence[0].key() == Qt::Key_unknown) {
        return errorResult(u"bad_arguments"_s,
                           u"key is a key's name, with modifiers if wanted: enter, escape, tab, backtab, up, down, left, right, page_up, page_down, home, end, backspace, delete, space, f1…f12, a single character, or e.g. ctrl+enter, ctrl+shift+t."_s);
    }
    QQuickWindow *window = qobject_cast<QQuickWindow *>(QGuiApplication::focusWindow());
    if (!window) {
        window = mainWindow();
    }
    if (!window) {
        return errorResult(u"focus"_s, u"No window to press it in."_s);
    }
    QTest::keyClick(window, sequence[0].key(), sequence[0].keyboardModifiers());
    return textResult(u"Pressed %1."_s.arg(sequence.toString(QKeySequence::PortableText)));
}

void AgentInspector::waitFor(const QJsonObject &arguments, const Reply &reply)
{
    if (const QString unknown = unknownArguments(arguments, {u"target"_s, u"gone"_s, u"timeout_ms"_s}); !unknown.isEmpty()) {
        reply(errorResult(u"bad_arguments"_s, unknown));
        return;
    }
    const QJsonObject target = arguments.value(u"target"_s).toObject();
    if (const QString unknown = unknownArguments(target, {u"content_contains"_s, u"role"_s}); !unknown.isEmpty()) {
        reply(errorResult(u"bad_arguments"_s, u"In the target (wait_for takes content_contains and role, not an id): "_s + unknown));
        return;
    }
    const QString contains = target.value(u"content_contains"_s).toString();
    const QString role = target.value(u"role"_s).toString();
    if (contains.isEmpty() && role.isEmpty()) {
        reply(errorResult(u"bad_arguments"_s, u"wait_for needs a target: {\"content_contains\": \"Done\"}, with an optional role."_s));
        return;
    }
    const bool gone = arguments.value(u"gone"_s).toBool();
    const int timeout = qBound(0, arguments.value(u"timeout_ms"_s).toInt(5000), MaxWaitMs);

    auto *timer = new QTimer(this);
    auto clock = std::make_shared<QElapsedTimer>();
    clock->start();
    timer->setInterval(PollMs);
    auto check = [this, timer, clock, contains, role, gone, timeout, reply] {
        m_last = read();
        QJsonArray found;
        int count = 0;
        for (const Node &node : std::as_const(m_last.nodes)) {
            if (node.parent >= 0 && matches(node, contains, role)) {
                if (++count <= MaxListed) {
                    found << flatJson(node);
                }
            }
        }
        const bool done = gone ? count == 0 : count > 0;
        if (!done && clock->elapsed() < timeout) {
            return;
        }
        timer->stop();
        timer->deleteLater();
        const QString seconds = QString::number(clock->elapsed() / 1000.0, 'f', 1);
        if (!done) {
            reply(errorResult(u"not_found"_s, (gone ? u"Still on screen after %1 s."_s : u"Not on screen after %1 s."_s).arg(seconds)));
        } else if (gone) {
            reply(textResult(u"Gone: nothing in the window matches it now."_s));
        } else {
            QJsonObject answer{{u"found"_s, found}};
            if (count > MaxListed) {
                answer.insert(u"more_matches"_s, count - MaxListed);
            }
            reply(textResult(compact(answer)));
        }
    };
    connect(timer, &QTimer::timeout, this, check);
    timer->start();
    check();
}
