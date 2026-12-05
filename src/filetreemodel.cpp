#include "filetreemodel.h"

#include <QDir>
#include <QFileInfo>
#include <QMimeDatabase>

using namespace Qt::StringLiterals;

namespace
{
constexpr int MaxEntriesPerDirectory = 2000;
constexpr int MaxWatchedDirectories = 256;

bool isNoisy(const QString &name)
{
    static const QSet<QString> noisy = {u"node_modules"_s, u"__pycache__"_s};
    return noisy.contains(name);
}
}

FileTreeModel::FileTreeModel(QObject *parent)
    : QAbstractListModel(parent)
{
    m_refreshTimer.setSingleShot(true);
    m_refreshTimer.setInterval(400);
    connect(&m_refreshTimer, &QTimer::timeout, this, &FileTreeModel::refresh);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, [this]() {
        m_refreshTimer.start();
    });
}

int FileTreeModel::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_rows.size());
}

QVariant FileTreeModel::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() < 0 || index.row() >= m_rows.size()) {
        return {};
    }
    const Node &node = m_rows.at(index.row());
    switch (role) {
    case Qt::DisplayRole:
    case NameRole:
        return node.name;
    case PathRole:
        return node.path;
    case DepthRole:
        return node.depth;
    case IsDirRole:
        return node.isDir;
    case ExpandedRole:
        return node.expanded;
    case IconNameRole:
        return node.iconName;
    case SizeRole:
        return node.size;
    }
    return {};
}

QHash<int, QByteArray> FileTreeModel::roleNames() const
{
    return {
        {NameRole, "name"},
        {PathRole, "path"},
        {DepthRole, "depth"},
        {IsDirRole, "isDir"},
        {ExpandedRole, "expanded"},
        {IconNameRole, "iconName"},
        {SizeRole, "size"},
    };
}

void FileTreeModel::setRootPath(const QString &path)
{
    const QString clean = path.isEmpty() ? QString() : QDir::cleanPath(path);
    if (clean == m_rootPath) {
        return;
    }
    m_rootPath = clean;
    m_expanded.clear();
    rebuild();
    Q_EMIT rootPathChanged();
}

void FileTreeModel::setShowHidden(bool show)
{
    if (show == m_showHidden) {
        return;
    }
    m_showHidden = show;
    rebuild();
    Q_EMIT showHiddenChanged();
}

QList<FileTreeModel::Node> FileTreeModel::listDirectory(const QString &dir, int depth) const
{
    QList<Node> nodes;
    QDir::Filters filters = QDir::AllEntries | QDir::NoDotAndDotDot;
    if (m_showHidden) {
        filters |= QDir::Hidden | QDir::System;
    }
    const QFileInfoList entries = QDir(dir).entryInfoList(filters, QDir::DirsFirst | QDir::Name | QDir::IgnoreCase);
    static QMimeDatabase db;
    for (const QFileInfo &info : entries) {
        if (!m_showHidden && isNoisy(info.fileName())) {
            continue;
        }
        if (nodes.size() >= MaxEntriesPerDirectory) {
            break;
        }
        Node node;
        node.name = info.fileName();
        node.path = info.absoluteFilePath();
        node.depth = depth;
        node.isDir = info.isDir();
        node.size = node.isDir ? 0 : info.size();
        if (node.isDir) {
            node.iconName = u"folder"_s;
        } else {
            const QMimeType mime = db.mimeTypeForFile(info, QMimeDatabase::MatchExtension);
            node.iconName = mime.iconName().isEmpty() ? mime.genericIconName() : mime.iconName();
        }
        nodes.append(node);
    }
    return nodes;
}

void FileTreeModel::appendRecursive(QList<Node> &out, const QString &dir, int depth) const
{
    const QList<Node> children = listDirectory(dir, depth);
    for (Node child : children) {
        child.expanded = child.isDir && m_expanded.contains(child.path);
        out.append(child);
        if (child.expanded) {
            appendRecursive(out, child.path, depth + 1);
        }
    }
}

void FileTreeModel::rebuild()
{
    beginResetModel();
    m_rows.clear();
    if (!m_rootPath.isEmpty() && QFileInfo(m_rootPath).isDir()) {
        appendRecursive(m_rows, m_rootPath, 0);
    }
    endResetModel();
    updateWatches();
    Q_EMIT countChanged();
}

void FileTreeModel::refresh()
{
    rebuild();
}

void FileTreeModel::updateWatches()
{
    const QStringList current = m_watcher.directories();
    if (!current.isEmpty()) {
        m_watcher.removePaths(current);
    }
    if (m_rootPath.isEmpty()) {
        return;
    }
    QStringList dirs{m_rootPath};
    for (const QString &dir : std::as_const(m_expanded)) {
        if (dirs.size() >= MaxWatchedDirectories) {
            break;
        }
        if (QFileInfo(dir).isDir()) {
            dirs.append(dir);
        }
    }
    m_watcher.addPaths(dirs);
}

int FileTreeModel::subtreeEnd(int row) const
{
    const int depth = m_rows.at(row).depth;
    int end = row + 1;
    while (end < m_rows.size() && m_rows.at(end).depth > depth) {
        ++end;
    }
    return end; // exclusive
}

void FileTreeModel::toggle(int row)
{
    if (row < 0 || row >= m_rows.size() || !m_rows.at(row).isDir) {
        return;
    }
    Node &node = m_rows[row];
    if (node.expanded) {
        const int end = subtreeEnd(row);
        // Forget expanded descendants too.
        for (int i = row + 1; i < end; ++i) {
            m_expanded.remove(m_rows.at(i).path);
        }
        if (end > row + 1) {
            beginRemoveRows(QModelIndex(), row + 1, end - 1);
            m_rows.remove(row + 1, end - row - 1);
            endRemoveRows();
        }
        node.expanded = false;
        m_expanded.remove(node.path);
    } else {
        node.expanded = true;
        m_expanded.insert(node.path);
        QList<Node> children;
        appendRecursive(children, node.path, node.depth + 1);
        if (!children.isEmpty()) {
            beginInsertRows(QModelIndex(), row + 1, row + int(children.size()));
            for (int i = 0; i < children.size(); ++i) {
                m_rows.insert(row + 1 + i, children.at(i));
            }
            endInsertRows();
        }
    }
    const QModelIndex idx = index(row);
    Q_EMIT dataChanged(idx, idx, {ExpandedRole});
    updateWatches();
    Q_EMIT countChanged();
}

void FileTreeModel::collapseAll()
{
    m_expanded.clear();
    rebuild();
}

int FileTreeModel::reveal(const QString &path)
{
    if (m_rootPath.isEmpty()) {
        return -1;
    }
    const QString clean = QDir::cleanPath(path);
    if (!clean.startsWith(m_rootPath + u'/')) {
        return -1;
    }
    // Expand every ancestor between root and the file.
    QString dir = QFileInfo(clean).absolutePath();
    bool changed = false;
    while (dir.size() > m_rootPath.size() && dir.startsWith(m_rootPath)) {
        if (!m_expanded.contains(dir)) {
            m_expanded.insert(dir);
            changed = true;
        }
        dir = QFileInfo(dir).absolutePath();
    }
    if (changed) {
        rebuild();
    }
    for (int i = 0; i < m_rows.size(); ++i) {
        if (m_rows.at(i).path == clean) {
            return i;
        }
    }
    return -1;
}
