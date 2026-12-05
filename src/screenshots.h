#pragma once

#include <QColor>
#include <QImage>
#include <QString>

#include <functional>

class QObject;
class QQuickItem;

// Screenshots for the agent's `screenshot` tool.
namespace Screenshots
{
// Gets the picture, or an error message for the agent. Called once.
using Callback = std::function<void(const QImage &image, const QString &error)>;

// What `item` shows (the app's own window) as the user sees it; any
// transparent parts are drawn on `background`. With an `outer` item holding
// `item` (the window's whole content, with its tab bar), that area is
// captured instead, as long as `item` is showing.
void captureItem(QQuickItem *item, QQuickItem *outer, const QColor &background, QObject *context, Callback done);

// Everything on the user's screens: $PLASMALLM_SCREENSHOT_COMMAND when set (a
// command line; "%f" is replaced by the file to write), else Spectacle or grim
// on Wayland, else Qt's own screen grab (X11, Windows, macOS).
void captureDesktop(QObject *context, Callback done);

struct Encoded {
    QByteArray data;
    QString mimeType;
    QSize size;
};
// Scaled to fit `maxSide` (larger images are scaled down by the model's API
// anyway) and encoded compactly: PNG, or JPEG when the PNG would be large.
Encoded encodeForModel(const QImage &image, int maxSide = 1568);

// Saves a full-size PNG in ~/.cache/plasmallm/screenshots (newest 20 kept)
// and returns its path, or an empty string.
QString saveToCache(const QImage &image, const QString &label);
}
