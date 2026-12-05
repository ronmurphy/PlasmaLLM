#include "screenshots.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QPainter>
#include <QPixmap>
#include <QProcess>
#include <QQuickItem>
#include <QQuickWindow>
#include <QScreen>
#include <QStandardPaths>
#include <QTimer>

#include <memory>

using namespace Qt::StringLiterals;

namespace
{
constexpr int KeepScreenshots = 20;
constexpr qsizetype MaxPngBytes = 1200 * 1024;
constexpr int CommandTimeoutMs = 30000;
// Spectacle can hand the capture to an instance that is already running and
// exit before the file is written; wait a little for it.
constexpr int FileWaitMs = 5000;

// Calls `done` at most once, even if several paths finish.
Screenshots::Callback once(Screenshots::Callback done)
{
    auto called = std::make_shared<bool>(false);
    return [called, done = std::move(done)](const QImage &image, const QString &error) {
        if (!*called) {
            *called = true;
            done(image, error);
        }
    };
}

QStringList desktopCommand(QString *error)
{
    const QString custom = qEnvironmentVariable("PLASMALLM_SCREENSHOT_COMMAND").trimmed();
    if (!custom.isEmpty()) {
        return QProcess::splitCommand(custom);
    }
    if (!QGuiApplication::platformName().startsWith(u"wayland"_s)) {
        return {}; // Qt can grab the screens itself
    }
    // Wayland doesn't let apps read the screen; the desktop's own tool can.
    const QString spectacle = QStandardPaths::findExecutable(u"spectacle"_s);
    if (!spectacle.isEmpty()) {
        return {spectacle, u"--background"_s, u"--nonotify"_s, u"--new-instance"_s, u"--fullscreen"_s, u"--output"_s, u"%f"_s};
    }
    const QString grim = QStandardPaths::findExecutable(u"grim"_s);
    if (!grim.isEmpty()) {
        return {grim, u"%f"_s};
    }
    *error = u"Desktop screenshots need Spectacle (KDE) or grim on Wayland, and neither is installed. "
             "Another tool can be set with PLASMALLM_SCREENSHOT_COMMAND (\"%f\" is the file to write)."_s;
    return {};
}

void grabScreensWithQt(const Screenshots::Callback &done)
{
    const QList<QScreen *> screens = QGuiApplication::screens();
    QRect virtualGeometry;
    qreal dpr = 1;
    for (QScreen *screen : screens) {
        virtualGeometry |= screen->geometry();
        dpr = qMax(dpr, screen->devicePixelRatio());
    }
    if (virtualGeometry.isEmpty()) {
        done({}, u"No screens to capture."_s);
        return;
    }
    QImage canvas((virtualGeometry.size() * dpr), QImage::Format_RGB32);
    canvas.fill(Qt::black);
    QPainter painter(&canvas);
    bool any = false;
    for (QScreen *screen : screens) {
        const QPixmap pixmap = screen->grabWindow(0);
        if (pixmap.isNull()) {
            continue;
        }
        any = true;
        const QRect geometry = screen->geometry();
        const QRect target((geometry.topLeft() - virtualGeometry.topLeft()) * dpr, geometry.size() * dpr);
        painter.drawPixmap(target, pixmap);
    }
    painter.end();
    if (!any) {
        done({}, u"Couldn't capture the screen on this system (%1)."_s.arg(QGuiApplication::platformName()));
        return;
    }
    done(canvas, {});
}

void waitForImage(const QString &path, const QString &failure, QObject *context, const Screenshots::Callback &done, int waitedMs = 0)
{
    const QFileInfo info(path);
    if (info.exists() && info.size() > 0) {
        QImage image(path);
        if (!image.isNull() || waitedMs >= FileWaitMs) {
            QFile::remove(path);
            done(image, image.isNull() ? failure : QString());
            return;
        }
    } else if (waitedMs >= FileWaitMs) {
        done({}, failure);
        return;
    }
    QTimer::singleShot(200, context, [=] {
        waitForImage(path, failure, context, done, waitedMs + 200);
    });
}
}

namespace Screenshots
{
void captureItem(QQuickItem *item, QQuickItem *outer, const QColor &background, QObject *context, Callback done)
{
    Q_UNUSED(context)
    done = once(std::move(done));
    QQuickWindow *window = item ? item->window() : nullptr;
    if (!window || !item->isVisible() || !window->isVisible() || item->width() < 1 || item->height() < 1) {
        done({}, u"The Plasma LLM window isn't showing right now (it may be minimized, or this chat's tab isn't the one in front), so it can't be captured."_s);
        return;
    }
    // The window as it is drawn (its background included), cut to
    // the item. Grabbing just the item would leave its transparent parts empty.
    const QImage frame = window->grabWindow();
    if (frame.isNull()) {
        done({}, u"Couldn't capture the Plasma LLM window."_s);
        return;
    }
    const qreal dpr = frame.devicePixelRatio();
    QQuickItem *shown = outer && outer->window() == window && outer->isVisible() ? outer : item;
    const QRectF scene = shown->mapRectToScene(QRectF(0, 0, shown->width(), shown->height()));
    const QRect area = QRect(QPoint(qRound(scene.x() * dpr), qRound(scene.y() * dpr)), QSize(qRound(scene.width() * dpr), qRound(scene.height() * dpr)))
                           .intersected(QRect(QPoint(0, 0), frame.size()));
    if (area.isEmpty()) {
        done({}, u"The Plasma LLM window isn't showing right now (it may be minimized, or this chat's tab isn't the one in front), so it can't be captured."_s);
        return;
    }
    QImage opaque(area.size(), QImage::Format_RGB32);
    opaque.fill(background);
    QPainter painter(&opaque);
    painter.drawImage(QPoint(0, 0), frame, area);
    painter.end();
    done(opaque, {});
}

void captureDesktop(QObject *context, Callback done)
{
    done = once(std::move(done));
    QString error;
    QStringList command = desktopCommand(&error);
    if (!error.isEmpty()) {
        done({}, error);
        return;
    }
    if (command.isEmpty()) {
        grabScreensWithQt(done);
        return;
    }

    static int counter = 0;
    const QString path = QDir::temp().filePath(u"plasmallm-screenshot-%1-%2.png"_s.arg(QCoreApplication::applicationPid()).arg(++counter));
    QFile::remove(path);
    bool placed = false;
    for (QString &arg : command) {
        if (arg.contains(u"%f"_s)) {
            arg.replace(u"%f"_s, path);
            placed = true;
        }
    }
    if (!placed) {
        command.append(path);
    }

    auto *process = new QProcess(context);
    process->setProgram(command.takeFirst());
    process->setArguments(command);
    process->setProcessChannelMode(QProcess::MergedChannels);
    const QString program = QFileInfo(process->program()).fileName();
    QObject::connect(process, &QProcess::errorOccurred, context, [process, program, done](QProcess::ProcessError processError) {
        if (processError == QProcess::FailedToStart) {
            done({}, u"Couldn't run %1 to take the screenshot."_s.arg(program));
            process->deleteLater();
        }
    });
    QObject::connect(process, &QProcess::finished, context, [process, program, path, context, done](int exitCode, QProcess::ExitStatus status) {
        const QString output = QString::fromLocal8Bit(process->readAll()).trimmed().left(500);
        process->deleteLater();
        QString failure = status == QProcess::CrashExit ? u"%1 crashed while taking the screenshot."_s.arg(program)
                                                        : u"%1 didn't produce a screenshot (exit code %2)."_s.arg(program).arg(exitCode);
        if (!output.isEmpty()) {
            failure += u" Its output: "_s + output;
        }
        waitForImage(path, failure, context, done);
    });
    QTimer::singleShot(CommandTimeoutMs, process, [process] {
        process->kill();
    });
    process->start();
}

Encoded encodeForModel(const QImage &image, int maxSide)
{
    QImage scaled = image;
    if (qMax(image.width(), image.height()) > maxSide) {
        scaled = image.scaled(maxSide, maxSide, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    QByteArray png;
    {
        QBuffer buffer(&png);
        buffer.open(QIODevice::WriteOnly);
        scaled.save(&buffer, "PNG");
    }
    if (png.size() <= MaxPngBytes) {
        return {png, u"image/png"_s, scaled.size()};
    }
    QByteArray jpeg;
    {
        QBuffer buffer(&jpeg);
        buffer.open(QIODevice::WriteOnly);
        scaled.convertToFormat(QImage::Format_RGB888).save(&buffer, "JPEG", 85);
    }
    return {jpeg, u"image/jpeg"_s, scaled.size()};
}

QString saveToCache(const QImage &image, const QString &label)
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation) + u"/plasmallm/screenshots"_s;
    if (!QDir().mkpath(dir)) {
        return {};
    }
    const QString path = dir + u'/' + QDateTime::currentDateTime().toString(u"yyyyMMdd-HHmmss-zzz"_s) + u'-' + label + u".png"_s;
    if (!image.save(path, "PNG")) {
        return {};
    }
    const QFileInfoList files = QDir(dir).entryInfoList({u"*.png"_s}, QDir::Files, QDir::Time); // newest first
    for (qsizetype i = KeepScreenshots; i < files.size(); ++i) {
        QFile::remove(files.at(i).absoluteFilePath());
    }
    return path;
}
}
