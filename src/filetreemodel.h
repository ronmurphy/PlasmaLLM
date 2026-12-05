#pragma once

#include <QAbstractListModel>
#include <QFileSystemWatcher>
#include <QSet>
#include <QTimer>
#include <QtQml/qqmlregistration.h>

// A lazily-expanded directory tree flattened into a list (one row per visible
// entry, with a depth), which is simple and fast to show in a ListView.
// Expanded directories are watched and the tree refreshes on change.
class FileTreeModel : public QAbstractListModel
{
    Q_OBJECT
    QML_ELEMENT

    Q_PROPERTY(QString rootPath READ rootPath WRITE setRootPath NOTIFY rootPathChanged)
    Q_PROPERTY(bool showHidden READ showHidden WRITE setShowHidden NOTIFY showHiddenChanged)
    Q_PROPERTY(int count READ count NOTIFY countChanged)

public:
    enum Roles {
        NameRole = Qt::UserRole + 1,
        PathRole,
        DepthRole,
        IsDirRole,
        ExpandedRole,
        IconNameRole,
        SizeRole,
    };
    Q_ENUM(Roles)

    explicit FileTreeModel(QObject *parent = nullptr);

    int rowCount(const QModelIndex &parent = QModelIndex()) const override;
    QVariant data(const QModelIndex &index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    QString rootPath() const
    {
        return m_rootPath;
    }
    void setRootPath(const QString &path);
    bool showHidden() const
    {
        return m_showHidden;
    }
    void setShowHidden(bool show);
    int count() const
    {
        return int(m_rows.size());
    }

    Q_INVOKABLE void toggle(int row);
    Q_INVOKABLE void refresh();
    Q_INVOKABLE void collapseAll();
    // Expands the parents of `path` and returns its row, or -1.
    Q_INVOKABLE int reveal(const QString &path);

Q_SIGNALS:
    void rootPathChanged();
    void showHiddenChanged();
    void countChanged();

private:
    struct Node {
        QString name;
        QString path;
        int depth = 0;
        bool isDir = false;
        bool expanded = false;
        qint64 size = 0;
        QString iconName;
    };

    QList<Node> listDirectory(const QString &dir, int depth) const;
    void appendRecursive(QList<Node> &out, const QString &dir, int depth) const;
    void rebuild();
    void updateWatches();
    int subtreeEnd(int row) const;

    QString m_rootPath;
    bool m_showHidden = false;
    QList<Node> m_rows;
    QSet<QString> m_expanded;
    QFileSystemWatcher m_watcher;
    QTimer m_refreshTimer;
};
