#include "commandstart.h"

#include <QHash>
#include <QList>
#include <QRegularExpression>
#include <QSet>

using namespace Qt::StringLiterals;

namespace CommandStart
{
namespace
{

// More starts than this in one command make a label nobody reads: as written only.
constexpr qsizetype MaxStarts = 3;

// Programs never allowed by their start: they delete or overwrite, run other
// commands, change the system, reach other computers, or edit in place.
const QSet<QString> &blocked()
{
    static const QSet<QString> names{
        // delete, overwrite, change permissions
        u"rm"_s, u"rmdir"_s, u"unlink"_s, u"shred"_s, u"dd"_s, u"mkfs"_s, u"truncate"_s, u"mv"_s, u"cp"_s, u"ln"_s,
        u"install"_s, u"chmod"_s, u"chown"_s, u"chgrp"_s, u"chattr"_s, u"setfacl"_s, u"tee"_s, u"sed"_s, u"awk"_s,
        u"gawk"_s, u"mount"_s, u"umount"_s, u"fdisk"_s, u"parted"_s, u"wipefs"_s,
        // run as someone else, or run other commands
        u"sudo"_s, u"doas"_s, u"su"_s, u"pkexec"_s, u"runuser"_s, u"eval"_s, u"exec"_s, u"source"_s, u"."_s,
        u"command"_s, u"builtin"_s, u"env"_s, u"xargs"_s, u"nohup"_s, u"setsid"_s, u"timeout"_s, u"time"_s,
        u"nice"_s, u"ionice"_s, u"watch"_s, u"strace"_s, u"ltrace"_s, u"gdb"_s, u"find"_s, u"fd"_s, u"parallel"_s,
        u"tmux"_s, u"screen"_s, u"npx"_s, u"bunx"_s, u"pnpx"_s, u"cmd"_s, u"cmd.exe"_s,
        // stop things, change the system, schedule
        u"kill"_s, u"pkill"_s, u"killall"_s, u"shutdown"_s, u"reboot"_s, u"poweroff"_s, u"halt"_s,
        u"systemctl"_s, u"loginctl"_s, u"service"_s, u"crontab"_s, u"at"_s, u"batch"_s, u"passwd"_s,
        u"useradd"_s, u"usermod"_s, u"userdel"_s, u"chsh"_s, u"iptables"_s, u"nft"_s, u"ufw"_s,
        // install system packages
        u"apt"_s, u"apt-get"_s, u"aptitude"_s, u"dpkg"_s, u"dnf"_s, u"yum"_s, u"zypper"_s, u"rpm"_s,
        u"pacman"_s, u"yay"_s, u"paru"_s, u"brew"_s, u"snap"_s,
        // other computers and the web
        u"ssh"_s, u"scp"_s, u"sftp"_s, u"rsync"_s, u"curl"_s, u"wget"_s, u"nc"_s, u"ncat"_s, u"netcat"_s,
        u"socat"_s, u"telnet"_s, u"ftp"_s, u"gh"_s, u"open"_s, u"xdg-open"_s,
    };
    return names;
}

// Programs that run a script: allowed by the script they run.
bool isInterpreter(const QString &base)
{
    static const QSet<QString> names{u"node"_s, u"nodejs"_s, u"perl"_s, u"ruby"_s, u"php"_s, u"lua"_s, u"luajit"_s, u"bash"_s,
                                     u"sh"_s, u"zsh"_s, u"fish"_s, u"dash"_s, u"ksh"_s, u"tcsh"_s, u"csh"_s,
                                     u"Rscript"_s, u"pwsh"_s, u"powershell"_s, u"osascript"_s, u"tclsh"_s, u"julia"_s};
    static const QRegularExpression python(u"^(python|pypy)[0-9.]*$"_s);
    return names.contains(base) || python.match(base).hasMatch();
}

bool isPython(const QString &base)
{
    static const QRegularExpression python(u"^(python|pypy)[0-9.]*$"_s);
    return python.match(base).hasMatch();
}

// An interpreter's first option that runs code given in the command itself
// (python3 -c, bash -lc, node -e, php -r) or read from the input (-).
bool runsInlineCode(const QString &option)
{
    static const QSet<QString> long_{u"--eval"_s, u"--print"_s, u"--command"_s, u"-"_s};
    static const QRegularExpression cluster(u"^-[A-Za-z]*[ceEpr][A-Za-z]*$"_s);
    return long_.contains(option) || cluster.match(option).hasMatch();
}

// Programs with subcommands, allowed by program and subcommand ("git commit").
// `allowed` set: only those; otherwise every subcommand but the `refused` ones
// (publishing, signing in, removing, running arbitrary packages).
struct Subcommands {
    QSet<QString> allowed;
    QSet<QString> refused;
};

const QHash<QString, Subcommands> &subcommandPrograms()
{
    static const QSet<QString> js{u"publish"_s, u"unpublish"_s, u"login"_s, u"logout"_s, u"adduser"_s, u"owner"_s,
                                  u"deprecate"_s, u"token"_s, u"exec"_s, u"x"_s, u"dlx"_s, u"link"_s,
                                  u"unlink"_s, u"access"_s, u"team"_s, u"profile"_s, u"config"_s, u"set"_s};
    static const QSet<QString> python{u"uninstall"_s, u"config"_s, u"tool"_s, u"self"_s};
    static const QSet<QString> containers{u"build"_s, u"ps"_s, u"images"_s, u"logs"_s, u"inspect"_s,
                                          u"version"_s, u"info"_s};
    static const QHash<QString, Subcommands> programs{
        // Only what reads, or changes this repository's own history and files.
        {u"git"_s, {{u"status"_s, u"log"_s, u"diff"_s, u"show"_s, u"add"_s, u"commit"_s, u"fetch"_s, u"merge"_s,
                     u"pull"_s, u"blame"_s, u"grep"_s, u"ls-files"_s, u"ls-tree"_s, u"rev-parse"_s,
                     u"rev-list"_s, u"describe"_s, u"shortlog"_s, u"check-ignore"_s, u"cat-file"_s,
                     u"merge-base"_s, u"show-ref"_s, u"for-each-ref"_s},
                    {}}},
        {u"cargo"_s, {{}, {u"publish"_s, u"login"_s, u"logout"_s, u"owner"_s, u"yank"_s, u"install"_s, u"uninstall"_s}}},
        {u"npm"_s, {{}, js}},
        {u"pnpm"_s, {{}, js}},
        {u"yarn"_s, {{}, js}},
        {u"bun"_s, {{}, {u"publish"_s, u"x"_s, u"link"_s, u"unlink"_s, u"upgrade"_s, u"pm"_s}}},
        {u"deno"_s, {{}, {u"eval"_s, u"repl"_s, u"install"_s, u"uninstall"_s, u"upgrade"_s, u"publish"_s, u"x"_s}}},
        {u"go"_s, {{}, {u"install"_s, u"clean"_s, u"env"_s, u"get"_s}}},
        {u"pip"_s, {{}, python}},
        {u"pip3"_s, {{}, python}},
        {u"uv"_s, {{}, python}},
        {u"docker"_s, {containers, {}}},
        {u"podman"_s, {containers, {}}},
        {u"kubectl"_s, {{u"get"_s, u"describe"_s, u"logs"_s, u"explain"_s, u"version"_s}, {}}},
        {u"adb"_s, {{u"devices"_s, u"logcat"_s, u"install"_s, u"get-state"_s, u"wait-for-device"_s, u"version"_s}, {}}},
        {u"flatpak"_s, {{u"list"_s, u"info"_s, u"run"_s, u"search"_s, u"remote-ls"_s, u"--version"_s}, {}}},
        {u"meson"_s, {{}, {}}},
        {u"rustup"_s, {{}, {u"self"_s, u"uninstall"_s}}},
        {u"dotnet"_s, {{}, {u"nuget"_s, u"tool"_s}}},
    };
    return programs;
}

// cmake's ways of being run that only configure, build or install the project
// (not -E, its own little shell with rm, nor -P, which runs a script).
const QSet<QString> &cmakeModes()
{
    static const QSet<QString> modes{u"--build"_s, u"-B"_s, u"-S"_s, u"--preset"_s, u"--install"_s, u"--workflow"_s};
    return modes;
}

enum class PartKind {
    Neutral, // `cd somewhere`: needs no rule of its own
    Start,
    Exact,
    OneOff,
};

struct Part {
    PartKind kind;
    QString start;
};

// Whether `cd target` stays inside `folder`: a plain relative path, or an
// absolute one under it (not "..", "~", "-", a variable, or home with no target).
bool staysInside(const QString &target, const QString &folder)
{
    if (target.isEmpty() || target.startsWith(u'~') || target.startsWith(u'-') || target.contains(u'$')) {
        return false;
    }
    const QStringList pieces = target.split(u'/', Qt::SkipEmptyParts);
    if (pieces.contains(u".."_s)) {
        return false;
    }
    if (!target.startsWith(u'/')) {
        return true;
    }
    QString root = folder;
    while (root.size() > 1 && root.endsWith(u'/')) {
        root.chop(1);
    }
    QString path = target;
    while (path.size() > 1 && path.endsWith(u'/')) {
        path.chop(1);
    }
    return root.startsWith(u'/') && root.size() > 1 && (path == root || path.startsWith(root + u'/'));
}

Part analysePart(const QStringList &words, const QString &folder)
{
    const QString &program = words.first();
    if (program == u"cd"_s) {
        return words.size() == 2 && staysInside(words.at(1), folder) ? Part{PartKind::Neutral, {}} : Part{PartKind::Exact, {}};
    }
    // `NAME=value cmd`: a variable can change what any program does (LD_PRELOAD).
    static const QRegularExpression assignment(u"^[A-Za-z_][A-Za-z0-9_]*="_s);
    static const QRegularExpression unclear(u"[$*?\\[\\]=]"_s);
    if (assignment.match(program).hasMatch() || unclear.match(program).hasMatch() || program.isEmpty()) {
        return {PartKind::Exact, {}};
    }
    const QString base = program.mid(program.lastIndexOf(u'/') + 1);
    if (blocked().contains(base)) {
        return {PartKind::Exact, {}};
    }
    const QString second = words.size() > 1 ? words.at(1) : QString();
    if (isInterpreter(base)) {
        if (words.size() < 2) {
            return {PartKind::Exact, {}};
        }
        if (runsInlineCode(second)) {
            return {PartKind::OneOff, {}};
        }
        if (isPython(base) && second == u"-m"_s) {
            return words.size() > 2 && !words.at(2).startsWith(u'-') ? Part{PartKind::Start, program + u" -m "_s + words.at(2)}
                                                                      : Part{PartKind::Exact, {}};
        }
        if (second.startsWith(u'-')) {
            return {PartKind::Exact, {}};
        }
        return {PartKind::Start, program + u' ' + second};
    }
    if (base == u"cmake"_s) {
        return cmakeModes().contains(second) ? Part{PartKind::Start, program + u' ' + second} : Part{PartKind::Exact, {}};
    }
    if (const auto it = subcommandPrograms().constFind(base); it != subcommandPrograms().cend()) {
        const bool known = it->allowed.contains(second);
        if (second.isEmpty() || (second.startsWith(u'-') && !known) || (!it->allowed.isEmpty() && !known) || it->refused.contains(second)) {
            return {PartKind::Exact, {}};
        }
        // Options that make an allowed subcommand undo work: "git commit …" is
        // a fair promise for new commits, not for rewriting the last one.
        if (base == u"git"_s && second == u"commit"_s && words.contains(u"--amend"_s)) {
            return {PartKind::Exact, {}};
        }
        return {PartKind::Start, program + u' ' + second};
    }
    return {PartKind::Start, program};
}

// The command's parts (split at && || | ; & and newlines), each as words with
// the quotes taken off, and whether anything in it rules a start out.
struct Scan {
    QList<QStringList> parts;
    bool unsafe = false; // command substitution, output to a file, grouping…
    bool oneOff = false; // several lines, or a here-document
};

bool isOperatorChar(QChar c)
{
    return c == u';' || c == u'|' || c == u'&' || c == u'<' || c == u'>' || c == u'(' || c == u')';
}

Scan scan(const QString &text)
{
    Scan out;
    QStringList words;
    QString word;
    bool inWord = false;
    const auto endWord = [&] {
        if (inWord) {
            words.append(word);
            word.clear();
            inWord = false;
        }
    };
    const auto endPart = [&] {
        endWord();
        if (!words.isEmpty()) {
            out.parts.append(words);
            words.clear();
        }
    };
    const qsizetype n = text.size();
    for (qsizetype i = 0; i < n; ++i) {
        const QChar c = text.at(i);
        const QChar next = i + 1 < n ? text.at(i + 1) : QChar();
        if (c == u'\'') {
            const qsizetype close = text.indexOf(u'\'', i + 1);
            if (close < 0) {
                out.unsafe = true;
                return out;
            }
            word += text.mid(i + 1, close - i - 1);
            inWord = true;
            i = close;
            continue;
        }
        if (c == u'"') {
            inWord = true;
            qsizetype j = i + 1;
            for (; j < n && text.at(j) != u'"'; ++j) {
                const QChar d = text.at(j);
                if (d == u'\\' && j + 1 < n) {
                    const QChar e = text.at(j + 1);
                    if (e == u'"' || e == u'\\' || e == u'$' || e == u'`') {
                        word += e;
                        ++j;
                        continue;
                    }
                }
                if (d == u'`' || (d == u'$' && j + 1 < n && text.at(j + 1) == u'(')) {
                    out.unsafe = true;
                }
                word += d;
            }
            if (j >= n) {
                out.unsafe = true;
                return out;
            }
            i = j;
            continue;
        }
        if (c == u'\\') {
            if (next == u'\n') {
                ++i; // a line continued
            } else if (!next.isNull()) {
                word += next;
                inWord = true;
                ++i;
            }
            continue;
        }
        if (c == u'\n' || c == u'\r') {
            out.oneOff = true;
            endPart();
            continue;
        }
        if (c.isSpace()) {
            endWord();
            continue;
        }
        if (c == u'#' && !inWord) {
            break; // a comment to the end (a newline after it already made it a one-off)
        }
        if (c == u'`' || (c == u'$' && next == u'(')) {
            out.unsafe = true;
            word += c;
            inWord = true;
            continue;
        }
        if (c == u'(' || c == u')' || ((c == u'{' || c == u'}') && !inWord)) {
            out.unsafe = true; // subshells and groups
            continue;
        }
        if (c == u';') {
            endPart();
            continue;
        }
        if (c == u'|') {
            if (next == u'|' || next == u'&') {
                ++i;
            }
            endPart();
            continue;
        }
        if (c == u'&' && next != u'>') {
            if (next == u'&') {
                ++i;
            }
            endPart();
            continue;
        }
        if (c == u'>' || c == u'<' || c == u'&') {
            // A redirection; "2>" belongs to it, not to the words.
            static const QRegularExpression digits(u"^[0-9]+$"_s);
            if (inWord && digits.match(word).hasMatch()) {
                word.clear();
                inWord = false;
            }
            endWord();
            qsizetype j = i;
            QString op;
            if (text.at(j) == u'&') {
                op += text.at(j++);
            }
            op += text.at(j++);
            while (j < n && op.size() < 3 && (text.at(j) == u'>' || text.at(j) == u'<' || text.at(j) == u'&' || text.at(j) == u'|' || text.at(j) == u'(')) {
                op += text.at(j++);
            }
            if (op.contains(u"<<"_s)) {
                out.oneOff = true; // a here-document or here-string: a script in the command
                return out;
            }
            if (op.endsWith(u'(')) {
                out.unsafe = true; // process substitution
                return out;
            }
            while (j < n && (text.at(j) == u' ' || text.at(j) == u'\t')) {
                ++j;
            }
            qsizetype k = j;
            while (k < n && !text.at(k).isSpace() && !isOperatorChar(text.at(k)) && text.at(k) != u'\'' && text.at(k) != u'"') {
                ++k;
            }
            const QString target = text.mid(j, k - j);
            const bool duplicate = op.endsWith(u'&') && (digits.match(target).hasMatch() || target == u"-"_s);
            if (!duplicate && target != u"/dev/null"_s) {
                out.unsafe = true; // reads or writes a file
                return out;
            }
            i = k - 1;
            continue;
        }
        word += c;
        inWord = true;
    }
    endPart();
    return out;
}

}

Result analyse(const QString &command, const QString &folder)
{
    const Scan scanned = scan(command.trimmed());
    if (scanned.oneOff) {
        return {Kind::OneOff, {}};
    }
    QStringList starts;
    bool exact = scanned.unsafe || scanned.parts.isEmpty();
    for (const QStringList &words : scanned.parts) {
        const Part part = analysePart(words, folder);
        if (part.kind == PartKind::OneOff) {
            return {Kind::OneOff, {}};
        }
        if (part.kind == PartKind::Exact) {
            exact = true;
        } else if (part.kind == PartKind::Start && !starts.contains(part.start)) {
            starts.append(part.start);
        }
    }
    if (exact || starts.isEmpty() || starts.size() > MaxStarts) {
        return {Kind::Exact, {}};
    }
    return {Kind::Starts, starts};
}

}
