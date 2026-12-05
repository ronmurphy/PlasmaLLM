// The language servers PlasmaLLM knows, built in: which files each serves,
// how its program is found on this computer, and how a test points one at
// tests/fake_lsp.py instead (docs/lsp-tools.md, slice 3).
//
// No project names a server of its own, so nothing here runs a command a
// cloned project chose: the programs are the system's. Some run a little of
// the project's own code, as its IDE would: rust-analyzer its build scripts
// and macros, Godot without its editor its tool scripts and plugins.

#pragma once

#include "server.h"

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

namespace Lsp
{

struct ServerKind {
    QString id; // "clangd": what available() and serverFor() say
    QString name; // in messages: "clangd", "Godot"
    QString language; // "C++"
    QStringList extensions; // lower case, without the dot
    // Asked while still loading: clangd answers about the file from the
    // file itself at once, and its index of the rest fills in behind.
    // rust-analyzer's answers aren't worth having until it's done.
    bool answersWhileLoading = false;
    // Answers where something is implemented (textDocument/implementation):
    // a class's subclasses, a virtual function's overrides, a trait's
    // impls. clangd and rust-analyzer do; qmlls (6.12) and Godot don't say
    // they can. For offering find_implementations at all; the server's own
    // answer to `initialize` is checked too (Manager::implementations).
    bool answersImplementations = false;
    // Its environment override: PLASMALLM_LSP_CLANGD, set to a command or
    // empty for "not installed". Godot's is its editor's port, with
    // PLASMALLM_LSP_GODOT beside it for a Godot started without its editor:
    // a command given "{port}" in its arguments.
    const char *override = nullptr;
    // Holds gigabytes (clangd, rust-analyzer; Godot without its editor, most
    // of one): when memory is small, only one runs at a time, across every
    // folder, and only one of a kind in a git repository's worktrees (the
    // manager's).
    bool heavy = false;
    // Documents kept open in it, the one used longest ago closed to make
    // room, and the same when memory is small. Each one clangd has open
    // costs about 55 MB (with its preamble in TMPDIR, which is RAM on a
    // tmpfs): 50 of Plasma LLM's came to 3.5 GB (2026-11-30).
    int maxOpen = 50;
    int maxOpenSmallMemory = 50;

    // The document's language, as didOpen says it.
    QString languageId(const QString &extension) const;
};

// The table, in the order they were planned: clangd, rust-analyzer, qmlls,
// Godot.
const QList<ServerKind> &serverKinds();
// The kind serving this file, by its extension, or null.
const ServerKind *kindForPath(const QString &path);

// How a kind is reached for one project, or why it can't be.
struct Found {
    ServerSpec spec;
    QString why; // "clangd isn't installed"; empty when it can be reached
    // What it's set up not to see here, said when it finds nothing:
    // rust-analyzer's macros, off when memory is small. Else empty.
    QString unseen;
    bool ok() const
    {
        return why.isEmpty();
    }
};

// Looks it up now: the user's switch first (setServerOn), then the
// override if it's set, else the system. A real rust-analyzer counts only
// when `rust-analyzer --version` works (rustup's stand-in exists without
// it), checked once per run: the one wait here, a fraction of a second,
// the first time only.
Found findServer(const ServerKind &kind, const QString &root);

// What a kind needs in the project before its answers are true, or empty.
// clangd: a compile_commands.json (or compile_flags.txt) in the file's
// folder, or one above it up to the project's, or a build/ in one of them.
QString missingSetup(const ServerKind &kind, const QString &root, const QString &file);

// ---- How many threads a server may use -----------------------------------

// clangd's -j and rust-analyzer's numThreads: mostly for reading the whole
// project the first time, and clangd's memory grows with each (2.8 GB at
// 14 threads on Plasma LLM's code). The user's choice in the app's
// settings.
enum class ThreadShare {
    // Half the computer's threads, at least 1: the least, and the default.
    Half,
    // All but one core's threads (two with hyperthreading), left for the
    // user; never fewer than Half.
    AllButOneCore,
};
// Safe from any thread. Read when a project's server is set up
// (findServer), so a server already set up keeps the count it had.
void setThreadShare(ThreadShare share);
ThreadShare threadShare();
// What the share comes to on this computer: at most 2 when its memory is
// small, since each of clangd's threads holds about 170 MB more while it
// first reads the project.
int threadCount();
// What `share` comes to with `threads` threads, `perCore` to a core.
int threadsFor(ThreadShare share, int threads, int perCore);
// How many CPUs a Linux CPU list names ("0,8", "0-1" or "0": the threads
// sharing a core), or 0 when it can't be read so.
int cpusInList(const QByteArray &list);

// ---- Memory, and the user's switches ----------------------------------------

// The computer's memory in bytes, or 0 when it can't be told (taken as not
// small). PLASMALLM_LSP_MEMORY_MB, when set, stands in for it (the tests).
qint64 totalMemory();
// Under 7 GiB. The user counts on 8 GB as the least, and a computer sold
// with 8 GB reports about 7.3 to 7.8 GiB (the kernel's and the graphics'
// share taken off), so "under 8" would make every one of them small. When
// small: clangd uses at most 2 threads and keeps 4 files open,
// rust-analyzer runs no macros or build scripts (500 MB less on Kognit),
// and only one heavy server runs at a time.
bool smallMemory();
// Documents kept open in a server of this kind, here.
int openLimit(const ServerKind &kind);

// The user's switch for each kind, by id ("clangd"): all on until the app
// says otherwise. A kind switched off can't be reached (findServer says
// why), so the app answers with code_map. Safe from any thread; one
// running is stopped by the manager (restartAllServers(id)).
void setServerOn(const QString &id, bool on);
bool serverOn(const QString &id);

}
