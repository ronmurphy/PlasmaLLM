#include "servers.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonObject>
#include <QLibraryInfo>
#include <QMutex>
#include <QMutexLocker>
#include <QProcess>
#include <QStandardPaths>
#include <QSet>
#include <QThread>

#if defined(Q_OS_WIN)
#include <qt_windows.h>
#elif defined(Q_OS_UNIX)
#include <unistd.h>
#endif

#include <algorithm>
#include <atomic>

using namespace Qt::StringLiterals;

namespace Lsp
{

QString ServerKind::languageId(const QString &extension) const
{
    if (id == u"clangd") {
        return extension == u"c" ? u"c"_s : u"cpp"_s;
    }
    if (id == u"rust-analyzer") {
        return u"rust"_s;
    }
    if (id == u"qmlls") {
        return u"qml"_s;
    }
    return u"gdscript"_s;
}

const QList<ServerKind> &serverKinds()
{
    static const QList<ServerKind> kinds{
        {u"clangd"_s,
         u"clangd"_s,
         u"C++"_s,
         {u"c"_s, u"cc"_s, u"cpp"_s, u"cxx"_s, u"c++"_s, u"h"_s, u"hh"_s, u"hpp"_s, u"hxx"_s, u"h++"_s, u"ipp"_s, u"inl"_s},
         true, // answers while loading
         true, // answers implementations
         "PLASMALLM_LSP_CLANGD",
         true,
         8,
         4},
        {u"rust-analyzer"_s, u"rust-analyzer"_s, u"Rust"_s, {u"rs"_s}, false, true, "PLASMALLM_LSP_RUST_ANALYZER", true},
        {u"qmlls"_s, u"qmlls"_s, u"QML"_s, {u"qml"_s}, true, false, "PLASMALLM_LSP_QMLLS"},
        // Heavy when it's ours, started without its editor (750 MB on a
        // small project); a kind is heavy or not, so always.
        {u"godot"_s, u"Godot"_s, u"GDScript"_s, {u"gd"_s}, true, false, "PLASMALLM_LSP_GODOT_PORT", true},
    };
    return kinds;
}

const ServerKind *kindForPath(const QString &path)
{
    const QString extension = QFileInfo(path).suffix().toLower();
    if (extension.isEmpty()) {
        return nullptr;
    }
    for (const ServerKind &kind : serverKinds()) {
        if (kind.extensions.contains(extension)) {
            return &kind;
        }
    }
    return nullptr;
}

// The user's ThreadShare, as an int so any thread can read it.
static std::atomic<int> s_threadShare{int(ThreadShare::Half)};

void setThreadShare(ThreadShare share)
{
    s_threadShare.store(int(share));
}

ThreadShare threadShare()
{
    return ThreadShare(s_threadShare.load());
}

int threadsFor(ThreadShare share, int threads, int perCore)
{
    const int half = std::max(1, threads / 2);
    if (share == ThreadShare::AllButOneCore) {
        return std::max(half, threads - std::max(1, perCore));
    }
    return half;
}

int cpusInList(const QByteArray &list)
{
    int count = 0;
    const QList<QByteArray> parts = list.trimmed().split(',');
    for (const QByteArray &part : parts) {
        const QList<QByteArray> ends = part.split('-');
        if (ends.size() > 2) {
            return 0;
        }
        bool firstOk = false;
        bool lastOk = true;
        const int first = ends.value(0).toInt(&firstOk);
        const int last = ends.size() == 2 ? ends.value(1).toInt(&lastOk) : first;
        if (!firstOk || !lastOk || first < 0 || last < first) {
            return 0;
        }
        count += last - first + 1;
    }
    return count;
}

// How many threads share a core: 2 with hyperthreading. Linux says, in
// cpu0's siblings. Elsewhere it's a guess: 2 when the count is even and
// at least 4, which leaves the user more if it's wrong.
static int threadsPerCore(int threads)
{
#ifdef Q_OS_LINUX
    QFile file(u"/sys/devices/system/cpu/cpu0/topology/thread_siblings_list"_s);
    if (file.open(QIODevice::ReadOnly)) {
        const int count = cpusInList(file.readAll());
        if (count > 0 && count <= threads) {
            return count;
        }
    }
#endif
    return threads >= 4 && threads % 2 == 0 ? 2 : 1;
}

int threadCount()
{
    const int threads = std::max(1, QThread::idealThreadCount());
    const int count = threadsFor(threadShare(), threads, threadsPerCore(threads));
    return smallMemory() ? std::min(count, 2) : count;
}

qint64 totalMemory()
{
    if (qEnvironmentVariableIsSet("PLASMALLM_LSP_MEMORY_MB")) {
        bool ok = false;
        const qint64 mb = qEnvironmentVariable("PLASMALLM_LSP_MEMORY_MB").trimmed().toLongLong(&ok);
        return ok && mb > 0 ? mb * 1024 * 1024 : 0;
    }
#if defined(Q_OS_WIN)
    MEMORYSTATUSEX status;
    status.dwLength = sizeof(status);
    return GlobalMemoryStatusEx(&status) ? qint64(status.ullTotalPhys) : 0;
#elif defined(Q_OS_UNIX) && defined(_SC_PHYS_PAGES)
    const long pages = sysconf(_SC_PHYS_PAGES);
    const long pageSize = sysconf(_SC_PAGESIZE);
    return pages > 0 && pageSize > 0 ? qint64(pages) * pageSize : 0;
#else
    return 0;
#endif
}

bool smallMemory()
{
    const qint64 total = totalMemory();
    return total > 0 && total < 7LL * 1024 * 1024 * 1024;
}

int openLimit(const ServerKind &kind)
{
    return smallMemory() ? kind.maxOpenSmallMemory : kind.maxOpen;
}

// The kinds the user switched off, by id; any thread may ask.
static QMutex &switchesLock()
{
    static QMutex lock;
    return lock;
}

static QSet<QString> &switchedOff()
{
    static QSet<QString> off;
    return off;
}

void setServerOn(const QString &id, bool on)
{
    const QMutexLocker locker(&switchesLock());
    if (on) {
        switchedOff().remove(id);
    } else {
        switchedOff().insert(id);
    }
}

bool serverOn(const QString &id)
{
    const QMutexLocker locker(&switchesLock());
    return !switchedOff().contains(id);
}

// Whether `program --help` names --lsp-port: a Godot that can serve
// GDScript on a port of its own without its editor (Godot 4's). Asked once
// per program.
static bool godotListens(const QString &program)
{
    static QMutex lock;
    static QHash<QString, bool> known;
    const QMutexLocker locker(&lock);
    if (const auto it = known.constFind(program); it != known.constEnd()) {
        return it.value();
    }
    QProcess process;
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(program, {u"--help"_s});
    bool listens = process.waitForFinished(5000) && process.readAll().contains("--lsp-port");
    if (process.state() != QProcess::NotRunning) {
        process.kill();
        process.waitForFinished(1000);
        listens = false;
    }
    known.insert(program, listens);
    return listens;
}

// Where Godot keeps its editor's settings when we start it, apart from the
// user's own (recent projects, layout): Linux's and the BSDs' XDG folders.
// Windows and macOS have no such switch, so it uses the user's there.
static QList<std::pair<QString, QString>> godotEnvironment()
{
#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
    const QString base = QDir(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation)).filePath(u"plasmallm/godot"_s);
    return {{u"XDG_CONFIG_HOME"_s, base + u"/config"_s}, {u"XDG_DATA_HOME"_s, base + u"/data"_s}, {u"XDG_CACHE_HOME"_s, base + u"/cache"_s}};
#else
    return {};
#endif
}

// Godot started without its editor, for `root`: `--path` is the project,
// "{port}" the free port Server picks.
static void startGodot(ServerSpec &spec, const QString &program, const QString &root)
{
    spec.program = program;
    spec.arguments = QStringList{u"--headless"_s, u"--editor"_s, u"--path"_s, root, u"--lsp-port"_s, u"{port}"_s};
    spec.listens = true;
    spec.environment = godotEnvironment();
}

// Whether `program --version` works. rustup puts a stand-in rust-analyzer
// on PATH even when the real one isn't installed, and it fails then.
static bool answersVersion(const QString &program)
{
    static QMutex lock;
    static QHash<QString, bool> known;
    const QMutexLocker locker(&lock);
    if (const auto it = known.constFind(program); it != known.constEnd()) {
        return it.value();
    }
    QProcess process;
    process.setProcessChannelMode(QProcess::MergedChannels);
    process.start(program, {u"--version"_s});
    bool works = process.waitForFinished(3000) && process.exitStatus() == QProcess::NormalExit && process.exitCode() == 0;
    if (process.state() != QProcess::NotRunning) {
        process.kill();
        process.waitForFinished(1000);
        works = false;
    }
    known.insert(program, works);
    return works;
}

static Found notInstalled(const ServerKind &kind, const QString &hint = QString())
{
    Found found;
    found.why = hint.isEmpty() ? u"%1 isn't installed"_s.arg(kind.name) : u"%1 isn't installed (%2)"_s.arg(kind.name, hint);
    return found;
}

Found findServer(const ServerKind &kind, const QString &root)
{
    if (!serverOn(kind.id)) {
        Found off;
        off.why = u"%1 is switched off in Settings (Tools)"_s.arg(kind.name);
        return off;
    }
    Found found;
    found.spec.name = kind.name;
    const bool godot = kind.id == u"godot";
    // Said even of a test's stand-in, so the tests can see it said.
    const bool lean = smallMemory();
    if (lean && kind.id == u"rust-analyzer") {
        found.unseen = u"Macros and build scripts are off on this computer to save memory, so what they generate isn't known."_s;
    }

    // A test's override: a command (or a port), or empty for "not
    // installed". Taken as it is: the fake answers no --version.
    if (qEnvironmentVariableIsSet(kind.override)) {
        const QString value = qEnvironmentVariable(kind.override).trimmed();
        if (value.isEmpty()) {
            return notInstalled(kind);
        }
        if (godot) {
            found.spec.port = value.toUShort();
            // And a test's stand-in for Godot without its editor: a command
            // given "{port}" in its arguments.
            if (qEnvironmentVariableIsSet("PLASMALLM_LSP_GODOT")) {
                QStringList command = QProcess::splitCommand(qEnvironmentVariable("PLASMALLM_LSP_GODOT"));
                if (!command.isEmpty()) {
                    found.spec.program = command.takeFirst();
                    found.spec.arguments = command;
                    found.spec.listens = true;
                }
            }
            return found;
        }
        QStringList command = QProcess::splitCommand(value);
        if (command.isEmpty()) {
            return notInstalled(kind);
        }
        found.spec.program = command.takeFirst();
        found.spec.arguments = command;
        return found;
    }

    if (godot) {
        // Godot's editor serves the one project it has open, on its port,
        // while it's open: asked first. Else, when Godot 4 is installed,
        // one of ours, started without its editor for this folder
        // (docs/worktrees.md). Offered for a Godot project only.
        if (!QFileInfo::exists(QDir(root).filePath(u"project.godot"_s))) {
            Found none;
            none.why = u"Godot serves .gd files only in a Godot project, and this folder has no project.godot"_s;
            return none;
        }
        found.spec.port = 6005;
        for (const QString &name : {u"godot"_s, u"godot4"_s}) {
            const QString program = QStandardPaths::findExecutable(name);
            if (!program.isEmpty() && godotListens(program)) {
                startGodot(found.spec, program, root);
                break;
            }
        }
        return found;
    }

    if (kind.id == u"clangd") {
        found.spec.program = QStandardPaths::findExecutable(u"clangd"_s);
        if (found.spec.program.isEmpty()) {
            return notInstalled(kind);
        }
        found.spec.arguments = QStringList{u"--background-index"_s, u"--log=error"_s, u"-j=%1"_s.arg(threadCount())};
        return found;
    }

    if (kind.id == u"rust-analyzer") {
        QString program = QStandardPaths::findExecutable(u"rust-analyzer"_s);
        if (program.isEmpty()) {
            // Where rustup puts it on Windows and macOS.
            program = QStandardPaths::findExecutable(u"rust-analyzer"_s, {QDir::home().filePath(u".cargo/bin"_s)});
        }
        if (program.isEmpty()) {
            return notInstalled(kind);
        }
        if (!answersVersion(program)) {
            return notInstalled(kind, u"rustup has no rust-analyzer: rustup component add rust-analyzer"_s);
        }
        found.spec.program = program;
        // Only questions are asked: no `cargo check` on each save. Its
        // settings are given twice, since it asks for them again.
        const int threads = threadCount();
        QJsonObject settings{
            {u"checkOnSave"_s, false},
            {u"numThreads"_s, threads},
            {u"cachePriming"_s, QJsonObject{{u"numThreads"_s, threads}}},
        };
        if (lean) {
            // The one setting that saves much (3.1 GB, not 3.6, on Kognit),
            // and no build at start. Fewer threads or no cache priming
            // saved nothing (2026-11-30).
            settings.insert(u"procMacro"_s, QJsonObject{{u"enable"_s, false}});
            settings.insert(u"cargo"_s, QJsonObject{{u"buildScripts"_s, QJsonObject{{u"enable"_s, false}}}});
        }
        found.spec.initializationOptions = settings;
        found.spec.settings = QJsonObject{{u"rust-analyzer"_s, settings}};
        return found;
    }

    // qmlls lives in Qt's own folder, seldom on PATH. Its import paths
    // come with its own slice.
    QString program = QStandardPaths::findExecutable(u"qmlls"_s, {QLibraryInfo::path(QLibraryInfo::BinariesPath)});
    if (program.isEmpty()) {
        program = QStandardPaths::findExecutable(u"qmlls"_s);
    }
    if (program.isEmpty()) {
        return notInstalled(kind);
    }
    found.spec.program = program;
    return found;
}

QString missingSetup(const ServerKind &kind, const QString &root, const QString &file)
{
    if (kind.id != u"clangd") {
        return QString();
    }
    // clangd looks in each folder from the file's up, and in a build/ in
    // each; here only as far up as the project.
    const QString top = QDir::cleanPath(root);
    QString folder = QFileInfo(file).absolutePath();
    while (true) {
        const QDir dir(folder);
        for (const QString &name : {u"compile_commands.json"_s, u"compile_flags.txt"_s, u"build/compile_commands.json"_s}) {
            if (QFileInfo::exists(dir.filePath(name))) {
                return QString();
            }
        }
        if (QDir::cleanPath(folder) == top || !folder.startsWith(top)) {
            break;
        }
        const QString up = QFileInfo(folder).absolutePath();
        if (up == folder) {
            break;
        }
        folder = up;
    }
    return u"clangd needs a compile_commands.json to read C++ truly, and this project has none: "
           u"a CMake build writes one with CMAKE_EXPORT_COMPILE_COMMANDS"_s;
}

}
