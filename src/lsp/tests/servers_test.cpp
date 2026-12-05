// The servers' table (servers.h): how many threads each may use, as the
// user chose in the app's settings.

#include "check.h"
#include "servers.h"
#include "wait.h"

#include <QDir>
#include <QFile>
#include <QJsonObject>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>

#include <algorithm>
#include <cstdio>

using namespace Qt::StringLiterals;
using namespace Lsp;

namespace
{

// The real program, not a test's override, for as long as it lives; the
// share goes back to what it was too.
struct RealServers {
    static constexpr const char *names[] = {"PLASMALLM_LSP_CLANGD", "PLASMALLM_LSP_RUST_ANALYZER", "PLASMALLM_LSP_QMLLS", "PLASMALLM_LSP_GODOT_PORT",
                                            "PLASMALLM_LSP_GODOT"};
    QList<std::pair<const char *, QByteArray>> kept;
    ThreadShare share = threadShare();
    RealServers()
    {
        for (const char *name : names) {
            if (qEnvironmentVariableIsSet(name)) {
                kept.append({name, qgetenv(name)});
                qunsetenv(name);
            }
        }
    }
    ~RealServers()
    {
        // What a test set goes, and what was set before comes back.
        for (const char *name : names) {
            qunsetenv(name);
        }
        for (const auto &[name, value] : kept) {
            qputenv(name, value);
        }
        setThreadShare(share);
    }
};

const ServerKind &kind(const QString &id)
{
    for (const ServerKind &kind : serverKinds()) {
        if (kind.id == id) {
            return kind;
        }
    }
    qFatal("no server kind %s", qPrintable(id));
}

}

// The table's flags are written one after another, so a slip would swap
// them unseen.
TEST(the_table_says_who_answers_what)
{
    QStringList whileLoading;
    QStringList implementing;
    for (const ServerKind &kind : serverKinds()) {
        if (kind.answersWhileLoading) {
            whileLoading.append(kind.id);
        }
        if (kind.answersImplementations) {
            implementing.append(kind.id);
        }
    }
    CHECK_EQ(whileLoading, (QStringList{u"clangd"_s, u"qmlls"_s, u"godot"_s}));
    CHECK_EQ(implementing, (QStringList{u"clangd"_s, u"rust-analyzer"_s}));
    CHECK_EQ(QString::fromLatin1(kindForPath(u"a.rs"_s)->override), u"PLASMALLM_LSP_RUST_ANALYZER"_s);
}

TEST(half_the_threads_or_all_but_one_core)
{
    // 16 threads, two to a core (this laptop): 8, or all but one core's 2.
    CHECK_EQ(threadsFor(ThreadShare::Half, 16, 2), 8);
    CHECK_EQ(threadsFor(ThreadShare::AllButOneCore, 16, 2), 14);
    // No hyperthreading: one core is one thread.
    CHECK_EQ(threadsFor(ThreadShare::AllButOneCore, 8, 1), 7);
    // An odd count rounds down.
    CHECK_EQ(threadsFor(ThreadShare::Half, 7, 1), 3);
    // All but one core is never less than half: two cores of two threads
    // leave 2 either way, and a core's count unknown (0) is taken as 1.
    CHECK_EQ(threadsFor(ThreadShare::AllButOneCore, 4, 2), 2);
    CHECK_EQ(threadsFor(ThreadShare::AllButOneCore, 6, 4), 3);
    CHECK_EQ(threadsFor(ThreadShare::AllButOneCore, 4, 0), 3);
    // And never none.
    CHECK_EQ(threadsFor(ThreadShare::Half, 1, 1), 1);
    CHECK_EQ(threadsFor(ThreadShare::AllButOneCore, 1, 1), 1);
    CHECK_EQ(threadsFor(ThreadShare::Half, 0, 1), 1);
}

TEST(a_cores_threads_are_read_from_linuxs_list)
{
    CHECK_EQ(cpusInList("0-1\n"), 2);
    CHECK_EQ(cpusInList("0,8"), 2);
    CHECK_EQ(cpusInList("0"), 1);
    CHECK_EQ(cpusInList("0-3,8-11"), 8);
    // Anything else isn't a list: no count.
    CHECK_EQ(cpusInList(""), 0);
    CHECK_EQ(cpusInList("1-0"), 0);
    CHECK_EQ(cpusInList("0,3-2"), 0);
    CHECK_EQ(cpusInList("0-1-2"), 0);
    CHECK_EQ(cpusInList("0,x"), 0);
    CHECK_EQ(cpusInList("0-"), 0);
    CHECK_EQ(cpusInList("-1"), 0);
}

TEST(the_share_is_half_until_the_app_sets_it)
{
    RealServers real;
    const Wait::Memory plenty(16 * 1024);
    // Nothing else in these tests sets it before this one runs.
    CHECK(threadShare() == ThreadShare::Half);
    const int threads = std::max(1, QThread::idealThreadCount());
    const int half = std::max(1, threads / 2);
    CHECK_EQ(threadCount(), half);
    setThreadShare(ThreadShare::AllButOneCore);
    CHECK(threadShare() == ThreadShare::AllButOneCore);
    // All but one core, whatever a core is here: at least half, short of
    // all of them (unless there's only one).
    CHECK(threadCount() >= half);
    CHECK(threads == 1 || threadCount() < threads);
    setThreadShare(ThreadShare::Half);
    CHECK_EQ(threadCount(), half);
}

TEST(clangd_and_rust_analyzer_are_given_the_share)
{
    RealServers real;
    const Wait::Memory plenty(16 * 1024);
    QTemporaryDir root;
    for (const ThreadShare share : {ThreadShare::Half, ThreadShare::AllButOneCore}) {
        setThreadShare(share);
        const QString count = QString::number(threadCount());
        const Found clangd = findServer(kind(u"clangd"_s), root.path());
        if (clangd.ok()) {
            CHECK(clangd.spec.arguments.contains(u"-j="_s + count));
        } else {
            std::printf("     (clangd isn't installed: its -j not checked)\n");
        }
        const Found rust = findServer(kind(u"rust-analyzer"_s), root.path());
        if (rust.ok()) {
            CHECK_EQ(rust.spec.initializationOptions.value(u"numThreads"_s).toInt(), threadCount());
            const QJsonObject priming = rust.spec.initializationOptions.value(u"cachePriming"_s).toObject();
            CHECK_EQ(priming.value(u"numThreads"_s).toInt(), threadCount());
            const QJsonObject settings = rust.spec.settings.value(u"rust-analyzer"_s).toObject();
            CHECK_EQ(settings.value(u"numThreads"_s).toInt(), threadCount());
        } else {
            std::printf("     (rust-analyzer isn't installed: its numThreads not checked)\n");
        }
    }
}

TEST(memory_under_7_gib_is_small)
{
    {
        // As the system says: this laptop's isn't small.
        const Wait::Memory none(0);
        qunsetenv("PLASMALLM_LSP_MEMORY_MB");
        CHECK(totalMemory() > 0);
    }
    {
        // 8 GB sold is about 7.3 to 7.8 GiB told, and not small.
        const Wait::Memory eight(7 * 1024 + 400);
        CHECK_EQ(totalMemory(), qint64(7 * 1024 + 400) * 1024 * 1024);
        CHECK(!smallMemory());
    }
    {
        const Wait::Memory seven(7 * 1024);
        CHECK(!smallMemory());
    }
    {
        const Wait::Memory under(7 * 1024 - 1);
        CHECK(smallMemory());
    }
    {
        // Unknown isn't small.
        const Wait::Memory unknown(0);
        CHECK_EQ(totalMemory(), qint64(0));
        CHECK(!smallMemory());
        qputenv("PLASMALLM_LSP_MEMORY_MB", "lots");
        CHECK_EQ(totalMemory(), qint64(0));
        CHECK(!smallMemory());
        qputenv("PLASMALLM_LSP_MEMORY_MB", "-5");
        CHECK_EQ(totalMemory(), qint64(0));
    }
}

TEST(clangd_keeps_8_files_open_or_4_when_memory_is_small)
{
    CHECK(kind(u"clangd"_s).heavy);
    CHECK(kind(u"rust-analyzer"_s).heavy);
    CHECK(!kind(u"qmlls"_s).heavy);
    // Ours, started without its editor, holds most of a gigabyte.
    CHECK(kind(u"godot"_s).heavy);
    {
        const Wait::Memory plenty(16 * 1024);
        CHECK_EQ(openLimit(kind(u"clangd"_s)), 8);
        CHECK_EQ(openLimit(kind(u"rust-analyzer"_s)), 50);
        CHECK_EQ(openLimit(kind(u"qmlls"_s)), 50);
    }
    {
        const Wait::Memory small(4 * 1024);
        CHECK_EQ(openLimit(kind(u"clangd"_s)), 4);
        CHECK_EQ(openLimit(kind(u"rust-analyzer"_s)), 50);
        CHECK_EQ(openLimit(kind(u"godot"_s)), 50);
    }
}

TEST(small_memory_means_2_threads_and_no_macros)
{
    RealServers real;
    QTemporaryDir root;
    setThreadShare(ThreadShare::AllButOneCore);
    {
        const Wait::Memory small(4 * 1024);
        CHECK(threadCount() <= 2);
        const Found clangd = findServer(kind(u"clangd"_s), root.path());
        if (clangd.ok()) {
            CHECK(clangd.spec.arguments.contains(u"-j=%1"_s.arg(threadCount())));
            CHECK(clangd.unseen.isEmpty());
        }
        const Found rust = findServer(kind(u"rust-analyzer"_s), root.path());
        CHECK(rust.unseen.startsWith(u"Macros and build scripts are off on this computer to save memory"_s));
        if (rust.ok()) {
            const QJsonObject settings = rust.spec.settings.value(u"rust-analyzer"_s).toObject();
            CHECK(settings == rust.spec.initializationOptions);
            CHECK_EQ(settings.value(u"procMacro"_s).toObject().value(u"enable"_s).toBool(true), false);
            const QJsonObject cargo = settings.value(u"cargo"_s).toObject();
            CHECK_EQ(cargo.value(u"buildScripts"_s).toObject().value(u"enable"_s).toBool(true), false);
            CHECK(settings.value(u"numThreads"_s).toInt() <= 2);
            CHECK_EQ(settings.value(u"cachePriming"_s).toObject().value(u"enable"_s).toBool(true), true);
        }
        // A test's stand-in is told the same, so a test can see it said.
        qputenv("PLASMALLM_LSP_RUST_ANALYZER", "true");
        CHECK(!findServer(kind(u"rust-analyzer"_s), root.path()).unseen.isEmpty());
        qunsetenv("PLASMALLM_LSP_RUST_ANALYZER");
    }
    {
        const Wait::Memory plenty(16 * 1024);
        const Found rust = findServer(kind(u"rust-analyzer"_s), root.path());
        CHECK(rust.unseen.isEmpty());
        if (rust.ok()) {
            const QJsonObject settings = rust.spec.settings.value(u"rust-analyzer"_s).toObject();
            CHECK(!settings.contains(u"procMacro"_s));
            CHECK(!settings.contains(u"cargo"_s));
        }
    }
}

TEST(a_server_switched_off_cant_be_reached)
{
    RealServers real;
    QTemporaryDir root;
    CHECK(serverOn(u"qmlls"_s));
    // Even a test's stand-in: the switch comes first.
    qputenv("PLASMALLM_LSP_QMLLS", "true");
    CHECK(findServer(kind(u"qmlls"_s), root.path()).ok());
    setServerOn(u"qmlls"_s, false);
    CHECK(!serverOn(u"qmlls"_s));
    const Found off = findServer(kind(u"qmlls"_s), root.path());
    CHECK_EQ(off.why, u"qmlls is switched off in Settings (Tools)"_s);
    CHECK(off.spec.program.isEmpty());
    // The others are as they were.
    CHECK(serverOn(u"clangd"_s));
    CHECK(serverOn(u"godot"_s));
    setServerOn(u"qmlls"_s, true);
    CHECK(serverOn(u"qmlls"_s));
    CHECK(findServer(kind(u"qmlls"_s), root.path()).ok());
    qunsetenv("PLASMALLM_LSP_QMLLS");
}

TEST(godot_is_asked_on_its_editors_port_then_started_without_it)
{
    RealServers real;
    QTemporaryDir root;
    // Only for a Godot project.
    CHECK_EQ(findServer(kind(u"godot"_s), root.path()).why, u"Godot serves .gd files only in a Godot project, and this folder has no project.godot"_s);
    QFile project(QDir(root.path()).filePath(u"project.godot"_s));
    CHECK(project.open(QIODevice::WriteOnly));
    project.close();
    const Found godot = findServer(kind(u"godot"_s), root.path());
    CHECK(godot.ok());
    // The editor's port first, always.
    CHECK_EQ(godot.spec.port, quint16(6005));
    const QString installed = QStandardPaths::findExecutable(u"godot"_s);
    if (installed.isEmpty() && QStandardPaths::findExecutable(u"godot4"_s).isEmpty()) {
        std::printf("     (Godot isn't installed: only its editor's port is checked)\n");
        CHECK(!godot.spec.listens);
        return;
    }
    CHECK(godot.spec.listens);
    CHECK(!godot.spec.program.isEmpty());
    CHECK_EQ(godot.spec.arguments, (QStringList{u"--headless"_s, u"--editor"_s, u"--path"_s, root.path(), u"--lsp-port"_s, u"{port}"_s}));
#if defined(Q_OS_UNIX) && !defined(Q_OS_MACOS)
    // Its editor's settings apart from the user's own.
    QStringList names;
    for (const auto &[name, value] : godot.spec.environment) {
        names.append(name);
        CHECK(value.endsWith(u"/plasmallm/godot/"_s + name.mid(4, name.size() - 9).toLower()));
    }
    CHECK_EQ(names, (QStringList{u"XDG_CONFIG_HOME"_s, u"XDG_DATA_HOME"_s, u"XDG_CACHE_HOME"_s}));
#endif
}

TEST(a_tests_godot_without_its_editor_is_a_command)
{
    RealServers real;
    QTemporaryDir root;
    qputenv("PLASMALLM_LSP_GODOT_PORT", "6123");
    // The editor's port alone, as before.
    Found godot = findServer(kind(u"godot"_s), root.path());
    CHECK_EQ(godot.spec.port, quint16(6123));
    CHECK(!godot.spec.listens);
    CHECK(godot.spec.program.isEmpty());
    qputenv("PLASMALLM_LSP_GODOT", "python3 fake.py --port {port}");
    godot = findServer(kind(u"godot"_s), root.path());
    CHECK_EQ(godot.spec.port, quint16(6123));
    CHECK(godot.spec.listens);
    CHECK_EQ(godot.spec.program, u"python3"_s);
    CHECK_EQ(godot.spec.arguments, (QStringList{u"fake.py"_s, u"--port"_s, u"{port}"_s}));
}
