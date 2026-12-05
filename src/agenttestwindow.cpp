#include "agenttestwindow.h"

#include "appstatus.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>

using namespace Qt::StringLiterals;

namespace
{
constexpr int ConnectTimeoutMs = 20000;
constexpr int ConnectRetryMs = 200;
constexpr int IdleStopMs = 20 * 60 * 1000; // closes itself when unused
constexpr int KeptOutputLines = 300;
constexpr int MaxWarningsTold = 20;

QJsonObject textResult(const QString &text, bool error = false)
{
    QJsonObject result{{u"content"_s, QJsonArray{QJsonObject{{u"type"_s, u"text"_s}, {u"text"_s, text}}}}};
    if (error) {
        result.insert(u"isError"_s, true);
    }
    return result;
}

void appendText(QJsonObject &result, const QString &text)
{
    QJsonArray content = result.value(u"content"_s).toArray();
    content.append(QJsonObject{{u"type"_s, u"text"_s}, {u"text"_s, text}});
    result.insert(u"content"_s, content);
}

// The tool schemas' parts that several tools share.
QJsonObject locatorSchema(const QString &what, bool idAllowed = true)
{
    QJsonObject properties{{u"content_contains"_s, QJsonObject{{u"type"_s, u"string"_s}}}, {u"role"_s, QJsonObject{{u"type"_s, u"string"_s}}}};
    if (idAllowed) {
        properties.insert(u"id"_s, QJsonObject{{u"type"_s, u"string"_s}});
    }
    return {{u"type"_s, u"object"_s},
            {u"additionalProperties"_s, false},
            {u"description"_s,
             QString(what
                 + (idAllowed ? u": {\"id\": \"0.10.2\"} from ui_screen, or {\"content_contains\": \"Send\"} (label or value, ignoring case) with an optional role. It must match exactly one item (of several, the one whose text is exactly that)."_s
                              : u": {\"content_contains\": \"Done\"} (label or value, ignoring case), with an optional role."_s))},
            {u"properties"_s, properties}};
}

QJsonObject tool(const QString &name, const QString &title, const QString &description, const QJsonObject &properties, const QStringList &required, bool readOnly)
{
    QJsonObject schema{{u"type"_s, u"object"_s}, {u"additionalProperties"_s, false}, {u"properties"_s, properties}};
    if (!required.isEmpty()) {
        schema.insert(u"required"_s, QJsonArray::fromStringList(required));
    }
    return {{u"name"_s, name},
            {u"title"_s, title},
            {u"description"_s, description},
            {u"inputSchema"_s, schema},
            {u"annotations"_s, QJsonObject{{u"readOnlyHint"_s, readOnly}, {u"destructiveHint"_s, false}, {u"openWorldHint"_s, false}}}};
}

QJsonObject typed(const QString &type, const QString &description)
{
    return {{u"type"_s, type}, {u"description"_s, description}};
}

bool writeFile(const QString &path, const QByteArray &data)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
}

// A small project for the test window's tabs, as tests/headless.sh makes.
void makeProject(const QString &dir)
{
    writeFile(dir + u"/README.md"_s, "# Test project\n\nA small project for the agent's test window.\n");
    writeFile(dir + u"/hello.py"_s, "def greet(name):\n    return f\"Hello, {name}!\"\n");
    writeFile(dir + u"/src/main.cpp"_s, "#include <cstdio>\n\nint main()\n{\n    std::puts(\"hello\");\n}\n");
    writeFile(dir + u"/docs/notes.md"_s, "# Notes\n\n- [ ] Something to do\n");
}

// Settings the agent can't give the test window: it never opens phone
// access, and its agent is always the mock.
const QStringList ProtectedSettings{u"phoneAccess"_s, u"phonePort"_s, u"agentCommand"_s, u"agentEnvironment"_s, u"workingDirectory"_s};

// A QML problem, worth telling the agent who is changing the QML.
bool isWarning(const QString &line)
{
    static const QRegularExpression qml(u"\\.qml:\\d+|TypeError|ReferenceError|Binding loop|Cannot assign|Unable to assign|is not a type|is not defined"_s);
    return qml.match(line).hasMatch();
}
}

AgentTestWindow::AgentTestWindow(QObject *parent)
    : QObject(parent)
{
    m_idle.setSingleShot(true);
    m_idle.setInterval(IdleStopMs);
    connect(&m_idle, &QTimer::timeout, this, [this] {
        stop(nullptr, u"unused for 20 minutes"_s);
    });
}

AgentTestWindow::~AgentTestWindow()
{
    if (m_process) {
        m_process->disconnect(this);
        if (m_process->state() != QProcess::NotRunning) {
            m_process->terminate();
            if (!m_process->waitForFinished(2000)) {
                m_process->kill();
                m_process->waitForFinished(1000);
            }
        }
    }
}

bool AgentTestWindow::isTool(const QString &name)
{
    static const QStringList names{u"ui_start"_s, u"ui_stop"_s, u"ui_screen"_s, u"ui_get_item"_s, u"ui_tap"_s,
                                   u"ui_type"_s,  u"ui_scroll"_s, u"ui_key"_s,  u"ui_wait_for"_s};
    return names.contains(name);
}

QJsonArray AgentTestWindow::toolDefinitions()
{
    QJsonArray tools;
    tools << tool(u"ui_start"_s,
                  u"Start a test window"_s,
                  u"Starts a test window of Plasma LLM to try changes to its UI on, and to check them by using them: the current "
                  "build in the source folder (so after a C++ change, build it first: cmake --build build -j$(nproc --ignore=2)) with its QML from "
                  "the source folder, running offscreen with the mock agent (tests/mock_agent.py, never a real agent), its own "
                  "throwaway settings and chats, and a small sample project. It's never the user's window, and nothing in it "
                  "reaches the user's settings, chats or devices. Read and drive it with ui_screen, ui_tap, ui_type, "
                  "ui_scroll, ui_key and ui_wait_for; ui_stop closes it, and it closes itself after 20 minutes unused. To try "
                  "a change, ui_stop and ui_start again. A prompt typed into it gets the mock's demo turn (thinking, a plan, "
                  "a file read, an edit that asks permission, a command); its special prompt lines are in tests/mock_agent.py "
                  "(e.g. \"tool todo_add {...}\"). Each ui_* answer ends with any new QML warnings from the window."_s,
                  {{u"size"_s, typed(u"string"_s, u"The window's size, WIDTHxHEIGHT (default 1100x800)."_s)},
                   {u"tabs"_s, QJsonObject{{u"type"_s, u"integer"_s}, {u"minimum"_s, 1}, {u"maximum"_s, 3}, {u"description"_s, u"How many project tabs (default 1)."_s}}},
                   {u"qml"_s,
                    typed(u"string"_s,
                          u"Another QML file to load as the window instead of preview/Preview.qml, relative to the source "
                          "folder: e.g. a redesign, tried without touching the user's window."_s)},
                   {u"settings"_s,
                    QJsonObject{{u"type"_s, u"object"_s},
                                {u"description"_s,
                                 u"Settings for this run, as in package/contents/config/main.xml, e.g. {\"sidePanelVisible\": false, "
                                 "\"showThinking\": false}. Animations are off unless showAnimations is true."_s}}},
                   {u"visible"_s,
                    typed(u"boolean"_s,
                          u"Show it on the user's desktop as well, so they can watch (default false). Ask the user first; it's "
                          "still the mock agent and the test window's own settings."_s)}},
                  {},
                  false);
    tools << tool(u"ui_stop"_s, u"Close the test window"_s, u"Closes the test window started with ui_start, and gives its last QML warnings."_s, {}, {}, false);
    tools << tool(u"ui_screen"_s,
                  u"Read the test window"_s,
                  u"Reads the test window: its items (id, role, label, value, state) as a tree, as a screen reader sees them, "
                  "optionally with a screenshot. An id is the item's place (\"0.10.2\": window 0, its child 10, that one's "
                  "child 2), checked against what was there when it's used. Text over 100 characters ends in ' […]'; "
                  "ui_get_item gives all of it. With content_contains or role, a flat list of the matching items instead. "
                  "Positions are the window's pixels. The same rules as the tablet's screen tool."_s,
                  {{u"root"_s, typed(u"string"_s, u"An item's id: read only that part, e.g. one with omitted_children."_s)},
                   {u"content_contains"_s, typed(u"string"_s, u"Only items whose label or value contains this (ignoring case)."_s)},
                   {u"role"_s, typed(u"string"_s, u"Only items with this role, e.g. button, text, text_field, tab, checkbox."_s)},
                   {u"screenshot"_s,
                    QJsonObject{{u"type"_s, u"string"_s},
                                {u"enum"_s, QJsonArray{u"none"_s, u"small"_s, u"large"_s}},
                                {u"description"_s, u"Also a screenshot (of root's window, else the main one): small fits in 1024 px, large in 1568 px. Default none."_s}}}},
                  {},
                  true);
    tools << tool(u"ui_get_item"_s,
                  u"Read one item"_s,
                  u"Everything about one item of the last ui_screen read: its whole text, bounds, parent, actions, its QML "
                  "type and the QML file it is declared in, and how far a scrolling item is scrolled."_s,
                  {{u"id"_s, typed(u"string"_s, u"The item's id from ui_screen."_s)}},
                  {u"id"_s},
                  true);
    tools << tool(u"ui_tap"_s,
                  u"Tap in the test window"_s,
                  u"Clicks an item of the test window at its centre (a mouse press and release, as a person's), or a point. "
                  "Read the window again afterwards to see what happened."_s,
                  {{u"target"_s, locatorSchema(u"The item to tap"_s)},
                   {u"x"_s, typed(u"integer"_s, u"Instead of target: a point in the main window, in its pixels."_s)},
                   {u"y"_s, typed(u"integer"_s, u"With x."_s)},
                   {u"long"_s, typed(u"boolean"_s, u"A long press (a second) instead of a click."_s)}},
                  {},
                  false);
    tools << tool(u"ui_type"_s,
                  u"Type in the test window"_s,
                  u"Types text into the test window's field with the keyboard's focus, at the end of what's there; with "
                  "target, taps that field first."_s,
                  {{u"text"_s, typed(u"string"_s, u"What to type, at most 2000 characters."_s)},
                   {u"target"_s, locatorSchema(u"The field to tap first"_s)},
                   {u"replace"_s, typed(u"boolean"_s, u"Replace the field's text instead of adding to it."_s)},
                   {u"submit"_s, typed(u"boolean"_s, u"Press Enter afterwards (in the message box: send)."_s)}},
                  {u"text"_s},
                  false);
    tools << tool(u"ui_scroll"_s,
                  u"Scroll the test window"_s,
                  u"Scrolls a scrolling part of the test window (by default its biggest): down shows what's further down."_s,
                  {{u"target"_s, locatorSchema(u"An item that scrolls (state scrollable), or one in or around a scrolling part"_s)},
                   {u"direction"_s, QJsonObject{{u"type"_s, u"string"_s}, {u"enum"_s, QJsonArray{u"up"_s, u"down"_s, u"left"_s, u"right"_s}}}},
                   {u"amount"_s,
                    QJsonObject{{u"type"_s, u"string"_s},
                                {u"enum"_s, QJsonArray{u"page"_s, u"half"_s}},
                                {u"description"_s, u"Most of its height or width (default), or half that."_s}}}},
                  {u"direction"_s},
                  false);
    tools << tool(u"ui_key"_s,
                  u"Press a key in the test window"_s,
                  u"Presses a key in the test window, where the keyboard's focus is."_s,
                  {{u"key"_s,
                    typed(u"string"_s,
                          u"enter, escape, tab, backtab, up, down, left, right, page_up, page_down, home, end, backspace, "
                          "delete, space, f1…f12 or a single character, with modifiers if wanted: e.g. ctrl+enter, shift+tab, ctrl+shift+t."_s)}},
                  {u"key"_s},
                  false);
    tools << tool(u"ui_wait_for"_s,
                  u"Wait in the test window"_s,
                  u"Waits until an item matching the target is in the test window (or, with gone, until none is), reading it "
                  "every 0.25 s, and answers the matching items, whose ids can be used straight away."_s,
                  {{u"target"_s, locatorSchema(u"What to wait for"_s, false)},
                   {u"gone"_s, typed(u"boolean"_s, u"Wait until nothing matches instead."_s)},
                   {u"timeout_ms"_s,
                    QJsonObject{{u"type"_s, u"integer"_s}, {u"minimum"_s, 0}, {u"maximum"_s, 15000}, {u"description"_s, u"How long to wait, at most 15000 (default 5000)."_s}}}},
                  {u"target"_s},
                  true);
    return tools;
}

bool AgentTestWindow::isRunning() const
{
    return m_process && m_process->state() != QProcess::NotRunning;
}

void AgentTestWindow::call(const QString &tool, const QJsonObject &arguments, const Reply &reply)
{
    if (tool == u"ui_start"_s) {
        start(arguments, reply);
        return;
    }
    if (tool == u"ui_stop"_s) {
        stop(reply);
        return;
    }
    if (m_startReply || !m_socket || m_socket->state() != QLocalSocket::ConnectedState) {
        reply(textResult(isRunning() ? u"The test window is still starting: try again in a moment."_s : u"No test window is open: start one with ui_start."_s, true), {}, {});
        return;
    }
    m_idle.start();
    const QString name = tool.mid(3); // ui_tap → tap, as the window names them
    int timeoutMs = 10000;
    if (name == u"wait_for"_s) {
        timeoutMs = qBound(0, arguments.value(u"timeout_ms"_s).toInt(5000), 15000) + 5000;
    } else if (name == u"type"_s) {
        timeoutMs = 8000;
    }
    forward(name, arguments, timeoutMs, reply);
}

void AgentTestWindow::start(const QJsonObject &arguments, const Reply &reply)
{
    if (m_startReply) {
        reply(textResult(u"The test window is starting already."_s, true), {}, {});
        return;
    }
    if (isRunning()) {
        reply(textResult(u"The test window is already open (%1). To start it again with other options or a new build, ui_stop first."_s.arg(m_description)), {}, {});
        return;
    }
    const QString source = AppStatus::sourceDir();
    const QString program = QCoreApplication::applicationDirPath() + u"/plasmallm-preview"_s;
    const QString mock = source + u"/tests/mock_agent.py"_s;
    if (source.isEmpty() || !QFileInfo(program).isExecutable() || !QFileInfo::exists(mock)) {
        reply(textResult(u"The test window needs Plasma LLM's build folder and source folder (tests/mock_agent.py), as when it runs from scripts/run.sh."_s, true), {}, {});
        return;
    }

    // The options.
    static const QStringList known{u"size"_s, u"tabs"_s, u"qml"_s, u"settings"_s, u"visible"_s};
    for (auto it = arguments.begin(); it != arguments.end(); ++it) {
        if (!known.contains(it.key())) {
            reply(textResult(u"Unknown argument %1; ui_start takes %2."_s.arg(it.key(), known.join(u", "_s)), true), {}, {});
            return;
        }
    }
    static const QRegularExpression sizePattern(u"^(\\d{3,4})x(\\d{3,4})$"_s);
    const QString size = arguments.value(u"size"_s).toString(u"1100x800"_s);
    const QRegularExpressionMatch sizeMatch = sizePattern.match(size);
    if (!sizeMatch.hasMatch() || sizeMatch.captured(1).toInt() < 300 || sizeMatch.captured(2).toInt() < 300) {
        reply(textResult(u"size is WIDTHxHEIGHT, each from 300 to 9999, e.g. 1100x800."_s, true), {}, {});
        return;
    }
    const int tabs = arguments.value(u"tabs"_s).toInt(1);
    if (tabs < 1 || tabs > 3) {
        reply(textResult(u"tabs is 1, 2 or 3."_s, true), {}, {});
        return;
    }
    QString qml;
    if (arguments.contains(u"qml"_s)) {
        qml = QDir(source).absoluteFilePath(arguments.value(u"qml"_s).toString());
        if (!qml.endsWith(u".qml"_s) || !QFileInfo(qml).isFile()) {
            reply(textResult(u"No QML file %1."_s.arg(arguments.value(u"qml"_s).toString()), true), {}, {});
            return;
        }
    }
    const QJsonObject settings = arguments.value(u"settings"_s).toObject();
    for (auto it = settings.begin(); it != settings.end(); ++it) {
        if (ProtectedSettings.contains(it.key())) {
            reply(textResult(u"The test window can't be given %1: it never opens phone access, and its agent is always the mock."_s.arg(it.key()), true), {}, {});
            return;
        }
        if (it.value().isObject() || it.value().isArray()) {
            reply(textResult(u"The setting %1 should be a string, number or true/false."_s.arg(it.key()), true), {}, {});
            return;
        }
    }
    const bool visible = arguments.value(u"visible"_s).toBool();

    // Its own home: settings, chats, caches and the sample projects.
    m_dir = std::make_unique<QTemporaryDir>(QDir::tempPath() + u"/plasmallm-test-window-XXXXXX"_s);
    if (!m_dir->isValid()) {
        reply(textResult(u"Couldn't make the test window's folder: "_s + m_dir->errorString(), true), {}, {});
        m_dir.reset();
        return;
    }
    const QString root = m_dir->path();
    for (const QString &sub : {u"home"_s, u"config"_s, u"data"_s, u"cache"_s}) {
        QDir().mkpath(root + u'/' + sub);
    }
    // The user's colours and fonts, so the window looks like theirs.
    const QString kdeglobals = QStandardPaths::locate(QStandardPaths::GenericConfigLocation, u"kdeglobals"_s);
    if (!kdeglobals.isEmpty()) {
        QFile::copy(kdeglobals, root + u"/config/kdeglobals"_s);
    }
    QStringList folders;
    for (int i = 0; i < tabs; ++i) {
        folders << root + (i == 0 ? u"/project"_s : u"/project-%1"_s.arg(i + 1));
        makeProject(folders.last());
    }

    const QString config = root + u"/preview.conf"_s;
    {
        QSettings ini(config, QSettings::IniFormat);
        ini.setValue(u"General/autoStart"_s, true);
        ini.setValue(u"General/resumeLastChat"_s, false);
        ini.setValue(u"General/notifyOnPermission"_s, false);
        ini.setValue(u"General/notifyOnFinish"_s, false);
        ini.setValue(u"General/phoneAccess"_s, false);
        ini.setValue(u"General/showAnimations"_s, false);
        ini.setValue(u"General/agentTerminal"_s, u"own"_s);
        for (auto it = settings.begin(); it != settings.end(); ++it) {
            ini.setValue(u"General/"_s + it.key(), it.value().toVariant());
        }
        if (tabs > 1) {
            QJsonArray saved;
            for (const QString &folder : std::as_const(folders)) {
                saved << QJsonObject{{u"folder"_s, folder}, {u"chatId"_s, u""_s}};
            }
            ini.setValue(u"Window/tabs"_s, QString::fromUtf8(QJsonDocument(saved).toJson(QJsonDocument::Compact)));
        }
    }

    QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
    env.insert(u"HOME"_s, root + u"/home"_s);
    env.insert(u"XDG_CONFIG_HOME"_s, root + u"/config"_s);
    env.insert(u"XDG_DATA_HOME"_s, root + u"/data"_s);
    env.insert(u"XDG_CACHE_HOME"_s, root + u"/cache"_s);
    env.insert(u"CLAUDE_CONFIG_DIR"_s, root + u"/home/.claude"_s);
    env.insert(u"MOCK_ACP_STORE"_s, root + u"/store.json"_s);
    env.insert(u"PLASMALLM_TMUX_COMMAND"_s, u"python3 "_s + source + u"/tests/fake_tmux.py"_s);
    env.insert(u"PLASMALLM_TAILSCALE_COMMAND"_s, u"python3 "_s + source + u"/tests/fake_tailscale.py"_s);
    env.insert(u"PLASMALLM_SCREENSHOT_COMMAND"_s, source + u"/tests/fake_screenshot.sh %f"_s);
    env.insert(u"SHELL"_s, u"/bin/bash"_s); // the throwaway home has no shell setup
    env.insert(u"QT_QUICK_BACKEND"_s, u"software"_s);
    env.insert(u"QT_FORCE_STDERR_LOGGING"_s, u"1"_s);
    env.remove(u"PLASMALLM_UI_TOOLS"_s);
    if (!visible) {
        env.insert(u"QT_QPA_PLATFORM"_s, u"offscreen"_s);
    }

    m_socketPath = root + u"/ui.sock"_s;
    QStringList args{u"--agent-tools"_s,
                     m_socketPath,
                     u"--config"_s,
                     config,
                     u"--command"_s,
                     u"python3 "_s + mock,
                     u"--cwd"_s,
                     folders.constFirst(),
                     u"--size"_s,
                     size};
    if (!qml.isEmpty()) {
        args << u"--qml"_s << qml;
    }

    m_output.clear();
    m_warnings.clear();
    m_outputBuffer.clear();
    m_process = new QProcess(this);
    m_process->setProcessEnvironment(env);
    m_process->setWorkingDirectory(source);
    m_process->setProcessChannelMode(QProcess::MergedChannels);
    connect(m_process, &QProcess::readyReadStandardOutput, this, &AgentTestWindow::onOutput);
    connect(m_process, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        onOutput();
        Q_EMIT logLine(u"Test window closed (%1)"_s.arg(status == QProcess::CrashExit ? u"it crashed"_s : u"exit code %1"_s.arg(code)));
        if (const Reply reply = std::exchange(m_startReply, nullptr)) {
            const QString tail = recentOutput(15);
            reply(textResult(u"The test window didn't start."_s + (tail.isEmpty() ? QString() : u" Its last output:\n"_s + tail), true), {}, {});
        }
        finishAll(status == QProcess::CrashExit ? u"The test window crashed."_s : u"The test window closed."_s);
        cleanUp();
    });

    m_socket = new QLocalSocket(this);
    connect(m_socket, &QLocalSocket::connected, this, &AgentTestWindow::onConnected);
    connect(m_socket, &QLocalSocket::readyRead, this, &AgentTestWindow::onReadyRead);
    connect(m_socket, &QLocalSocket::errorOccurred, this, [this] {
        if (m_startReply) {
            QTimer::singleShot(ConnectRetryMs, this, &AgentTestWindow::tryConnect);
        }
    });
    connect(m_socket, &QLocalSocket::disconnected, this, [this] {
        if (!m_startReply) {
            finishAll(u"The test window closed."_s);
        }
    });

    m_process->start(program, args);
    m_description = u"%1, %2%3%4"_s.arg(size,
                                         tabs == 1 ? u"one tab"_s : u"%1 tabs"_s.arg(tabs),
                                         qml.isEmpty() ? QString() : u", "_s + QDir(source).relativeFilePath(qml),
                                         visible ? u", on the desktop too"_s : QString());
    Q_EMIT logLine(u"Test window starting: %1, in %2"_s.arg(m_description, root));
    m_startReply = reply;
    m_connecting.start();
    QTimer::singleShot(ConnectRetryMs, this, &AgentTestWindow::tryConnect);
}

// Connects once the window listens; the socket's signals call again until then.
void AgentTestWindow::tryConnect()
{
    if (!m_startReply || !m_socket) {
        return;
    }
    if (m_connecting.elapsed() > ConnectTimeoutMs) {
        const Reply reply = std::exchange(m_startReply, nullptr);
        const QString tail = recentOutput(15);
        stop(nullptr);
        reply(textResult(u"The test window didn't open in %1 s."_s.arg(ConnectTimeoutMs / 1000) + (tail.isEmpty() ? QString() : u" Its last output:\n"_s + tail), true), {}, {});
        return;
    }
    m_socket->abort();
    m_socket->connectToServer(m_socketPath);
}

void AgentTestWindow::onConnected()
{
    m_idle.start();
    Q_EMIT logLine(u"Test window open"_s);
    const Reply reply = std::exchange(m_startReply, nullptr);
    if (!reply) {
        return;
    }
    QString text = u"The test window is open (%1), with the mock agent in a sample project. Read it with ui_screen."_s.arg(m_description);
    if (const QString warnings = newWarnings(); !warnings.isEmpty()) {
        text += u"\n\n"_s + warnings;
    }
    reply(textResult(text), {}, {});
}

void AgentTestWindow::stop(const Reply &reply, const QString &why)
{
    m_idle.stop();
    if (!isRunning()) {
        if (reply) {
            reply(textResult(u"No test window is open."_s), {}, {});
        }
        return;
    }
    if (!why.isEmpty()) {
        Q_EMIT logLine(u"Test window closing: "_s + why);
    }
    // Ask it to quit, so its agent is stopped too; then make sure.
    if (m_socket && m_socket->state() == QLocalSocket::ConnectedState) {
        m_socket->write(QJsonDocument(QJsonObject{{u"id"_s, 0}, {u"tool"_s, u"quit"_s}}).toJson(QJsonDocument::Compact) + '\n');
        m_socket->flush();
    } else {
        m_process->terminate();
    }
    QProcess *process = m_process;
    QTimer::singleShot(5000, process, [process] {
        if (process->state() != QProcess::NotRunning) {
            process->kill();
        }
    });
    if (reply) {
        connect(process, &QProcess::finished, this, [this, reply] {
            QString text = u"Closed the test window."_s;
            if (const QString warnings = newWarnings(); !warnings.isEmpty()) {
                text += u"\n\n"_s + warnings;
            }
            reply(textResult(text), {}, {});
        });
    }
}

void AgentTestWindow::forward(const QString &tool, const QJsonObject &arguments, int timeoutMs, const Reply &reply)
{
    const int id = m_nextId++;
    Pending pending;
    pending.reply = reply;
    pending.timer = new QTimer(this);
    pending.timer->setSingleShot(true);
    connect(pending.timer, &QTimer::timeout, this, [this, id, timeoutMs] {
        const Pending late = m_pending.take(id);
        if (late.timer) {
            late.timer->deleteLater();
        }
        if (late.reply) {
            late.reply(textResult(u"The test window didn't answer in %1 s."_s.arg(timeoutMs / 1000), true), {}, {});
        }
    });
    pending.timer->start(timeoutMs);
    m_pending.insert(id, pending);
    m_socket->write(QJsonDocument(QJsonObject{{u"id"_s, id}, {u"tool"_s, tool}, {u"arguments"_s, arguments}}).toJson(QJsonDocument::Compact) + '\n');
    m_socket->flush();
}

void AgentTestWindow::onReadyRead()
{
    m_buffer += m_socket->readAll();
    qsizetype newline;
    while ((newline = m_buffer.indexOf('\n')) >= 0) {
        const QJsonObject message = QJsonDocument::fromJson(m_buffer.left(newline)).object();
        m_buffer.remove(0, newline + 1);
        const Pending pending = m_pending.take(message.value(u"id"_s).toInt());
        if (!pending.reply) {
            continue;
        }
        pending.timer->deleteLater();
        QJsonObject result = message.value(u"result"_s).toObject();
        QImage screenshot;
        const QString size = result.value(u"png_size"_s).toString();
        if (result.contains(u"png"_s)) {
            screenshot = QImage::fromData(QByteArray::fromBase64(result.value(u"png"_s).toString().toLatin1()), "PNG");
            result.remove(u"png"_s);
        }
        result.remove(u"png_size"_s);
        if (const QString warnings = newWarnings(); !warnings.isEmpty()) {
            appendText(result, warnings);
        }
        pending.reply(result, screenshot, size);
    }
}

void AgentTestWindow::onOutput()
{
    if (!m_process) {
        return;
    }
    m_outputBuffer += m_process->readAllStandardOutput();
    qsizetype newline;
    while ((newline = m_outputBuffer.indexOf('\n')) >= 0) {
        const QString line = QString::fromUtf8(m_outputBuffer.left(newline)).trimmed();
        m_outputBuffer.remove(0, newline + 1);
        if (line.isEmpty()) {
            continue;
        }
        m_output << line;
        if (m_output.size() > KeptOutputLines) {
            m_output.removeFirst();
        }
        if (isWarning(line) && !m_warnings.contains(line)) {
            m_warnings << line;
        }
    }
}

QString AgentTestWindow::newWarnings()
{
    onOutput();
    if (m_warnings.isEmpty()) {
        return {};
    }
    QStringList lines;
    for (const QString &line : std::as_const(m_warnings)) {
        if (lines.size() == MaxWarningsTold) {
            lines << u"… and %1 more."_s.arg(m_warnings.size() - MaxWarningsTold);
            break;
        }
        lines << (line.size() > 300 ? line.left(300) + u'…' : line);
    }
    m_warnings.clear();
    return u"New warnings from the test window:\n"_s + lines.join(u'\n');
}

QString AgentTestWindow::recentOutput(int lines) const
{
    return m_output.mid(qMax(0, m_output.size() - lines)).join(u'\n');
}

void AgentTestWindow::finishAll(const QString &text)
{
    const QHash<int, Pending> pending = std::exchange(m_pending, {});
    for (const Pending &call : pending) {
        call.timer->deleteLater();
        call.reply(textResult(text, true), {}, {});
    }
}

void AgentTestWindow::cleanUp()
{
    m_idle.stop();
    if (m_socket) {
        m_socket->disconnect(this);
        m_socket->abort();
        m_socket->deleteLater();
        m_socket = nullptr;
    }
    if (m_process) {
        m_process->deleteLater();
        m_process = nullptr;
    }
    m_buffer.clear();
    m_dir.reset(); // removes its home, chats and projects
}
