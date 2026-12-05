// plasmallm-preview: Plasma LLM's window (scripts/run.sh builds and starts
// it). QML is loaded straight from package/contents/ui, so a QML change needs
// only a restart.
//
//   plasmallm-preview [--cwd DIR] [--command CMD] [--resume last|none|ID]
//
// --agent-tools SOCKET makes it the agent's test window: the app's ui_* tools
// start it (with the mock agent and a home of its own) and read and drive it
// through that socket (agentinspector.h).
//
// Settings, the window size and recent folders are saved in
// ~/.config/plasmallm/plasmallm-preview.conf (or the file given with --config).
// The scripted options (--prompt, --auto-approve, --screenshot, ...) exist for
// automated smoke tests against tests/mock_agent.py.

#include "agentinspector.h"
#include "plasmallm-build.h" // made on each build, in the build folder

#include <QAccessible>
#include <QCommandLineParser>
#include <QCursor>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QGuiApplication>
#include <QIcon>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickWindow>
#include <QStandardPaths>
#include <QThread>
#include <QUrl>

#ifdef Q_OS_UNIX
#include <signal.h>
#endif

#include <KLocalizedContext>
#include <KLocalizedString>

using namespace Qt::StringLiterals;

int main(int argc, char **argv)
{
    if (qEnvironmentVariableIsEmpty("QT_QUICK_CONTROLS_STYLE")) {
        qputenv("QT_QUICK_CONTROLS_STYLE", "org.kde.desktop");
    }
    QGuiApplication app(argc, argv);
    app.setOrganizationName(u"plasmallm"_s);
    app.setApplicationName(u"plasmallm-preview"_s);
    app.setApplicationDisplayName(u"Plasma LLM"_s);
    // "0.2.111, build b111 c1cfde0" (TASKLIST item 54), for --version.
    app.setApplicationVersion(u"%1, build %2"_s.arg(QStringLiteral(PLASMALLM_VERSION), QStringLiteral(PLASMALLM_BUILD)));
    // Lets the taskbar show the launcher's name and icon (scripts/add-launcher.sh).
    if (!QStandardPaths::locate(QStandardPaths::ApplicationsLocation, u"plasmallm-preview.desktop"_s).isEmpty()) {
        app.setDesktopFileName(u"plasmallm-preview"_s);
    }
    app.setWindowIcon(QIcon::fromTheme(u"dialog-messages"_s));
    KLocalizedString::setApplicationDomain("plasma_applet_io.github.plasmallm");

    QCommandLineParser parser;
    parser.setApplicationDescription(u"Plasma LLM: chat with a coding agent (ACP) in a window."_s);
    parser.addHelpOption();
    parser.addVersionOption();
    const QCommandLineOption cwdOption(u"cwd"_s, u"Project folder (default: the last one used, else the current folder)."_s, u"dir"_s);
    const QCommandLineOption commandOption(u"command"_s, u"Agent command line for this run (default: the one in Settings)."_s, u"command"_s);
    const QCommandLineOption resumeOption(u"resume"_s,
                                          u"\"last\" reopens the folder's last chat, \"none\" starts a new one, or give a chat's session id."_s,
                                          u"last|none|id"_s);
    const QCommandLineOption configOption(u"config"_s, u"Settings file to use instead of the default one."_s, u"file"_s);
    const QCommandLineOption sizeOption(u"size"_s, u"Window size for this run, WIDTHxHEIGHT."_s, u"size"_s);
    const QCommandLineOption promptOption(u"prompt"_s, u"Testing: send this prompt once the session is ready."_s, u"text"_s);
    const QCommandLineOption approveOption(u"auto-approve"_s, u"Testing: answer permission requests with this option id."_s, u"optionId"_s);
    const QCommandLineOption screenshotOption(u"screenshot"_s, u"Testing: save a screenshot after the turn ends, then quit."_s, u"file"_s);
    const QCommandLineOption tabOption(u"side-tab"_s, u"Side panel tab to show, by name or number: 0 files, 1 viewer, 2 changes, 3 plan, 4 todo, 5 journal, 6 history, 7 log, 8 terminal."_s, u"tab"_s);
    const QCommandLineOption openOption(u"open-file"_s, u"Testing: open this file in the viewer."_s, u"path"_s);
    const QCommandLineOption qmlOption(u"qml"_s, u"Testing: load this QML file instead of the preview window."_s, u"file"_s,
                                       QStringLiteral(PLASMALLM_PREVIEW_QML));
    const QCommandLineOption attachOption(u"attach"_s, u"Testing: attach this file to the scripted prompt (repeatable)."_s, u"path"_s);
    const QCommandLineOption verboseOption(u"verbose"_s, u"Print session events (on whenever a testing option is used)."_s);
    // Used by the agent's restart_app (the window starts itself again).
    QCommandLineOption afterRestartOption(u"after-restart"_s, u"Tell the agent, once the chat is open, that the app restarted."_s);
    afterRestartOption.setFlags(QCommandLineOption::HiddenFromHelp);
    QCommandLineOption waitForOption(u"wait-for"_s, u"Wait for this process to end before starting."_s, u"pid"_s);
    waitForOption.setFlags(QCommandLineOption::HiddenFromHelp);
    // Used by the user's scheduled restart (AdminRestart).
    QCommandLineOption adminRestartOption(u"admin-restart"_s, u"Reopen every tab's chat, and tell the agents whose turn was cut to carry on."_s);
    adminRestartOption.setFlags(QCommandLineOption::HiddenFromHelp);
    const QCommandLineOption agentToolsOption(u"agent-tools"_s,
                                              u"Be the agent's test window: answer its ui_* tools on this local socket."_s,
                                              u"socket"_s);
    parser.addOptions({cwdOption,
                       commandOption,
                       resumeOption,
                       configOption,
                       sizeOption,
                       promptOption,
                       approveOption,
                       screenshotOption,
                       tabOption,
                       openOption,
                       qmlOption,
                       attachOption,
                       verboseOption,
                       afterRestartOption,
                       waitForOption,
                       adminRestartOption,
                       agentToolsOption});
    parser.process(app);

#ifdef Q_OS_UNIX
    // After a restart: let the old window close and stop its agent first.
    if (const pid_t pid = parser.value(waitForOption).toInt(); pid > 0) {
        QElapsedTimer waited;
        waited.start();
        while (::kill(pid, 0) == 0 && waited.elapsed() < 15000) {
            QThread::msleep(100);
        }
    }
#endif

    const QStringList size = parser.value(sizeOption).split(u'x');
    const int width = size.value(0).toInt();
    const int height = size.value(1).toInt();

    // The items the agent reads are the accessibility tree's, which Qt Quick
    // builds only when accessibility is on, from the items' creation.
    const bool agentTools = parser.isSet(agentToolsOption);
    if (agentTools) {
        QAccessible::setActive(true);
    }

    QQmlApplicationEngine engine;
    engine.addImportPath(QStringLiteral(PLASMALLM_QML_IMPORT_DIR));
    engine.rootContext()->setContextObject(new KLocalizedContext(&engine));

    QQmlContext *ctx = engine.rootContext();
    ctx->setContextProperty(u"previewVersion"_s, app.applicationVersion());
    ctx->setContextProperty(u"packageUiUrl"_s, QUrl::fromLocalFile(QStringLiteral(PLASMALLM_PACKAGE_UI_DIR)).toString());
    ctx->setContextProperty(u"previewCwd"_s, parser.isSet(cwdOption) ? QDir(parser.value(cwdOption)).absolutePath() : QString());
    ctx->setContextProperty(u"previewCurrentDir"_s, QDir::currentPath());
    ctx->setContextProperty(u"previewCommand"_s, parser.value(commandOption));
    ctx->setContextProperty(u"previewResume"_s, parser.value(resumeOption));
    ctx->setContextProperty(u"previewConfigUrl"_s,
                            parser.isSet(configOption) ? QUrl::fromLocalFile(QFileInfo(parser.value(configOption)).absoluteFilePath()) : QUrl());
    ctx->setContextProperty(u"previewWidth"_s, width > 0 && height > 0 ? width : 0);
    ctx->setContextProperty(u"previewHeight"_s, width > 0 && height > 0 ? height : 0);
    ctx->setContextProperty(u"previewPrompt"_s, parser.value(promptOption));
    ctx->setContextProperty(u"previewAutoApprove"_s, parser.value(approveOption));
    ctx->setContextProperty(u"previewScreenshot"_s, parser.value(screenshotOption));
    // A name, or a number in the tabs' order (SidePanel's tabNames).
    QString sideTab = parser.value(tabOption).trimmed().toLower();
    static const QStringList sideTabs{u"files"_s,   u"viewer"_s,  u"changes"_s, u"plan"_s,    u"todo"_s,
                                      u"journal"_s, u"history"_s, u"log"_s,     u"terminal"_s};
    bool number = false;
    if (const int index = sideTab.toInt(&number); number) {
        sideTab = sideTabs.value(index, sideTabs.first());
    }
    ctx->setContextProperty(u"previewSideTab"_s, sideTab);
    ctx->setContextProperty(u"previewOpenFile"_s, parser.value(openOption));
    QStringList attachments;
    for (const QString &path : parser.values(attachOption)) {
        attachments << QFileInfo(path).absoluteFilePath();
    }
    ctx->setContextProperty(u"previewAttachments"_s, attachments);
    const bool scripted = parser.isSet(promptOption) || parser.isSet(screenshotOption) || parser.isSet(approveOption);
    ctx->setContextProperty(u"previewVerbose"_s, scripted || parser.isSet(verboseOption));
    ctx->setContextProperty(u"previewAfterRestart"_s, parser.isSet(afterRestartOption));
    ctx->setContextProperty(u"previewAdminRestart"_s, parser.isSet(adminRestartOption));
    ctx->setContextProperty(u"previewAgentTools"_s, agentTools);

    // Offscreen, the pointer starts at 0,0, over the first tab, whose tooltip
    // (the folder's path) would cover headless screenshots.
    if (QGuiApplication::platformName() == u"offscreen"_s) {
        QCursor::setPos(-10000, -10000);
    }
    engine.load(QUrl::fromLocalFile(QFileInfo(parser.value(qmlOption)).absoluteFilePath()));
    if (engine.rootObjects().isEmpty()) {
        return 1;
    }
    if (agentTools) {
        auto *inspector = new AgentInspector(parser.value(agentToolsOption), &app);
        if (!inspector->listen()) {
            qCritical("plasmallm-preview: can't listen on %s: %s", qPrintable(parser.value(agentToolsOption)), qPrintable(inspector->errorString()));
            return 1;
        }
        // Keys go to the focus window; offscreen nothing gives it the focus.
        if (auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().constFirst())) {
            window->requestActivate();
        }
    }
    const int exitCode = app.exec();

    // The agent's restart_app: start again (the new build, if it was rebuilt)
    // with the same chat, once this process has ended.
    // The user's scheduled restart: the same, with every tab's chat.
    QObject *root = engine.rootObjects().value(0);
    const QString restartSessionId = root ? root->property("restartSessionId").toString() : QString();
    const bool adminRestarted = root && root->property("adminRestarted").toBool();
    if (!restartSessionId.isEmpty() || adminRestarted) {
        QString program = QCoreApplication::applicationFilePath();
        program.remove(u" (deleted)"_s); // the file was replaced by a rebuild
        QStringList arguments = adminRestarted ? QStringList{u"--admin-restart"_s}
                                               : QStringList{u"--resume"_s,
                                                             restartSessionId,
                                                             u"--cwd"_s,
                                                             root->property("restartCwd").toString(),
                                                             u"--after-restart"_s};
        arguments << u"--wait-for"_s << QString::number(QCoreApplication::applicationPid());
        for (const QCommandLineOption &option : {commandOption, configOption, sizeOption}) {
            if (parser.isSet(option)) {
                arguments << u"--"_s + option.names().constFirst() << parser.value(option);
            }
        }
        if (parser.isSet(verboseOption)) {
            arguments << u"--verbose"_s;
        }
        if (!QProcess::startDetached(program, arguments)) {
            qWarning("plasmallm-preview: couldn't start again for the restart");
        }
    }
    return exitCode;
}
