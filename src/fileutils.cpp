#include "fileutils.h"
#include "linediff.h"

#include <QClipboard>
#include <QDateTime>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QImageReader>
#include <QLocale>
#include <QMimeData>
#include <QMimeDatabase>
#include <QProcess>
#include <QQuickTextDocument>
#include <QStandardPaths>
#include <QTextDocument>

using namespace Qt::StringLiterals;

FileUtils::FileUtils(QObject *parent)
    : QObject(parent)
{
}

QVariantMap FileUtils::readTextFile(const QString &path, int maxBytes) const
{
    QVariantMap result;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        result.insert(u"ok"_s, false);
        result.insert(u"error"_s, file.errorString());
        return result;
    }
    const qint64 size = file.size();
    const QByteArray data = file.read(maxBytes);
    result.insert(u"ok"_s, true);
    result.insert(u"text"_s, QString::fromUtf8(data));
    result.insert(u"truncated"_s, size > data.size());
    result.insert(u"size"_s, size);
    return result;
}

QString FileUtils::fileKind(const QString &path) const
{
    const QFileInfo info(path);
    if (!info.exists()) {
        return u"missing"_s;
    }
    if (info.isDir()) {
        return u"directory"_s;
    }
    static QMimeDatabase db;
    const QMimeType mime = db.mimeTypeForFile(info);
    if (mime.name().startsWith(u"image/"_s)) {
        const auto supported = QImageReader::supportedMimeTypes();
        if (supported.contains(mime.name().toLatin1())) {
            return u"image"_s;
        }
    }
    if (mime.inherits(u"text/plain"_s)) {
        return u"text"_s;
    }
    // Sniff: no NUL bytes in the first 8 KiB => treat as text.
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return u"binary"_s;
    }
    const QByteArray head = file.read(8192);
    return head.contains('\0') ? u"binary"_s : u"text"_s;
}

QString FileUtils::mimeType(const QString &path) const
{
    static QMimeDatabase db;
    return db.mimeTypeForFile(path).name();
}

QString FileUtils::iconName(const QString &path) const
{
    const QFileInfo info(path);
    if (info.isDir()) {
        return u"folder"_s;
    }
    static QMimeDatabase db;
    const QMimeType mime = db.mimeTypeForFile(info, QMimeDatabase::MatchExtension);
    return mime.iconName().isEmpty() ? mime.genericIconName() : mime.iconName();
}

bool FileUtils::exists(const QString &path) const
{
    return !path.isEmpty() && QFileInfo::exists(path);
}

bool FileUtils::isDir(const QString &path) const
{
    return QFileInfo(path).isDir();
}

qint64 FileUtils::fileSize(const QString &path) const
{
    return QFileInfo(path).size();
}

QString FileUtils::formatSize(qint64 bytes) const
{
    return QLocale().formattedDataSize(bytes);
}

QString FileUtils::fileName(const QString &path) const
{
    if (path.isEmpty()) {
        return {};
    }
    QString clean = QDir::cleanPath(path);
    if (clean == QDir::homePath()) {
        return u"~"_s;
    }
    const QString name = QFileInfo(clean).fileName();
    return name.isEmpty() ? clean : name;
}

QString FileUtils::parentDir(const QString &path) const
{
    return QFileInfo(path).absolutePath();
}

QString FileUtils::displayPath(const QString &path, const QString &root) const
{
    if (path.isEmpty()) {
        return {};
    }
    const QString clean = QDir::cleanPath(path);
    if (!root.isEmpty()) {
        const QString cleanRoot = QDir::cleanPath(root);
        if (clean == cleanRoot) {
            return u"."_s;
        }
        if (clean.startsWith(cleanRoot + u'/')) {
            return clean.mid(cleanRoot.size() + 1);
        }
    }
    const QString home = QDir::homePath();
    if (clean == home) {
        return u"~"_s;
    }
    if (clean.startsWith(home + u'/')) {
        return u"~"_s + clean.mid(home.size());
    }
    return clean;
}

QString FileUtils::localPath(const QVariant &urlOrPath) const
{
    if (urlOrPath.metaType() == QMetaType::fromType<QUrl>()) {
        const QUrl url = urlOrPath.toUrl();
        return url.isLocalFile() ? url.toLocalFile() : url.toString();
    }
    const QString text = urlOrPath.toString();
    if (text.startsWith(u"file:"_s)) {
        return QUrl(text).toLocalFile();
    }
    if (text.startsWith(u"~/"_s)) {
        return QDir::homePath() + text.mid(1);
    }
    return text;
}

QUrl FileUtils::fileUrl(const QString &path) const
{
    return path.isEmpty() ? QUrl() : QUrl::fromLocalFile(path);
}

QString FileUtils::absolutePath(const QString &path, const QString &base) const
{
    if (path.isEmpty()) {
        return {};
    }
    const QString local = localPath(path);
    if (QDir::isAbsolutePath(local)) {
        return QDir::cleanPath(local);
    }
    return QDir::cleanPath(QDir(base.isEmpty() ? QDir::homePath() : base).absoluteFilePath(local));
}

QString FileUtils::homePath() const
{
    return QDir::homePath();
}

void FileUtils::setIndentWidth(QObject *textDocument, qreal width) const
{
    if (auto *quick = qobject_cast<QQuickTextDocument *>(textDocument); quick && quick->textDocument()) {
        quick->textDocument()->setIndentWidth(width);
    }
}

void FileUtils::copyToClipboard(const QString &text) const
{
    if (auto *clipboard = QGuiApplication::clipboard()) {
        clipboard->setText(text);
    }
}

namespace
{
// Text that only names files or links (one per line), as apps put next to a
// copied picture or file. Other text is pasted as text.
bool onlyLinks(const QString &text)
{
    const QStringList lines = text.split(u'\n', Qt::SkipEmptyParts);
    for (const QString &raw : lines) {
        const QString line = raw.trimmed();
        if (line.isEmpty()) {
            continue;
        }
        if (QDir::isAbsolutePath(line)) {
            if (!QFileInfo::exists(line)) {
                return false;
            }
            continue;
        }
        const QUrl url(line, QUrl::StrictMode);
        if (!url.isValid() || url.scheme().isEmpty() || line.contains(u' ')) {
            return false;
        }
    }
    return true;
}
}

QStringList FileUtils::pastedFiles() const
{
    const QClipboard *clipboard = QGuiApplication::clipboard();
    const QMimeData *mime = clipboard ? clipboard->mimeData() : nullptr;
    if (!mime || (mime->hasText() && !onlyLinks(mime->text()))) {
        return {};
    }
    QStringList files;
    for (const QUrl &url : mime->urls()) {
        if (url.isLocalFile() && QFileInfo(url.toLocalFile()).isFile()) {
            files.append(url.toLocalFile());
        }
    }
    if (!mime->hasImage()) {
        return files;
    }
    // A picture. Apps that also offer a file for it (Spectacle) keep that in a
    // temporary folder that goes away when they close, so keep our own copy,
    // under that file's name when there is one.
    const QImage image = qvariant_cast<QImage>(mime->imageData());
    if (image.isNull()) {
        return files;
    }
    QString name = files.size() == 1 ? QFileInfo(files.first()).completeBaseName() : QString();
    if (name.isEmpty()) {
        name = u"Pasted image "_s + QDateTime::currentDateTime().toString(u"yyyy-MM-dd HH.mm.ss"_s);
    }
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + u"/plasmallm/pasted"_s;
    QDir().mkpath(dir);
    const QString path = dir + u'/' + name + u".png"_s;
    if (!image.save(path, "PNG")) {
        return files;
    }
    return {path};
}

bool FileUtils::openExternally(const QString &path) const
{
    return QDesktopServices::openUrl(QUrl::fromLocalFile(path));
}

QVariantList FileUtils::diffLines(const QString &oldText, const QString &newText) const
{
    return LineDiff::toVariant(LineDiff::compute(oldText, newText));
}

namespace
{
// As the terminal itself picks it (qmltermwidget's KSession).
QString usualShell()
{
    const QString shell = qEnvironmentVariable("SHELL");
    return shell.isEmpty() ? u"/bin/bash"_s : shell;
}
}

QVariantList FileUtils::shells() const
{
    QVariantList shells{QVariantMap{{u"value"_s, QString()}, {u"name"_s, QFileInfo(usualShell()).fileName()}, {u"usual"_s, true}}};
    for (const QString &name : {u"bash"_s, u"zsh"_s, u"fish"_s}) {
        if (!QStandardPaths::findExecutable(name).isEmpty()) {
            shells.append(QVariantMap{{u"value"_s, name}, {u"name"_s, name}, {u"usual"_s, false}});
        }
    }
    return shells;
}

QVariantMap FileUtils::shellStart(const QString &choice, bool plain) const
{
    // A shell no longer installed: the usual one.
    QString program = choice.isEmpty() ? QString() : QStandardPaths::findExecutable(choice);
    if (program.isEmpty()) {
        program = usualShell();
    }
    QStringList args;
    QStringList environment;
    if (plain) {
        const QString name = QFileInfo(program).fileName();
        if (name == u"bash") {
            args = {u"--noprofile"_s, u"--norc"_s};
            environment = {u"PS1=\\W \\$ "_s};
        } else if (name == u"zsh") {
            args = {u"-f"_s};
            environment = {u"PS1=%1~ $ "_s};
        } else if (name == u"fish") {
            args = {u"--no-config"_s, u"-C"_s,
                    u"set -g fish_greeting; function fish_prompt; printf '%s $ ' (string replace -r '.*/' '' -- $PWD); end"_s};
        } else {
            // sh, dash and the like: no startup files to skip without $ENV.
            environment = {u"PS1=$ "_s, u"ENV="_s};
        }
    }
    return {{u"program"_s, program}, {u"args"_s, args}, {u"environment"_s, environment}};
}

QString FileUtils::openTerminal(const QString &folder) const
{
    const QString dir = QFileInfo(folder).isDir() ? folder : QDir::homePath();
#if defined(Q_OS_WIN)
    // Windows Terminal when there is one, else a command prompt.
    const QString wt = QStandardPaths::findExecutable(u"wt"_s);
    if (!wt.isEmpty() && QProcess::startDetached(wt, {u"-d"_s, QDir::toNativeSeparators(dir)}, dir)) {
        return {};
    }
    if (QProcess::startDetached(u"cmd.exe"_s, {}, dir)) {
        return {};
    }
#elif defined(Q_OS_MACOS)
    if (QProcess::startDetached(u"open"_s, {u"-a"_s, u"Terminal"_s, dir})) {
        return {};
    }
#else
    // $TERMINAL if set, then the desktop's own, then the common ones. They
    // all open in the folder they are started in.
    QList<QStringList> candidates;
    const QStringList preferred = QProcess::splitCommand(qEnvironmentVariable("TERMINAL"));
    if (!preferred.isEmpty()) {
        candidates.append(preferred);
    }
    const QString desktop = qEnvironmentVariable("XDG_CURRENT_DESKTOP");
    QStringList names;
    if (desktop.contains(u"GNOME"_s)) {
        names << u"kgx"_s << u"gnome-terminal"_s;
    }
    names << u"konsole"_s << u"kgx"_s << u"gnome-terminal"_s << u"xfce4-terminal"_s << u"mate-terminal"_s << u"lxterminal"_s
          << u"tilix"_s << u"wezterm"_s << u"kitty"_s << u"alacritty"_s << u"foot"_s << u"xterm"_s << u"x-terminal-emulator"_s;
    for (const QString &name : std::as_const(names)) {
        candidates.append({name});
    }
    for (const QStringList &command : std::as_const(candidates)) {
        const QString program = QStandardPaths::findExecutable(command.first());
        if (!program.isEmpty() && QProcess::startDetached(program, command.mid(1), dir)) {
            return {};
        }
    }
#endif
    return u"No terminal program was found on this computer."_s;
}
