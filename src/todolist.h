#pragma once

#include <QAbstractListModel>
#include <QFileSystemWatcher>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

#include <optional>

// The to-do list: a Markdown checklist in TASKLIST.md at the project's root,
// shared by the user (the To do tab) and the agent (its todo_add and
// todo_done tools, or plain edits). The same file and format as Kognit's To
// do pane, so it reads well on GitHub and can be committed:
//
//     # To do
//
//     ## Git
//     - [ ] Add a Versions view
//       (lines indented under an item belong to it)
//     - [x] Show the branch in the header
//
// An item is a bullet ("- " or "* " at the start of a line), ticked when it
// starts "[x]", plus the indented lines under it. `##` and deeper headings
// group items; the `#` title and every other line are left as they are, and
// each change rewrites only its own item.
namespace Todo
{
QString fileName();
QString filePath(const QString &folder);

struct Row {
    bool heading = false;
    int level = 0; // headings: 2 for "##"
    bool done = false; // items
    QString text; // the heading, or the item (its indented lines dedented)
    QString section; // items: the heading above them
    int firstLine = 0; // in the file, from 0
    int lineCount = 1;
    int indent = 2; // items: how far their further lines are indented
    QString raw; // the lines as they are in the file
};

QList<Row> parse(const QString &text);

// The open items as Markdown (headings as "Heading:"), for the agent; empty
// when there is no list or nothing is open.
QString openItems(const QString &folder, int maxBytes = 8 * 1024);

// The agent's tools. They return an error message, or empty and set `answer`.
QString toolAdd(const QString &folder, const QString &text, const QString &section, QString *answer);
QString toolDone(const QString &folder, const QString &contains, QString *answer);
}

// The list in a folder, for the To do tab. Reloads when the file changes.
class TodoList : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(QString folder READ folder WRITE setFolder NOTIFY folderChanged)
    Q_PROPERTY(QString filePath READ filePath NOTIFY folderChanged)
    Q_PROPERTY(bool exists READ exists NOTIFY listChanged)
    Q_PROPERTY(int openCount READ openCount NOTIFY listChanged)
    Q_PROPERTY(int doneCount READ doneCount NOTIFY listChanged)
    Q_PROPERTY(QStringList sections READ sections NOTIFY listChanged)
    Q_PROPERTY(bool hideDone READ hideDone WRITE setHideDone NOTIFY hideDoneChanged)
    // The last change made here, for "Undo".
    Q_PROPERTY(QString lastChange READ lastChange NOTIFY lastChangeChanged)

public:
    enum Roles {
        HeadingRole = Qt::UserRole + 1,
        LevelRole,
        DoneRole,
        TextRole,
        SectionRole,
        LineRole, // first line in the file, from 1
    };
    Q_ENUM(Roles)

    explicit TodoList(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    QString folder() const
    {
        return m_folder;
    }
    void setFolder(const QString &folder);
    QString filePath() const;
    bool exists() const
    {
        return m_exists;
    }
    int openCount() const;
    int doneCount() const;
    QStringList sections() const;
    bool hideDone() const
    {
        return m_hideDone;
    }
    void setHideDone(bool hide);
    QString lastChange() const
    {
        return m_lastChange;
    }

    // Each returns an error message, or empty when it worked.
    Q_INVOKABLE QString add(const QString &text, const QString &section = {});
    Q_INVOKABLE QString setDone(int row, bool done);
    Q_INVOKABLE QString edit(int row, const QString &text);
    Q_INVOKABLE QString remove(int row);
    Q_INVOKABLE QString clearDone();
    Q_INVOKABLE QString undo();
    Q_INVOKABLE void reload();

Q_SIGNALS:
    void folderChanged();
    void listChanged();
    void hideDoneChanged();
    void lastChangeChanged();

private:
    void load(bool force);
    QString changeItem(int row, const std::optional<QString> &newLines, const QString &description);
    QString write(const QString &text, const QString &description);
    void showRows(const QList<Todo::Row> &rows);
    void watch();

    QString m_folder;
    QString m_text; // as last read
    bool m_exists = false;
    bool m_hideDone = false;
    QList<Todo::Row> m_all;
    QList<Todo::Row> m_rows; // shown
    QFileSystemWatcher m_watcher;
    QTimer m_reloadTimer;
    QString m_lastChange;
    QString m_undoText; // the file before the last change made here
    QString m_undoAfter; // and after it; undo only while the file still reads so
    bool m_undoCreated = false; // the last change created the file
};
