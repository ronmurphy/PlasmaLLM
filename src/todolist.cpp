#include "todolist.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

using namespace Qt::StringLiterals;

namespace
{
// Larger files are not to-do lists worth showing.
constexpr qint64 MaxFileBytes = 1024 * 1024;

struct ListFile {
    bool exists = false;
    QString text; // with '\n' line ends
    bool crlf = false;
    QString error;
};

ListFile readList(const QString &path)
{
    ListFile file;
    QFile f(path);
    if (!f.exists()) {
        return file;
    }
    file.exists = true;
    if (f.size() > MaxFileBytes) {
        file.error = u"%1 is too large for a to-do list."_s.arg(QFileInfo(path).fileName());
        return file;
    }
    if (!f.open(QIODevice::ReadOnly)) {
        file.error = u"Couldn't read %1: %2"_s.arg(path, f.errorString());
        return file;
    }
    file.text = QString::fromUtf8(f.readAll());
    if (file.text.contains(u"\r\n"_s)) {
        file.crlf = true;
        file.text.replace(u"\r\n"_s, u"\n"_s);
    }
    return file;
}

QString writeList(const QString &path, QString text, bool crlf)
{
    if (!text.endsWith(u'\n')) {
        text += u'\n';
    }
    if (crlf) {
        text.replace(u"\n"_s, u"\r\n"_s);
    }
    QSaveFile f(path);
    if (!f.open(QIODevice::WriteOnly) || f.write(text.toUtf8()) < 0 || !f.commit()) {
        return u"Couldn't write %1: %2"_s.arg(path, f.errorString());
    }
    return {};
}

int indentOf(const QString &line)
{
    int width = 0;
    for (const QChar c : line) {
        if (c == u' ') {
            ++width;
        } else if (c == u'\t') {
            width += 4;
        } else {
            break;
        }
    }
    return width;
}

bool isBlank(const QString &line)
{
    return line.trimmed().isEmpty();
}

bool isFence(const QString &line)
{
    const QString t = line.trimmed();
    return indentOf(line) < 4 && (t.startsWith(u"```"_s) || t.startsWith(u"~~~"_s));
}

bool isBullet(const QString &line)
{
    return line.startsWith(u"- "_s) || line.startsWith(u"* "_s);
}

// "## Title" -> 2; 0 when the line isn't a heading.
int headingLevel(const QString &line)
{
    int n = 0;
    while (n < line.size() && line.at(n) == u'#') {
        ++n;
    }
    if (n == 0 || n > 6 || (n < line.size() && line.at(n) != u' ')) {
        return 0;
    }
    return n;
}

QString headingText(const QString &line, int level)
{
    QString t = line.mid(level).trimmed();
    while (t.endsWith(u'#')) {
        t.chop(1);
    }
    return t.trimmed();
}

QString dropIndent(const QString &line, int width)
{
    int i = 0;
    int w = 0;
    while (i < line.size() && w < width && (line.at(i) == u' ' || line.at(i) == u'\t')) {
        w += line.at(i) == u'\t' ? 4 : 1;
        ++i;
    }
    return line.mid(i);
}

// A bullet's text after "- ": its tick mark and the rest.
std::pair<bool, QString> markOf(const QString &body)
{
    for (const auto &[mark, done] : {std::pair{u"[ ]"_s, false}, std::pair{u"[x]"_s, true}, std::pair{u"[X]"_s, true}}) {
        if (body.startsWith(mark)) {
            return {done, body.mid(mark.size()).trimmed()};
        }
    }
    return {false, body.trimmed()};
}

// An item as written in the file.
QString itemLines(bool done, const QString &text, int indent)
{
    QStringList parts = text.trimmed().split(u'\n');
    QString out = (done ? u"- [x] "_s : u"- [ ] "_s) + parts.takeFirst().trimmed();
    for (const QString &part : std::as_const(parts)) {
        out += u'\n';
        if (!isBlank(part)) {
            out += QString(indent, u' ') + part;
        }
    }
    return out;
}

// For messages: an item's first line, shortened.
QString shortText(const QString &text)
{
    QString line = text.section(u'\n', 0, 0).trimmed();
    if (line.size() > 50) {
        line = line.left(48).trimmed() + u'…';
    }
    return line;
}

int sectionLine(const QList<Todo::Row> &rows, const QString &section)
{
    for (const auto match : {0, 1, 2}) {
        int found = -1;
        int count = 0;
        for (const Todo::Row &row : rows) {
            if (!row.heading) {
                continue;
            }
            const bool matches = match == 0 ? row.text.compare(section, Qt::CaseInsensitive) == 0
                : match == 1                ? row.text.startsWith(section, Qt::CaseInsensitive)
                                            : row.text.contains(section, Qt::CaseInsensitive);
            if (matches) {
                found = found < 0 ? row.firstLine : found;
                ++count;
            }
        }
        if (found >= 0 && (match < 2 || count == 1)) {
            return found;
        }
    }
    return -1;
}

// `text` with `item` added at the end of `section` (a heading, added at the
// end when there is none) or at the end of the list.
QString withItem(const QString &text, const QString &item, const QString &section)
{
    if (isBlank(text)) {
        QString out = u"# To do\n\n"_s;
        if (!section.isEmpty()) {
            out += u"## "_s + section + u"\n\n"_s;
        }
        return out + item + u'\n';
    }
    QStringList lines = text.split(u'\n');
    int insertAfter = lines.size() - 1;
    if (!section.isEmpty()) {
        const QList<Todo::Row> rows = Todo::parse(text);
        // The heading named so, else the one starting so ("Quick wins" for
        // "Quick wins (one session each)"), else the only one containing it.
        const int heading = sectionLine(rows, section.trimmed());
        int end = lines.size();
        for (const Todo::Row &row : rows) {
            if (row.heading && row.firstLine > heading && heading >= 0) {
                end = row.firstLine;
                break;
            }
        }
        if (heading < 0) {
            QString out = text;
            while (out.endsWith(u'\n')) {
                out.chop(1);
            }
            return out + u"\n\n## "_s + section.trimmed() + u'\n' + item + u'\n';
        }
        insertAfter = end - 1;
        while (insertAfter > heading && isBlank(lines.at(insertAfter))) {
            --insertAfter;
        }
    } else {
        while (insertAfter >= 0 && isBlank(lines.at(insertAfter))) {
            --insertAfter;
        }
    }
    const QStringList itemParts = item.split(u'\n');
    for (int i = 0; i < itemParts.size(); ++i) {
        lines.insert(insertAfter + 1 + i, itemParts.at(i));
    }
    return lines.join(u'\n');
}

// An item's first lines, up to a blank line or a list under it: the gist,
// for the agent's context (the details stay in the file).
QString summaryOf(const QString &text)
{
    const QStringList lines = text.split(u'\n');
    QStringList out;
    for (const QString &line : lines) {
        const QString t = line.trimmed();
        if (!out.isEmpty() && (t.isEmpty() || t.startsWith(u"- "_s) || t.startsWith(u"* "_s) || out.size() == 4)) {
            return out.join(u'\n') + u" …"_s;
        }
        out.append(line);
    }
    return out.join(u'\n');
}

QString openNow(const QString &folder)
{
    const QString open = Todo::openItems(folder);
    return open.isEmpty() ? u"Nothing is open now."_s : u"Open now:\n"_s + open;
}

QString checkFolder(const QString &folder)
{
    if (folder.isEmpty() || !QFileInfo(folder).isDir()) {
        return u"No project folder is open, so there is no to-do list."_s;
    }
    return {};
}
} // namespace

namespace Todo
{
QString fileName()
{
    return u"TASKLIST.md"_s;
}

QString filePath(const QString &folder)
{
    return folder.isEmpty() ? QString() : QDir(folder).filePath(fileName());
}

QList<Row> parse(const QString &text)
{
    QList<Row> rows;
    const QStringList lines = text.split(u'\n');
    bool inFence = false;
    QString section;
    for (int i = 0; i < lines.size(); ++i) {
        const QString &line = lines.at(i);
        if (isFence(line)) {
            inFence = !inFence;
            continue;
        }
        if (inFence) {
            continue;
        }
        if (const int level = headingLevel(line)) {
            // The "#" title names the file; it isn't a section.
            section.clear();
            if (level >= 2) {
                Row row;
                row.heading = true;
                row.level = level;
                row.text = headingText(line, level);
                row.firstLine = i;
                row.raw = line;
                rows.append(row);
                section = row.text;
            }
            continue;
        }
        if (!isBullet(line)) {
            continue;
        }
        // The indented lines under it, and blank lines between them.
        int end = i + 1;
        while (end < lines.size()) {
            if (isBlank(lines.at(end))) {
                int next = end;
                while (next < lines.size() && isBlank(lines.at(next))) {
                    ++next;
                }
                if (next < lines.size() && indentOf(lines.at(next)) >= 2) {
                    end = next;
                    continue;
                }
                break;
            }
            if (indentOf(lines.at(end)) < 2) {
                break;
            }
            ++end;
        }
        int indent = INT_MAX;
        for (int k = i + 1; k < end; ++k) {
            if (!isBlank(lines.at(k))) {
                indent = qMin(indent, indentOf(lines.at(k)));
            }
        }
        const auto [done, first] = markOf(line.mid(2));
        QStringList textLines{first};
        for (int k = i + 1; k < end; ++k) {
            textLines.append(isBlank(lines.at(k)) ? QString() : dropIndent(lines.at(k), indent));
        }
        Row row;
        row.done = done;
        row.text = textLines.join(u'\n');
        row.section = section;
        row.firstLine = i;
        row.lineCount = end - i;
        row.indent = indent == INT_MAX ? 2 : indent;
        row.raw = lines.mid(i, end - i).join(u'\n');
        rows.append(row);
        i = end - 1;
    }
    return rows;
}

QString openItems(const QString &folder, int maxBytes)
{
    if (!checkFolder(folder).isEmpty()) {
        return {};
    }
    const ListFile file = readList(filePath(folder));
    if (!file.exists || !file.error.isEmpty()) {
        return {};
    }
    QString out;
    QString pendingHeading; // shown only when an open item follows
    for (const Row &row : parse(file.text)) {
        if (row.heading) {
            pendingHeading = row.text + u":\n"_s;
            continue;
        }
        if (row.done) {
            continue;
        }
        if (!pendingHeading.isEmpty() && !out.isEmpty()) {
            out += u'\n'; // else Markdown runs the heading into the item above
        }
        out += pendingHeading + itemLines(false, summaryOf(row.text), 2) + u'\n';
        pendingHeading.clear();
        if (out.toUtf8().size() > maxBytes) {
            out += u"… (more in %1)\n"_s.arg(fileName());
            break;
        }
    }
    return out;
}

QString toolAdd(const QString &folder, const QString &text, const QString &section, QString *answer)
{
    if (QString error = checkFolder(folder); !error.isEmpty()) {
        return error;
    }
    if (text.trimmed().isEmpty()) {
        return u"The item's text is empty."_s;
    }
    const QString path = filePath(folder);
    const ListFile file = readList(path);
    if (!file.error.isEmpty()) {
        return file.error;
    }
    if (QString error = writeList(path, withItem(file.text, itemLines(false, text, 2), section.trimmed()), file.crlf); !error.isEmpty()) {
        return error;
    }
    *answer = u"Added to %1: %2\n\n%3"_s.arg(fileName(), shortText(text), openNow(folder));
    return {};
}

QString toolDone(const QString &folder, const QString &contains, QString *answer)
{
    if (QString error = checkFolder(folder); !error.isEmpty()) {
        return error;
    }
    const QString needle = contains.trimmed();
    if (needle.isEmpty()) {
        return u"`contains` is empty: give some of the item's text."_s;
    }
    const QString path = filePath(folder);
    const ListFile file = readList(path);
    if (!file.exists) {
        return u"There is no %1 yet."_s.arg(fileName());
    }
    if (!file.error.isEmpty()) {
        return file.error;
    }
    QList<Row> matches;
    for (const Row &row : parse(file.text)) {
        if (!row.heading && !row.done && row.text.contains(needle, Qt::CaseInsensitive)) {
            matches.append(row);
        }
    }
    if (matches.isEmpty()) {
        return u"No open item in %1 contains \"%2\".\n\n%3"_s.arg(fileName(), needle, openNow(folder));
    }
    if (matches.size() > 1) {
        QStringList listed;
        for (const Row &row : std::as_const(matches)) {
            listed.append(u"- [ ] "_s + shortText(row.text));
        }
        return u"%1 open items contain \"%2\"; give more of the one to tick:\n%3"_s.arg(matches.size()).arg(needle, listed.join(u'\n'));
    }
    const Row &item = matches.first();
    QStringList lines = file.text.split(u'\n');
    QString first = lines.at(item.firstLine);
    lines[item.firstLine] = first.left(2) + u"[x] "_s + markOf(first.mid(2)).second;
    if (QString error = writeList(path, lines.join(u'\n'), file.crlf); !error.isEmpty()) {
        return error;
    }
    *answer = u"Ticked: %1\n\n%2"_s.arg(shortText(item.text), openNow(folder));
    return {};
}
} // namespace Todo

TodoList::TodoList(QObject *parent)
    : QAbstractListModel(parent)
{
    m_reloadTimer.setSingleShot(true);
    m_reloadTimer.setInterval(150);
    connect(&m_reloadTimer, &QTimer::timeout, this, &TodoList::reload);
    connect(&m_watcher, &QFileSystemWatcher::fileChanged, &m_reloadTimer, qOverload<>(&QTimer::start));
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, &m_reloadTimer, qOverload<>(&QTimer::start));
}

int TodoList::rowCount(const QModelIndex &parent) const
{
    return parent.isValid() ? 0 : int(m_rows.size());
}

QVariant TodoList::data(const QModelIndex &index, int role) const
{
    if (!index.isValid() || index.row() >= m_rows.size()) {
        return {};
    }
    const Todo::Row &row = m_rows.at(index.row());
    switch (role) {
    case HeadingRole:
        return row.heading;
    case LevelRole:
        return row.level;
    case DoneRole:
        return row.done;
    case TextRole:
        return row.text;
    case SectionRole:
        return row.section;
    case LineRole:
        return row.firstLine + 1;
    }
    return {};
}

QHash<int, QByteArray> TodoList::roleNames() const
{
    return {
        {HeadingRole, "heading"},
        {LevelRole, "level"},
        {DoneRole, "done"},
        {TextRole, "text"},
        {SectionRole, "section"},
        {LineRole, "line"},
    };
}

void TodoList::setFolder(const QString &folder)
{
    const QString value = !folder.isEmpty() && QFileInfo(folder).isDir() ? QDir(folder).absolutePath() : QString();
    if (value == m_folder) {
        return;
    }
    if (!m_watcher.files().isEmpty()) {
        m_watcher.removePaths(m_watcher.files());
    }
    if (!m_watcher.directories().isEmpty()) {
        m_watcher.removePaths(m_watcher.directories());
    }
    beginResetModel();
    m_folder = value;
    m_text.clear();
    m_exists = false;
    m_all.clear();
    m_rows.clear();
    endResetModel();
    m_lastChange.clear();
    m_undoText.clear();
    m_undoAfter.clear();
    Q_EMIT lastChangeChanged();
    Q_EMIT folderChanged();
    Q_EMIT listChanged();
    reload();
}

QString TodoList::filePath() const
{
    return Todo::filePath(m_folder);
}

int TodoList::openCount() const
{
    return int(std::count_if(m_all.cbegin(), m_all.cend(), [](const Todo::Row &row) {
        return !row.heading && !row.done;
    }));
}

int TodoList::doneCount() const
{
    return int(std::count_if(m_all.cbegin(), m_all.cend(), [](const Todo::Row &row) {
        return !row.heading && row.done;
    }));
}

QStringList TodoList::sections() const
{
    QStringList out;
    for (const Todo::Row &row : m_all) {
        if (row.heading && !out.contains(row.text)) {
            out.append(row.text);
        }
    }
    return out;
}

void TodoList::setHideDone(bool hide)
{
    if (hide == m_hideDone) {
        return;
    }
    m_hideDone = hide;
    // Not a reset: the done rows are removed or put back one by one, so the
    // view can slide them away or fade them in.
    load(true);
    Q_EMIT hideDoneChanged();
}

void TodoList::reload()
{
    load(false);
}

void TodoList::load(bool force)
{
    if (m_folder.isEmpty()) {
        return;
    }
    const ListFile file = readList(filePath());
    if (!force && file.exists == m_exists && file.text == m_text) {
        watch();
        return;
    }
    m_exists = file.exists;
    m_text = file.text;
    m_all = Todo::parse(file.text);

    QList<Todo::Row> shown;
    if (m_hideDone) {
        // Headings only with an open item under them.
        for (int i = 0; i < m_all.size(); ++i) {
            const Todo::Row &row = m_all.at(i);
            if (row.heading) {
                bool open = false;
                for (int k = i + 1; k < m_all.size() && !m_all.at(k).heading; ++k) {
                    open = open || !m_all.at(k).done;
                }
                if (open) {
                    shown.append(row);
                }
            } else if (!row.done) {
                shown.append(row);
            }
        }
    } else {
        shown = m_all;
    }
    showRows(shown);
    watch();
    if (!m_undoAfter.isNull() && m_text != m_undoAfter) {
        // Changed elsewhere since (the agent, an editor): undo would lose that.
        m_undoText.clear();
        m_undoAfter = QString();
        m_lastChange.clear();
        Q_EMIT lastChangeChanged();
    }
    Q_EMIT listChanged();
}

void TodoList::showRows(const QList<Todo::Row> &rows)
{
    // Only the rows that changed are removed or inserted, so the view keeps
    // its place and can animate them: one item ticked, added or deleted, or
    // the done items hidden or shown again (rows scattered through the list).
    const auto same = [](const Todo::Row &a, const Todo::Row &b) {
        return a.heading == b.heading && a.level == b.level && a.done == b.done && a.text == b.text;
    };
    // The rows of `from` (from `start`, `count` of them) that are not in
    // `in` in the same order (its rows from `start`, `inCount` of them), or
    // nothing when `in` doesn't hold all of the others in order.
    const auto extraRows = [&same](const QList<Todo::Row> &from, const QList<Todo::Row> &in, int start, int count,
                                   int inCount) -> std::optional<QList<int>> {
        QList<int> extra;
        int k = 0;
        for (int i = 0; i < count; ++i) {
            if (k < inCount && same(from.at(start + i), in.at(start + k))) {
                ++k;
            } else {
                extra.append(start + i);
            }
        }
        if (k < inCount) {
            return std::nullopt;
        }
        return extra;
    };
    // Consecutive row numbers as runs: (first, count).
    const auto runs = [](const QList<int> &rows) {
        QList<std::pair<int, int>> result;
        for (const int row : rows) {
            if (!result.isEmpty() && result.last().first + result.last().second == row) {
                ++result.last().second;
            } else {
                result.append({row, 1});
            }
        }
        return result;
    };
    const int oldCount = int(m_rows.size());
    const int newCount = int(rows.size());
    int prefix = 0;
    while (prefix < oldCount && prefix < newCount && same(m_rows.at(prefix), rows.at(prefix))) {
        ++prefix;
    }
    int suffix = 0;
    while (suffix < oldCount - prefix && suffix < newCount - prefix && same(m_rows.at(oldCount - 1 - suffix), rows.at(newCount - 1 - suffix))) {
        ++suffix;
    }
    const int oldMiddle = oldCount - prefix - suffix;
    const int newMiddle = newCount - prefix - suffix;
    const std::optional<QList<int>> removed =
        oldMiddle > newMiddle ? extraRows(m_rows, rows, prefix, oldMiddle, newMiddle) : std::nullopt;
    const std::optional<QList<int>> added =
        newMiddle > oldMiddle ? extraRows(rows, m_rows, prefix, newMiddle, oldMiddle) : std::nullopt;
    if (oldMiddle == newMiddle) {
        m_rows = rows;
        if (oldMiddle > 0) {
            Q_EMIT dataChanged(index(prefix), index(prefix + oldMiddle - 1));
        }
    } else if (removed) {
        // Only rows gone (e.g. the done ones hidden): remove each run, from
        // the end so the earlier row numbers stay right.
        const auto gone = runs(*removed);
        for (auto run = gone.crbegin(); run != gone.crend(); ++run) {
            beginRemoveRows({}, run->first, run->first + run->second - 1);
            m_rows.remove(run->first, run->second);
            endRemoveRows();
        }
        m_rows = rows; // the kept rows' line numbers may have changed
    } else if (added) {
        // Only rows new (e.g. the done ones shown again): insert each run in
        // order, so each lands where it is in the new list.
        for (const auto &[first, count] : runs(*added)) {
            beginInsertRows({}, first, first + count - 1);
            for (int i = 0; i < count; ++i) {
                m_rows.insert(first + i, rows.at(first + i));
            }
            endInsertRows();
        }
        m_rows = rows;
    } else {
        if (oldMiddle > 0) {
            beginRemoveRows({}, prefix, prefix + oldMiddle - 1);
            m_rows.remove(prefix, oldMiddle);
            endRemoveRows();
        }
        if (newMiddle > 0) {
            beginInsertRows({}, prefix, prefix + newMiddle - 1);
            for (int i = 0; i < newMiddle; ++i) {
                m_rows.insert(prefix + i, rows.at(prefix + i));
            }
            endInsertRows();
        }
        m_rows = rows;
    }
    if (!m_rows.isEmpty()) {
        Q_EMIT dataChanged(index(0), index(int(m_rows.size()) - 1), {LineRole, SectionRole});
    }
}

void TodoList::watch()
{
    if (m_folder.isEmpty()) {
        return;
    }
    if (!m_watcher.directories().contains(m_folder)) {
        m_watcher.addPath(m_folder);
    }
    // Editors that save by renaming drop the file's watch; add it again.
    const QString path = filePath();
    if (m_exists && !m_watcher.files().contains(path)) {
        m_watcher.addPath(path);
    }
}

QString TodoList::write(const QString &text, const QString &description)
{
    const QString path = filePath();
    const ListFile before = readList(path);
    if (!before.error.isEmpty()) {
        return before.error;
    }
    if (QString error = writeList(path, text, before.crlf); !error.isEmpty()) {
        return error;
    }
    m_undoText = before.text;
    m_undoAfter = text.endsWith(u'\n') ? text : text + u'\n';
    m_undoCreated = !before.exists;
    m_lastChange = description;
    Q_EMIT lastChangeChanged();
    reload();
    return {};
}

QString TodoList::add(const QString &text, const QString &section)
{
    if (m_folder.isEmpty()) {
        return u"Open a project folder first."_s;
    }
    if (text.trimmed().isEmpty()) {
        return {};
    }
    reload();
    return write(withItem(m_text, itemLines(false, text, 2), section.trimmed()), u"Added “%1”"_s.arg(shortText(text)));
}

QString TodoList::changeItem(int row, const std::optional<QString> &newLines, const QString &description)
{
    if (row < 0 || row >= m_rows.size() || m_rows.at(row).heading) {
        return u"That item is gone."_s;
    }
    const Todo::Row target = m_rows.at(row);
    // The file may have changed since it was shown (the agent, an editor).
    const ListFile file = readList(filePath());
    if (!file.error.isEmpty()) {
        return file.error;
    }
    const QList<Todo::Row> rows = Todo::parse(file.text);
    const Todo::Row *found = nullptr;
    for (const Todo::Row &r : rows) {
        if (!r.heading && r.raw == target.raw && (!found || r.firstLine == target.firstLine)) {
            found = &r;
        }
    }
    if (!found) {
        reload();
        return u"The list changed in the meantime; look again and retry."_s;
    }
    QStringList lines = file.text.split(u'\n');
    lines.remove(found->firstLine, found->lineCount);
    if (newLines) {
        const QStringList parts = newLines->split(u'\n');
        for (int i = 0; i < parts.size(); ++i) {
            lines.insert(found->firstLine + i, parts.at(i));
        }
    }
    return write(lines.join(u'\n'), description);
}

QString TodoList::setDone(int row, bool done)
{
    if (row < 0 || row >= m_rows.size() || m_rows.at(row).heading) {
        return u"That item is gone."_s;
    }
    const Todo::Row &item = m_rows.at(row);
    QStringList lines = item.raw.split(u'\n');
    lines[0] = lines.at(0).left(2) + (done ? u"[x] "_s : u"[ ] "_s) + markOf(lines.at(0).mid(2)).second;
    return changeItem(row, lines.join(u'\n'), (done ? u"Ticked “%1”"_s : u"Unticked “%1”"_s).arg(shortText(item.text)));
}

QString TodoList::edit(int row, const QString &text)
{
    if (row < 0 || row >= m_rows.size() || m_rows.at(row).heading) {
        return u"That item is gone."_s;
    }
    const Todo::Row &item = m_rows.at(row);
    if (text.trimmed().isEmpty()) {
        return remove(row);
    }
    if (text.trimmed() == item.text.trimmed()) {
        return {};
    }
    return changeItem(row, itemLines(item.done, text, item.indent), u"Edited “%1”"_s.arg(shortText(text)));
}

QString TodoList::remove(int row)
{
    if (row < 0 || row >= m_rows.size() || m_rows.at(row).heading) {
        return u"That item is gone."_s;
    }
    return changeItem(row, std::nullopt, u"Deleted “%1”"_s.arg(shortText(m_rows.at(row).text)));
}

QString TodoList::clearDone()
{
    const ListFile file = readList(filePath());
    if (!file.error.isEmpty()) {
        return file.error;
    }
    QStringList lines = file.text.split(u'\n');
    const QList<Todo::Row> rows = Todo::parse(file.text);
    int removed = 0;
    for (auto it = rows.crbegin(); it != rows.crend(); ++it) {
        if (!it->heading && it->done) {
            lines.remove(it->firstLine, it->lineCount);
            ++removed;
        }
    }
    if (removed == 0) {
        return {};
    }
    return write(lines.join(u'\n'), removed == 1 ? u"Deleted 1 done item"_s : u"Deleted %1 done items"_s.arg(removed));
}

QString TodoList::undo()
{
    if (m_undoAfter.isNull()) {
        return {};
    }
    const QString path = filePath();
    const ListFile file = readList(path);
    if (file.text != m_undoAfter) {
        return u"The list changed since, so that can't be undone."_s;
    }
    if (m_undoCreated) {
        QFile::remove(path);
    } else if (QString error = writeList(path, m_undoText, file.crlf); !error.isEmpty()) {
        return error;
    }
    m_undoText.clear();
    m_undoAfter = QString();
    m_lastChange.clear();
    Q_EMIT lastChangeChanged();
    reload();
    return {};
}
