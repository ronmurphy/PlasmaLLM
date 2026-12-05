#pragma once

#include <QObject>
#include <QUrl>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

// File helpers for the QML side: reading text for the viewer, detecting
// images, path display, clipboard and "open with default app".
class FileUtils : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON

public:
    explicit FileUtils(QObject *parent = nullptr);

    // {ok, text, truncated, size, error}
    Q_INVOKABLE QVariantMap readTextFile(const QString &path, int maxBytes = 1024 * 1024) const;
    // "missing" | "directory" | "image" | "text" | "binary"
    Q_INVOKABLE QString fileKind(const QString &path) const;
    Q_INVOKABLE QString mimeType(const QString &path) const;
    Q_INVOKABLE QString iconName(const QString &path) const;
    Q_INVOKABLE bool exists(const QString &path) const;
    Q_INVOKABLE bool isDir(const QString &path) const;
    Q_INVOKABLE qint64 fileSize(const QString &path) const;
    Q_INVOKABLE QString formatSize(qint64 bytes) const;
    Q_INVOKABLE QString fileName(const QString &path) const;
    Q_INVOKABLE QString parentDir(const QString &path) const;
    // Relative to `root` when inside it, otherwise ~-abbreviated.
    Q_INVOKABLE QString displayPath(const QString &path, const QString &root = QString()) const;
    // Accepts a QUrl, "file://..." string or plain path; returns a local path.
    Q_INVOKABLE QString localPath(const QVariant &urlOrPath) const;
    Q_INVOKABLE QUrl fileUrl(const QString &path) const;
    Q_INVOKABLE QString absolutePath(const QString &path, const QString &base) const;
    Q_INVOKABLE QString homePath() const;
    Q_INVOKABLE void copyToClipboard(const QString &text) const;
    // What Ctrl+V in the message box attaches: the clipboard's picture, saved
    // to a file (a screenshot, an image copied in a browser), or the files
    // copied in a file manager. Empty when the clipboard holds text to paste
    // as text.
    Q_INVOKABLE QStringList pastedFiles() const;
    Q_INVOKABLE bool openExternally(const QString &path) const;
    // Opens the system's terminal in `folder`. Empty when it did, else why not.
    Q_INVOKABLE QString openTerminal(const QString &folder) const;
    // The shells the Terminal tab can start (Settings → Tools): your usual
    // one ($SHELL) first, then bash, zsh and fish where installed. Each
    // {value: "" for the usual one or the name, name, usual}.
    Q_INVOKABLE QVariantList shells() const;
    // How to start a shell, `choice` from shells(): {program, args,
    // environment}. Plain skips the shell's own startup files and gives a
    // short prompt with only the folder ("project $"), so its prompt shows no
    // login or computer name.
    Q_INVOKABLE QVariantMap shellStart(const QString &choice, bool plain) const;
    // Line diff for arbitrary texts, same format as tool-call diffs.
    Q_INVOKABLE QVariantList diffLines(const QString &oldText, const QString &newText) const;
    // A TextEdit's textDocument: how far each list level is indented (Qt's
    // default, 40 px, is a lot in a narrow panel).
    Q_INVOKABLE void setIndentWidth(QObject *textDocument, qreal width) const;
};
