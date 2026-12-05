import QtQuick
import org.kde.notification
import io.github.plasmallm.backend

// Tells the user just before the agent captures the desktop (its screenshot
// tool), since the capture itself is silent. The session hides the notice half
// a second before the capture, so it isn't in the picture. Each notice is its
// own notification, marked transient so it doesn't stay in the history.
Item {
    id: notice

    required property AgentSession session
    property var current: null

    // For logs (the preview's --verbose).
    signal toggled(bool shown)

    Component {
        id: notificationComponent
        Notification {
            componentName: "plasma_workspace"
            eventId: "notification"
            iconName: "camera-photo"
            title: i18n("Taking a screenshot")
            hints: ({ "transient": true })
        }
    }

    Connections {
        target: notice.session
        function onDesktopScreenshotNotice(visible, captureInMs) {
            if (notice.current) {
                notice.current.close();
                notice.current.destroy(2000);
                notice.current = null;
            }
            if (visible) {
                notice.current = notificationComponent.createObject(notice, {
                    text: captureInMs > 2500
                          ? i18n("The agent takes a screenshot of your desktop in %1 seconds.", Math.round(captureInMs / 1000))
                          : i18n("The agent is taking a screenshot of your desktop."),
                });
                notice.current.sendEvent();
            }
            notice.toggled(visible);
        }
    }
}
