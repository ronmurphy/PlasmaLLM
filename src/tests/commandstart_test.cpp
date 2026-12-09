// CommandStart (src/commandstart.*): which commands an "Always allow" by
// their start can cover, and which only as written or not at all.

#include "check.h"
#include "commandstart.h"

using namespace Qt::StringLiterals;
using CommandStart::Kind;

QDebug operator<<(QDebug debug, Kind kind)
{
    return debug << (kind == Kind::Starts ? "Starts" : kind == Kind::Exact ? "Exact" : "OneOff");
}

namespace
{
QStringList starts(const QString &command)
{
    const CommandStart::Result result = CommandStart::analyse(command);
    return result.kind == Kind::Starts ? result.starts : QStringList();
}

Kind kind(const QString &command)
{
    return CommandStart::analyse(command).kind;
}
}

TEST(programs_and_their_subcommands)
{
    CHECK_EQ(starts(u"git commit -m \"Fix the usage figures\""_s), QStringList{u"git commit"_s});
    CHECK_EQ(starts(u"git status --short"_s), QStringList{u"git status"_s});
    CHECK_EQ(starts(u"cargo build --release"_s), QStringList{u"cargo build"_s});
    CHECK_EQ(starts(u"npm test"_s), QStringList{u"npm test"_s});
    CHECK_EQ(starts(u"make -j8"_s), QStringList{u"make"_s});
    CHECK_EQ(starts(u"ls -la src"_s), QStringList{u"ls"_s});
    CHECK_EQ(starts(u"/usr/lib/qt6/bin/qmllint -I build/bin a.qml"_s), QStringList{u"/usr/lib/qt6/bin/qmllint"_s});
    CHECK_EQ(starts(u"./scripts/run.sh --fast"_s), QStringList{u"./scripts/run.sh"_s});
}

TEST(scripts_by_the_script_they_run)
{
    CHECK_EQ(starts(u"python3 tests/run_all.py agents tools"_s), QStringList{u"python3 tests/run_all.py"_s});
    CHECK_EQ(starts(u"python3 -m pytest -q"_s), QStringList{u"python3 -m pytest"_s});
    CHECK_EQ(starts(u"bash scripts/build.sh"_s), QStringList{u"bash scripts/build.sh"_s});
    CHECK_EQ(kind(u"python3 -u tests/run_all.py"_s), Kind::Exact);
    CHECK_EQ(kind(u"python3"_s), Kind::Exact);
}

TEST(cmake_only_configures_builds_and_installs)
{
    CHECK_EQ(starts(u"cmake --build build -j6"_s), QStringList{u"cmake --build"_s});
    CHECK_EQ(starts(u"cmake -B build"_s), QStringList{u"cmake -B"_s});
    CHECK_EQ(kind(u"cmake -E rm -rf build"_s), Kind::Exact);
    CHECK_EQ(kind(u"cmake -P script.cmake"_s), Kind::Exact);
}

TEST(scripts_in_the_command_are_one_offs)
{
    CHECK_EQ(kind(u"python3 -c 'print(1)'"_s), Kind::OneOff);
    CHECK_EQ(kind(u"bash -lc 'make && make install'"_s), Kind::OneOff);
    CHECK_EQ(kind(u"node -e 'console.log(1)'"_s), Kind::OneOff);
    CHECK_EQ(kind(u"perl -e 'print 1'"_s), Kind::OneOff);
    CHECK_EQ(kind(u"git status\ngit log"_s), Kind::OneOff);
    CHECK_EQ(kind(u"cat <<EOF\nhello\nEOF"_s), Kind::OneOff);
    CHECK_EQ(kind(u"cd /tmp && python3 -c 'import os'"_s), Kind::OneOff);
}

TEST(risky_programs_only_as_written)
{
    for (const QString &command : {u"rm -rf build"_s, u"sudo make install"_s, u"git push origin main"_s,
                                   u"git reset --hard HEAD~1"_s, u"git -C other commit -m x"_s, u"curl https://example.com"_s,
                                   u"find . -name '*.o' -delete"_s, u"sed -i s/a/b/ file"_s, u"npm publish"_s,
                                   u"npx some-package"_s, u"xargs rm"_s, u"/usr/bin/rm x"_s, u"docker run alpine"_s,
                                   u"time make"_s, u"cargo install ripgrep"_s, u"git commit --amend --no-edit"_s,
                                   u"git commit -a --amend -m x"_s}) {
        if (kind(command) != Kind::Exact) {
            Check::fail(__FILE__, __LINE__, u"not only as written: "_s + command);
        }
    }
}

TEST(variables_substitutions_and_files_only_as_written)
{
    CHECK_EQ(kind(u"LD_PRELOAD=x.so git status"_s), Kind::Exact);
    CHECK_EQ(kind(u"$EDITOR notes.md"_s), Kind::Exact);
    CHECK_EQ(kind(u"cmake --build build -j\"$(nproc --ignore=2)\""_s), Kind::Exact);
    CHECK_EQ(kind(u"git commit -m \"`whoami`\""_s), Kind::Exact);
    CHECK_EQ(kind(u"git log > log.txt"_s), Kind::Exact);
    CHECK_EQ(kind(u"git log >> log.txt"_s), Kind::Exact);
    CHECK_EQ(kind(u"wc -l < file"_s), Kind::Exact);
    CHECK_EQ(kind(u"diff <(ls a) <(ls b)"_s), Kind::Exact);
    CHECK_EQ(kind(u"(cd build && make)"_s), Kind::Exact);
    CHECK_EQ(kind(u"{ make; }"_s), Kind::Exact);
    CHECK_EQ(kind(u"git commit -m \"unclosed"_s), Kind::Exact);
}

TEST(quotes_and_harmless_redirections)
{
    // Inside quotes, operators are only text.
    CHECK_EQ(starts(u"git commit -m 'a && rm -rf / ; b | c > d'"_s), QStringList{u"git commit"_s});
    CHECK_EQ(starts(u"git commit -m \"a && b $HOME\""_s), QStringList{u"git commit"_s});
    // A message over several lines, inside quotes, is still one command.
    CHECK_EQ(starts(u"git commit -m \"Title\n\nBody\""_s), QStringList{u"git commit"_s});
    CHECK_EQ(starts(u"make 2>&1"_s), QStringList{u"make"_s});
    CHECK_EQ(starts(u"make > /dev/null 2>&1"_s), QStringList{u"make"_s});
    CHECK_EQ(starts(u"ls missing 2>/dev/null"_s), QStringList{u"ls"_s});
    CHECK_EQ(starts(u"make &>/dev/null"_s), QStringList{u"make"_s});
}

TEST(cd_only_inside_the_folder)
{
    const QString folder = u"/home/x/project"_s;
    const auto in = [&](const QString &command) {
        const CommandStart::Result result = CommandStart::analyse(command, folder);
        return result.kind == Kind::Starts ? result.starts : QStringList();
    };
    CHECK_EQ(in(u"cd /home/x/project && git status"_s), QStringList{u"git status"_s});
    CHECK_EQ(in(u"cd /home/x/project/build/ && make"_s), QStringList{u"make"_s});
    CHECK_EQ(CommandStart::analyse(u"cd /home/x/project-other && make"_s, folder).kind, Kind::Exact);
    CHECK_EQ(CommandStart::analyse(u"cd /home/x && make"_s, folder).kind, Kind::Exact);
    CHECK_EQ(CommandStart::analyse(u"cd /home/x/project && make"_s).kind, Kind::Exact); // no folder known
}

TEST(chained_commands_need_every_part)
{
    CHECK_EQ(starts(u"git fetch origin && git merge --ff-only origin/main"_s), (QStringList{u"git fetch"_s, u"git merge"_s}));
    CHECK_EQ(starts(u"git log --oneline | head -5"_s), (QStringList{u"git log"_s, u"head"_s}));
    CHECK_EQ(starts(u"cd build && make"_s), QStringList{u"make"_s});
    CHECK_EQ(kind(u"cd ../other && make"_s), Kind::Exact);
    CHECK_EQ(kind(u"cd ~/other && make"_s), Kind::Exact);
    CHECK_EQ(kind(u"cd && make"_s), Kind::Exact);
    CHECK_EQ(starts(u"make; make test"_s), QStringList{u"make"_s});
    CHECK_EQ(starts(u"make & make test"_s), QStringList{u"make"_s});
    CHECK_EQ(kind(u"git status && rm -rf build"_s), Kind::Exact);
    CHECK_EQ(kind(u"cd build"_s), Kind::Exact);
    CHECK_EQ(kind(u"ls && wc x && head y && tail z"_s), Kind::Exact); // too many to read in a label
    CHECK_EQ(kind(u"ls # a comment"_s), Kind::Starts);
}
