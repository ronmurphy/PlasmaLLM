// Tests of blast.h (docs/blast-radius.md, slice 1): made-up projects as they
// were at a turn's start and at its end, and what the check finds.

#include "blast.h"

#include "check.h"

using namespace Qt::StringLiterals;

namespace
{

using Sources = QList<std::pair<QString, QString>>;

Blast::Report checked(const Sources &before, const Sources &after)
{
    return Blast::check(CodeMap::of(before), CodeMap::of(after));
}

QStringList findings(const Blast::Report &report)
{
    QStringList lines;
    for (const Blast::Finding &finding : report.findings) {
        lines.append(finding.text());
    }
    return lines;
}

// `sources` with the file `rel` given new text, or left out if `text` is null.
Sources with(Sources sources, const QString &rel, const QString &text)
{
    for (qsizetype i = 0; i < sources.size(); ++i) {
        if (sources.at(i).first == rel) {
            if (text.isNull()) {
                sources.removeAt(i);
            } else {
                sources[i].second = text;
            }
            return sources;
        }
    }
    if (!text.isNull()) {
        sources.append({rel, text});
    }
    return sources;
}

const Sources rustProject{
    {u"src/lib.rs"_s, u"pub fn first() {}\n\npub fn alpha() -> i32 {\n    1\n}\n\npub fn last() {}\n"_s},
    {u"src/main.rs"_s, u"fn main() {\n    let a = alpha();\n    // alpha() is old\n    first();\n    last();\n}\n"_s},
};

}

TEST(nothing_changed_says_nothing)
{
    const Blast::Report report = checked(rustProject, rustProject);
    CHECK(report.changed.isEmpty());
    CHECK(report.text().isEmpty());
}

TEST(a_change_that_breaks_nothing_says_so)
{
    const Blast::Report report = checked(rustProject, with(rustProject, u"src/lib.rs"_s, u"pub fn first() {}\n\npub fn alpha() -> i32 {\n    2\n}\n\npub fn last() {}\n"_s));
    CHECK_EQ(report.changed, QStringList{u"src/lib.rs"_s});
    CHECK(report.findings.isEmpty());
    CHECK_EQ(report.text(), u"No issues found for blast radius"_s);
    // What it checked, for the tool's answer.
    CHECK_EQ(report.checked(), u"Checked by name: 1 changed file (Rust 1)."_s);
}

TEST(a_report_says_what_it_checked_by_language)
{
    Blast::Report report;
    CHECK(report.checked().isEmpty());
    report.changed = {u"CMakeLists.txt"_s, u"game/enemy.gd"_s, u"game/level.tscn"_s, u"game/player.gd"_s, u"tools/Makefile"_s, u"x.zig"_s};
    // The most first, then by name.
    CHECK_EQ(report.checked(), u"Checked by name: 6 changed files (GDScript 2, .zig 1, CMake 1, Godot scenes 1, no extension 1)."_s);
    report.changed = {u"src/a.cpp"_s, u"src/a.h"_s, u"ui/Main.qml"_s};
    CHECK_EQ(report.checked(), u"Checked by name: 3 changed files (C/C++ 2, QML 1)."_s);
    // Nothing to say when it couldn't compare.
    report.error = u"There's no commit nope."_s;
    CHECK(report.checked().isEmpty());
}

TEST(a_report_from_a_worktree_says_so_first)
{
    Blast::Report report;
    report.note = u"From the worktree ~/Documents/app-coop (branch coop-save)."_s;
    // Nothing changed: nothing at all, as before.
    CHECK(report.text().isEmpty());
    report.changed = {u"game/enemy.gd"_s};
    CHECK_EQ(report.text(), u"From the worktree ~/Documents/app-coop (branch coop-save).\nNo issues found for blast radius"_s);
    report.since = u"HEAD (43abca7)"_s;
    report.changed.clear();
    CHECK_EQ(report.text(), u"From the worktree ~/Documents/app-coop (branch coop-save).\nNo code changed since HEAD (43abca7)."_s);
    report.error = u"There's no commit nope."_s;
    CHECK_EQ(report.text(), u"From the worktree ~/Documents/app-coop (branch coop-save).\nThere's no commit nope."_s);
    // The finding's key, which marks are kept by, doesn't change.
    Blast::Finding finding;
    finding.rel = u"game/main.gd"_s;
    finding.name = u"hit"_s;
    finding.reason = u"hit() was removed from game/enemy.gd; still called here"_s;
    CHECK_EQ(finding.key(), u"game/main.gd\nhit\nhit() was removed from game/enemy.gd; still called here"_s);
}

TEST(a_removed_function_still_called_is_found)
{
    const Blast::Report report = checked(rustProject, with(rustProject, u"src/lib.rs"_s, u"pub fn first() {}\n\npub fn last() {}\n"_s));
    // The mention in a comment isn't a call.
    CHECK_EQ(findings(report), QStringList{u"src/main.rs > alpha > 2 - alpha() was removed from src/lib.rs; still called here (by name)"_s});
    if (!report.findings.isEmpty()) {
        CHECK(report.findings.first().kind == Blast::Finding::Kind::StillUsed);
        CHECK_EQ(report.findings.first().definedIn, u"src/lib.rs"_s);
        CHECK_EQ(report.findings.first().definedLine, 3);
    }
}

TEST(a_moved_function_is_no_finding)
{
    Sources after = with(rustProject, u"src/lib.rs"_s, u"pub fn first() {}\n\npub fn last() {}\n"_s);
    after = with(after, u"src/util.rs"_s, u"pub fn alpha() -> i32 {\n    1\n}\n"_s);
    const Blast::Report report = checked(rustProject, after);
    CHECK(report.findings.isEmpty());
    CHECK_EQ(report.changed, (QStringList{u"src/lib.rs"_s, u"src/util.rs"_s}));
}

TEST(a_renamed_function_says_its_new_name)
{
    const Blast::Report report =
        checked(rustProject, with(rustProject, u"src/lib.rs"_s, u"pub fn first() {}\n\npub fn gamma() -> i32 {\n    1\n}\n\npub fn last() {}\n"_s));
    CHECK_EQ(findings(report), QStringList{u"src/main.rs > alpha > 2 - alpha() was renamed to gamma in src/lib.rs; this still says alpha (by name)"_s});
}

TEST(a_removed_type_still_used_is_found)
{
    const Sources before{
        {u"src/tree.rs"_s, u"pub struct Tree {\n    pub size: usize,\n}\n\npub struct Leaf;\n"_s},
        {u"src/main.rs"_s, u"use crate::tree::Tree;\n\nfn grow(t: &Tree) -> usize {\n    t.size\n}\n"_s},
    };
    const Blast::Report report = checked(before, with(before, u"src/tree.rs"_s, u"pub struct Leaf;\n"_s));
    // Its `use` is broken too.
    CHECK_EQ(findings(report), (QStringList{u"src/main.rs > Tree > 1 - Tree was removed from src/tree.rs; still used here (by name)"_s,
                                            u"src/main.rs > Tree > 3 - Tree was removed from src/tree.rs; still used here (by name)"_s}));
}

TEST(a_function_of_a_deleted_file_still_called)
{
    const Sources before{
        {u"src/a.py"_s, u"def helper(x):\n    return x\n"_s},
        {u"src/b.py"_s, u"from src.a import helper\n\ndef run():\n    return helper(1)\n"_s},
    };
    const Blast::Report report = checked(before, with(before, u"src/a.py"_s, QString()));
    CHECK(findings(report).contains(u"src/b.py > helper > 4 - helper() was in src/a.py, which was deleted (by name)"_s));
}

// From a Godot project: a constant AMBER removed from one file, while another file
// and a test only had "AMBER" in strings, a label and a check's text.
TEST(a_name_only_in_a_string_is_no_use)
{
    const Sources before{
        {u"ui/panel.gd"_s, u"extends Control\n\nconst AMBER := Color(0.9, 0.6, 0.4)\nconst PAD := 4\n\nfunc _draw():\n\tdraw_rect(Rect2(), AMBER)\n"_s},
        {u"core/stats.gd"_s, u"const LABELS := {&\"amber\": \"AMBER\"}\n"_s},
        {u"tests/run.gd"_s, u"func run():\n\tcheck(h.begins_with(\"AMBER\"))\n"_s},
        {u"ui/uses.gd"_s, u"func paint():\n\treturn AMBER\n"_s},
    };
    const Blast::Report report = checked(before, with(before, u"ui/panel.gd"_s,
                                                      u"extends Control\n\nconst PAD := 4\n\nfunc _draw():\n\tdraw_rect(Rect2(), Color.WHITE)\n"_s));
    CHECK_EQ(findings(report), QStringList{u"ui/uses.gd > AMBER > 2 - AMBER was removed from ui/panel.gd; still used here (by name)"_s});
}

TEST(names_another_type_or_the_language_has_are_left_alone)
{
    // GDScript: a project method named like the language's own (`size`);
    // `items.size()` is the Array's.
    const Sources gd{
        {u"bag.gd"_s, u"class_name Bag\n\nfunc size() -> int:\n\treturn 0\n\nfunc keep() -> void:\n\tpass\n"_s},
        {u"main.gd"_s, u"func _ready() -> void:\n\tvar bag := Bag.new()\n\tvar items := []\n\tprint(items.size())\n"_s},
    };
    CHECK(checked(gd, with(gd, u"bag.gd"_s, u"class_name Bag\n\nfunc keep() -> void:\n\tpass\n"_s)).findings.isEmpty());

    // Rust: a removed `Store::exists`, against `Path::exists` and a file
    // that never names Store.
    const Sources rs{
        {u"src/store.rs"_s, u"pub struct Store;\n\nimpl Store {\n    pub fn exists(&self) -> bool {\n        true\n    }\n}\n"_s},
        {u"src/a.rs"_s, u"fn a(p: &str) -> bool {\n    Path::exists(p)\n}\n"_s},
        {u"src/b.rs"_s, u"fn b(x: &Thing) -> bool {\n    x.exists()\n}\n"_s},
        {u"src/c.rs"_s, u"fn c(s: &Store) -> bool {\n    s.exists()\n}\n"_s},
    };
    CHECK_EQ(findings(checked(rs, with(rs, u"src/store.rs"_s, u"pub struct Store;\n"_s))),
             QStringList{u"src/c.rs > exists > 2 - exists() was removed from src/store.rs; still called here (by name)"_s});

    // C++: a removed free function, against some object's method of that name.
    const Sources cpp{
        {u"src/load.cpp"_s, u"void load(int a)\n{\n}\n\nvoid keep()\n{\n}\n"_s},
        {u"src/main.cpp"_s, u"void run()\n{\n    widget.load(1);\n    load(2);\n}\n"_s},
    };
    CHECK_EQ(findings(checked(cpp, with(cpp, u"src/load.cpp"_s, u"void keep()\n{\n}\n"_s))),
             QStringList{u"src/main.cpp > load > 4 - load() was removed from src/load.cpp; still called here (by name)"_s});
}

TEST(a_rust_item_from_another_module_comes_in_by_its_modules_name)
{
    const Sources before{
        {u"src/bottom.rs"_s, u"pub enum Tab {\n    Terminal,\n}\n\npub fn kept() {}\n"_s},
        {u"src/terminal.rs"_s, u"use egui::Key::*;\n\n/// For the bottom panel.\nfn byte(key: Key) -> u8 {\n    match key {\n        Tab => 9,\n        _ => 0,\n    }\n}\n"_s},
        {u"src/panes.rs"_s, u"use crate::bottom::Tab;\n\nfn first() -> Tab {\n    Tab::Terminal\n}\n"_s},
    };
    // terminal.rs's `Tab` is egui's key: "bottom" there is a comment's.
    Sources after = with(before, u"src/bottom.rs"_s, u"pub fn kept() {}\n"_s);
    CHECK_EQ(findings(checked(before, after)),
             (QStringList{u"src/panes.rs > Tab > 1 - Tab was removed from src/bottom.rs; still used here (by name)"_s,
                          u"src/panes.rs > Tab > 3 - Tab was removed from src/bottom.rs; still used here (by name)"_s,
                          u"src/panes.rs > Tab > 4 - Tab was removed from src/bottom.rs; still used here (by name)"_s}));
    // A folder's mod.rs is the folder's module.
    const Sources withUi{
        {u"src/ui/mod.rs"_s, u"pub struct Pane;\n\npub fn kept() {}\n"_s},
        {u"src/app.rs"_s, u"use crate::ui::Pane;\n"_s},
    };
    CHECK_EQ(findings(checked(withUi, with(withUi, u"src/ui/mod.rs"_s, u"pub fn kept() {}\n"_s))),
             (QStringList{u"src/app.rs > Pane > 1 - Pane was removed from src/ui/mod.rs; still used here (by name)"_s}));
}

TEST(a_name_qml_defines_may_be_what_qml_means_by_a_cpp_one)
{
    // C++'s start() is gone, but the QML file has its own: its call is that.
    const Sources before{
        {u"src/session.cpp"_s, u"void Session::start()\n{\n}\n\nvoid Session::stop()\n{\n}\n"_s},
        {u"ui/Main.qml"_s, u"import QtQuick\nItem {\n    function start() {}\n    Component.onCompleted: start()\n}\n"_s},
    };
    CHECK_EQ(findings(checked(before, with(before, u"src/session.cpp"_s, u"void Session::stop()\n{\n}\n"_s))), QStringList());
}

TEST(a_qualified_name_counts_only_through_its_own_module_or_namespace)
{
    const Sources before{
        {u"src/diff.h"_s, u"namespace LineDiff\n{\n\nstruct Result {\n};\n\n}\n"_s},
        {u"src/gitwatch.rs"_s, u"pub fn take() {}\n\npub fn keep() {}\n"_s},
        {u"src/a.cpp"_s, u"void a()\n{\n    LineDiff::Result r;\n    std::fmt::Result s;\n}\n"_s},
        {u"src/main.rs"_s, u"fn main() {\n    gitwatch::take();\n    other::take();\n}\n"_s},
    };
    Sources after = with(before, u"src/diff.h"_s, u"namespace LineDiff\n{\n}\n"_s);
    after = with(after, u"src/gitwatch.rs"_s, u"pub fn keep() {}\n"_s);
    CHECK_EQ(findings(checked(before, after)), (QStringList{
                                                   u"src/a.cpp > Result > 3 - Result was removed from src/diff.h; still used here (by name)"_s,
                                                   u"src/main.rs > take > 2 - take() was removed from src/gitwatch.rs; still called here (by name)"_s,
                                               }));
}

TEST(a_name_is_used_from_its_own_languages_and_qml_from_cpp)
{
    const Sources before{
        {u"ui/Panel.qml"_s, u"import QtQuick\n\nItem {\n}\n"_s},
        {u"ui/Main.qml"_s, u"import QtQuick\n\nItem {\n    Text { text: FileUtils.shortPath(\"x\") }\n}\n"_s},
        {u"src/fileutils.h"_s, u"class FileUtils\n{\npublic:\n    Q_INVOKABLE QString shortPath(const QString &path) const;\n};\n"_s},
        {u"src/fileutils.cpp"_s, u"QString FileUtils::shortPath(const QString &path) const\n{\n    return path;\n}\n"_s},
        {u"tests/map_test.cpp"_s, u"void test()\n{\n    check(QStringLiteral(\"Panel\"));\n}\n"_s},
    };
    // A QML component deleted: its name in a C++ test's string isn't a use.
    CHECK(checked(before, with(before, u"ui/Panel.qml"_s, QString())).findings.isEmpty());
    // A C++ method QML calls, removed: QML's call is found.
    Sources after = with(before, u"src/fileutils.cpp"_s, u"\n"_s);
    after = with(after, u"src/fileutils.h"_s, u"class FileUtils\n{\npublic:\n};\n"_s);
    CHECK_EQ(findings(checked(before, after)), QStringList{u"ui/Main.qml > shortPath > 4 - shortPath() was removed from src/fileutils.cpp; still called here (by name)"_s});
}

TEST(calls_that_no_longer_fit_their_parameters)
{
    const Sources before{
        {u"src/math.rs"_s, u"pub fn add(a: i32) -> i32 {\n    a\n}\n"_s},
        {u"src/main.rs"_s, u"fn main() {\n    add(1);\n    add(1, 2);\n    add(\n        3,\n    );\n}\n"_s},
    };
    const Blast::Report report = checked(before, with(before, u"src/math.rs"_s, u"pub fn add(a: i32, b: i32) -> i32 {\n    a + b\n}\n"_s));
    // `add(1, 2)` fits now (and was wrong before); the call over three lines
    // isn't counted.
    CHECK_EQ(findings(report), QStringList{u"src/main.rs > add > 2 - add() takes 2 arguments now; given 1 (by name)"_s});
    if (!report.findings.isEmpty()) {
        CHECK(report.findings.first().kind == Blast::Finding::Kind::Arguments);
        CHECK_EQ(report.findings.first().definedIn, u"src/math.rs"_s);
    }
    // Three now: `add(1, 2)` was wrong before too, so it's misread or not
    // this turn's doing, and isn't listed.
    CHECK_EQ(findings(checked(before, with(before, u"src/math.rs"_s, u"pub fn add(a: i32, b: i32, c: i32) -> i32 {\n    a\n}\n"_s))),
             QStringList{u"src/main.rs > add > 2 - add() takes 3 arguments now; given 1 (by name)"_s});
}

TEST(python_defaults_and_named_arguments)
{
    const Sources before{
        {u"store.py"_s, u"class Store:\n    def save(self, path):\n        pass\n\ndef load(a, b):\n    return a\n"_s},
        {u"main.py"_s, u"from store import Store, load\n\ns = Store()\ns.save(\"x\")\ns.save(path=\"y\")\nload(1, 2)\n"_s},
    };
    // A new parameter with a default: the old calls still fit.
    CHECK(checked(before, with(before, u"store.py"_s, u"class Store:\n    def save(self, path, tries=3):\n        pass\n\ndef load(a, b):\n    return a\n"_s))
              .findings.isEmpty());
    // One taken away: the call with two is found, and `self` isn't counted.
    CHECK_EQ(findings(checked(before, with(before, u"store.py"_s, u"class Store:\n    def save(self, path):\n        pass\n\ndef load(a):\n    return a\n"_s))),
             QStringList{u"main.py > load > 6 - load() takes 1 argument now; given 2 (by name)"_s});
}

TEST(javascript_calls_arent_counted)
{
    const Sources before{
        {u"web/a.js"_s, u"export function send(text) {}\n"_s},
        {u"web/b.js"_s, u"import { send } from './a.js';\nsend('hi');\n"_s},
    };
    CHECK(checked(before, with(before, u"web/a.js"_s, u"export function send(text, to) {}\n"_s)).findings.isEmpty());
}

TEST(a_cpp_declaration_that_differs_from_its_definition)
{
    const Sources before{
        {u"src/server.h"_s, u"class Server\n{\npublic:\n    void start(int a, int b);\n};\n"_s},
        {u"src/server.cpp"_s, u"#include \"server.h\"\n\nvoid Server::start(int a, int b)\n{\n}\n"_s},
        // (A call outside any function is no declaration either.)
        {u"src/main.cpp"_s, u"#include \"server.h\"\n\nstatic Server server;\nstatic const bool started = (server.start(3, 4), true);\n\n"
                            u"void run(Server &s)\n{\n    s.start(1, 2);\n}\n"_s},
    };
    const Blast::Report report = checked(before, with(before, u"src/server.cpp"_s, u"#include \"server.h\"\n\nvoid Server::start(int a)\n{\n}\n"_s));
    CHECK_EQ(findings(report), (QStringList{
                                   u"src/main.cpp > start > 4 - start() takes 1 argument now; given 2 (by name)"_s,
                                   u"src/main.cpp > start > 8 - start() takes 1 argument now; given 2 (by name)"_s,
                                   u"src/server.h > start > 4 - start() is declared here with 2 parameters, but defined with 1 parameter in src/server.cpp (by name)"_s,
                               }));
}

TEST(cpp_defaults_written_in_the_header_count)
{
    const Sources before{
        {u"src/server.h"_s, u"class Server\n{\npublic:\n    void start(int a);\n};\n"_s},
        {u"src/server.cpp"_s, u"void Server::start(int a)\n{\n}\n"_s},
        {u"src/main.cpp"_s, u"void run(Server &s)\n{\n    s.start(1);\n}\n"_s},
    };
    Sources after = with(before, u"src/server.h"_s, u"class Server\n{\npublic:\n    void start(int a, int b = 0);\n};\n"_s);
    after = with(after, u"src/server.cpp"_s, u"void Server::start(int a, int b)\n{\n}\n"_s);
    CHECK(checked(before, after).findings.isEmpty());
}

TEST(cpp_defaults_in_a_declaration_over_several_lines_count)
{
    // The declaration is split over lines, and a parameter's type holds
    // brackets of its own: its default is read all the same.
    const Sources before{
        {u"src/server.h"_s, u"class Server\n{\npublic:\n    void start(int a,\n               std::function<void(int, int)> done);\n};\n"_s},
        {u"src/server.cpp"_s, u"void Server::start(int a,\n                   std::function<void(int, int)> done)\n{\n}\n"_s},
        {u"src/main.cpp"_s, u"void run(Server &s)\n{\n    s.start(1, {});\n}\n"_s},
    };
    Sources after = with(before, u"src/server.h"_s,
                         u"class Server\n{\npublic:\n    void start(int a,\n               std::function<void(int, int)> done,\n               bool remember = true);\n};\n"_s);
    after = with(after, u"src/server.cpp"_s, u"void Server::start(int a,\n                   std::function<void(int, int)> done, bool remember)\n{\n}\n"_s);
    CHECK(checked(before, after).findings.isEmpty());

    // Without the default, the old call no longer fits.
    after = with(after, u"src/server.h"_s,
                 u"class Server\n{\npublic:\n    void start(int a,\n               std::function<void(int, int)> done,\n               bool remember);\n};\n"_s);
    CHECK_EQ(findings(checked(before, after)), QStringList{u"src/main.cpp > start > 3 - start() takes 3 arguments now; given 2 (by name)"_s});
}

TEST(a_deleted_or_moved_file_still_imported)
{
    const Sources before{
        {u"web/app.js"_s, u"import { load } from './store.js';\nimport { draw } from './old.js';\nload(); draw();\n"_s},
        {u"web/store.js"_s, u"export function load() {}\n"_s},
        {u"web/old.js"_s, u"export function draw() {}\n"_s},
    };
    Sources after = with(before, u"web/store.js"_s, QString());
    after = with(after, u"web/old.js"_s, QString());
    after = with(after, u"web/parts/old.js"_s, u"export function draw() {}\n"_s);
    const QStringList found = findings(checked(before, after));
    CHECK(found.contains(u"web/app.js > ./store.js > 1 - imports web/store.js, which was deleted (by name)"_s));
    CHECK(found.contains(u"web/app.js > ./old.js > 2 - imports web/old.js, which was moved to web/parts/old.js (by name)"_s));
}

TEST(a_deleted_header_or_qml_folder_still_named)
{
    const Sources before{
        {u"src/a.cpp"_s, u"#include \"util.h\"\n#include <vector>\n#include \"missing.h\"\n\nvoid a()\n{\n}\n"_s},
        {u"src/util.h"_s, u"#pragma once\n"_s},
        {u"ui/Main.qml"_s, u"import QtQuick\nimport \"parts\"\n\nItem {\n}\n"_s},
        {u"ui/parts/Button.qml"_s, u"Item {\n}\n"_s},
    };
    Sources after = with(before, u"src/util.h"_s, QString());
    after = with(after, u"ui/parts/Button.qml"_s, QString());
    // `missing.h` led nowhere before too: no finding.
    CHECK_EQ(findings(checked(before, after)), (QStringList{
                                                   u"src/a.cpp > util.h > 1 - imports src/util.h, which was deleted (by name)"_s,
                                                   u"ui/Main.qml > parts > 2 - imports ui/parts/Button.qml, which was deleted (by name)"_s,
                                               }));
}

TEST(a_deleted_source_still_listed_in_cmakelists)
{
    const Sources before{
        {u"src/CMakeLists.txt"_s, u"add_executable(app\n    main.cpp\n    phone.cpp\n    old.cpp\n)\n"_s},
        {u"src/main.cpp"_s, u"int main()\n{\n    return 0;\n}\n"_s},
        {u"src/phone.cpp"_s, u"int phone()\n{\n    return 1;\n}\n"_s},
        {u"src/old.cpp"_s, u"int old()\n{\n    return 2;\n}\n"_s},
    };
    Sources after = with(before, u"src/phone.cpp"_s, QString());
    // Taken out of the list too: nothing to say.
    after = with(after, u"src/old.cpp"_s, QString());
    after = with(after, u"src/CMakeLists.txt"_s, u"add_executable(app\n    main.cpp\n    phone.cpp\n)\n"_s);
    CHECK_EQ(findings(checked(before, after)), (QStringList{u"src/CMakeLists.txt > phone.cpp > 3 - lists src/phone.cpp, which was deleted (by name)"_s}));
}

TEST(godot_paths_to_a_deleted_or_moved_file)
{
    const Sources before{
        {u"project.godot"_s, u"[autoload]\nGlobal=\"*res://global.gd\"\n"_s},
        {u"global.gd"_s, u"extends Node\n"_s},
        {u"player.gd"_s, u"extends CharacterBody2D\n"_s},
        {u"bullet.gd"_s, u"extends Area2D\n"_s},
        {u"enemy.gd"_s, u"extends Node2D\n"_s},
        {u"hud.gd"_s, u"extends Node\nvar b = preload(\"bullet.gd\")\nvar e = preload(\"res://enemy.gd\")\n"_s},
        {u"main.tscn"_s, u"[gd_scene format=3]\n\n[ext_resource type=\"Script\" path=\"res://player.gd\" id=\"1\"]\n"
                         u"[ext_resource type=\"Script\" uid=\"uid://abc\" path=\"res://enemy.gd\" id=\"2\"]\n"
                         u"[ext_resource type=\"Script\" uid=\"uid://def\" path=\"res://bullet.gd\" id=\"3\"]\n"_s},
    };
    Sources after = with(before, u"bullet.gd"_s, QString());
    after = with(after, u"player.gd"_s, QString());
    after = with(after, u"actors/player.gd"_s, u"extends CharacterBody2D\n"_s);
    after = with(after, u"global.gd"_s, QString());
    after = with(after, u"autoload/global.gd"_s, u"extends Node\n"_s);
    after = with(after, u"enemy.gd"_s, QString());
    after = with(after, u"actors/enemy.gd"_s, u"extends Node2D\n"_s);
    const Blast::Report report = checked(before, after);
    // A path with a uid to a moved file is left alone: Godot finds the file
    // by its uid, if its .uid file moved with it. Deleted, it's gone either way.
    CHECK_EQ(findings(report), (QStringList{
                                   u"hud.gd > bullet.gd > 2 - loads bullet.gd, which was deleted (by name)"_s,
                                   u"hud.gd > res://enemy.gd > 3 - loads enemy.gd, which was moved to actors/enemy.gd (by name)"_s,
                                   u"main.tscn > res://player.gd > 3 - loads player.gd, which was moved to actors/player.gd (by name)"_s,
                                   u"main.tscn > res://bullet.gd > 5 - loads bullet.gd, which was deleted (by name)"_s,
                                   u"project.godot > res://global.gd > 2 - loads global.gd, which was moved to autoload/global.gd (by name)"_s,
                               }));
    CHECK(report.findings.first().atRunTime);
}

TEST(a_godot_function_or_signal_godot_still_calls_by_name)
{
    const QString ready = u"func _ready():\n"
                          u"\tconnect(\"hit\", self, \"_on_hit\")\n"
                          u"\t$Timer.timeout.connect(_on_timeout)\n"
                          u"\tcall_deferred(\"reset\")\n"
                          u"\temit_signal(\"hit\")\n"
                          u"\tvar label = \"_on_hit\"\n"
                          u"\tprint(\"reset\")\n"_s;
    const Sources before{
        {u"player.gd"_s, QString(u"extends Node2D\n\nsignal hit\n\n"_s + ready +
                                 u"\nfunc _on_hit():\n\tpass\n\nfunc _on_timeout():\n\tpass\n\nfunc reset():\n\tpass\n"_s)},
        {u"main.tscn"_s, u"[gd_scene format=3]\n[connection signal=\"hit\" from=\"Player\" to=\".\" method=\"_on_hit\"]\n"_s},
    };
    const Sources after = with(before, u"player.gd"_s, QString(u"extends Node2D\n\nsignal damaged\n\n"_s + ready));
    const Blast::Report report = checked(before, after);
    // A string Godot doesn't call (`var label = "_on_hit"`, `print("reset")`)
    // is no use.
    CHECK_EQ(findings(report),
             (QStringList{
                 u"main.tscn > _on_hit > 2 - _on_hit() was removed from player.gd; Godot still looks it up here (by name)"_s,
                 u"main.tscn > hit > 2 - hit was renamed to damaged in player.gd; Godot still looks up hit here (by name)"_s,
                 u"player.gd > _on_hit > 6 - _on_hit() was removed from player.gd; Godot still looks it up here (by name)"_s,
                 u"player.gd > hit > 6 - hit was renamed to damaged in player.gd; Godot still looks up hit here (by name)"_s,
                 u"player.gd > _on_timeout > 7 - _on_timeout() was removed from player.gd; still handed on here (by name)"_s,
                 u"player.gd > reset > 8 - reset() was removed from player.gd; Godot still looks it up here (by name)"_s,
                 u"player.gd > hit > 9 - hit was renamed to damaged in player.gd; Godot still looks up hit here (by name)"_s,
             }));
    // A Callable is code, which a language server can check; a string isn't.
    for (const Blast::Finding &finding : report.findings) {
        CHECK_EQ(finding.atRunTime, finding.name != u"_on_timeout"_s);
    }
}

TEST(a_cpp_property_or_signal_qml_still_uses)
{
    const QString header = u"#pragma once\n#include <QObject>\n\nclass Session : public QObject\n{\n    Q_OBJECT\n"
                           u"    Q_PROPERTY(bool %1 READ %1 NOTIFY runningChanged)\n"
                           u"public:\n    bool %1() const;\nsignals:\n    void runningChanged();\n    void %2(const QString &reason);\n"
                           u"    void textChanged();\n};\n"_s;
    const QString qml = u"import QtQuick\n"
                        u"\n"
                        u"Item {\n"
                        u"    Session {\n"
                        u"        id: session\n"
                        u"        running: true\n"
                        u"        onTurnFinished: reason => console.log(reason)\n"
                        u"    }\n"
                        u"    TextInput {\n"
                        u"        onTextChanged: console.log(text)\n"
                        u"    }\n"
                        u"    Connections {\n"
                        u"        target: session\n"
                        u"        function onTurnFinished(reason) {}\n"
                        u"    }\n"
                        u"    Text { text: session.running ? \"on\" : \"off\" }\n"
                        u"    Timer { running: true }\n"
                        u"    // session.running\n"
                        u"}\n"_s;
    // Another file's own `running` is no reason to leave this one alone.
    const Sources before{{u"src/session.h"_s, header.arg(u"running"_s, u"turnFinished"_s)},
                         {u"ui/Card.qml"_s, u"Item {\n    readonly property bool running: false\n}\n"_s},
                         {u"ui/Main.qml"_s, qml}};
    const Sources after = with(before, u"src/session.h"_s, header.arg(u"busy"_s, u"turnEnded"_s));
    const Blast::Report report = checked(before, after);
    // A Timer's `running` isn't the Session's; the comment is no use.
    CHECK_EQ(findings(report),
             (QStringList{
                 u"ui/Main.qml > running > 6 - the property running of Session was renamed to busy in src/session.h; QML still uses running here (by name)"_s,
                 u"ui/Main.qml > onTurnFinished > 7 - the signal turnFinished() of Session was renamed to turnEnded() in src/session.h; QML still handles onTurnFinished here (by name)"_s,
                 u"ui/Main.qml > onTurnFinished > 14 - the signal turnFinished() of Session was renamed to turnEnded() in src/session.h; QML still handles onTurnFinished here (by name)"_s,
                 u"ui/Main.qml > running > 16 - the property running of Session was renamed to busy in src/session.h; QML still uses running here (by name)"_s,
             }));
}

TEST(qml_of_another_object_or_its_own_name_is_left_alone)
{
    const QString header = u"#pragma once\n#include <QObject>\n\nclass Session : public QObject\n{\n    Q_OBJECT\n%1"
                           u"signals:\n%2    void kept();\n};\n"_s;
    const QString qml = u"import QtQuick\n"
                        u"Item {\n"
                        u"    Session {\n        id: s\n        property string title: \"x\"\n    }\n"
                        u"    TextInput { onTextChanged: {} }\n"
                        u"    Connections {\n"
                        u"        target: other\n"
                        u"        function onClosed() {}\n"
                        u"    }\n"
                        u"    Text { text: s.title }\n"
                        u"    Text { text: s.moved }\n"
                        u"}\n"_s;
    const Sources before{
        {u"src/session.h"_s, header.arg(u"    Q_PROPERTY(QString title READ title CONSTANT)\n    Q_PROPERTY(int moved READ moved CONSTANT)\n"_s,
                                        u"    void textChanged();\n    void closed();\n"_s)},
        {u"src/base.h"_s, u"class Base : public QObject\n{\n    Q_OBJECT\n};\n"_s},
        {u"ui/Main.qml"_s, qml},
    };
    Sources after = with(before, u"src/session.h"_s, header.arg(QString(), QString()));
    // `moved` moved to another class: QML may mean that one.
    after = with(after, u"src/base.h"_s, u"class Base : public QObject\n{\n    Q_OBJECT\n    Q_PROPERTY(int moved READ moved CONSTANT)\n};\n"_s);
    // A TextInput's textChanged and a Connections for another object aren't
    // the Session's; `title` is the file's own, declared in its Session.
    CHECK_EQ(findings(checked(before, after)), QStringList());
}

TEST(a_qml_components_property_or_signal_another_file_still_uses)
{
    const QString card = u"import QtQuick\n\nItem {\n    id: card\n%1    property int marked: 0\n%2}\n"_s;
    const QString delegate = u"import QtQuick\n"
                             u"\n"
                             u"Item {\n"
                             u"    BlastCard {\n"
                             u"        id: blast\n"
                             u"        told: msg.outcome\n"
                             u"        onDismissed: console.log(\"gone\")\n"
                             u"    }\n"
                             u"    Text { text: blast.told }\n"
                             u"    Text { told: 1 }\n"
                             u"}\n"_s;
    const Sources before{
        {u"ui/BlastCard.qml"_s, card.arg(u"    property string told\n"_s, u"    signal dismissed()\n"_s)},
        {u"ui/MessageDelegate.qml"_s, delegate},
    };
    const Sources after = with(before, u"ui/BlastCard.qml"_s, card.arg(QString(), QString()));
    // A Text's `told` isn't the card's.
    CHECK_EQ(findings(checked(before, after)),
             (QStringList{
                 u"ui/MessageDelegate.qml > told > 6 - the property told of BlastCard was removed from ui/BlastCard.qml; QML still uses it here (by name)"_s,
                 u"ui/MessageDelegate.qml > onDismissed > 7 - the signal dismissed() of BlastCard was removed from ui/BlastCard.qml; QML still handles it here as onDismissed (by name)"_s,
                 u"ui/MessageDelegate.qml > told > 9 - the property told of BlastCard was removed from ui/BlastCard.qml; QML still uses it here (by name)"_s,
             }));
}

TEST(a_deleted_qml_components_names_in_another_file_are_its_own)
{
    const Sources before{
        {u"ui/BlastCard.qml"_s, u"import QtQuick\n\nItem {\n    readonly property int marked: 0\n}\n"_s},
        {u"ui/MessageDelegate.qml"_s, u"import QtQuick\n\nItem {\n    BlastCard {\n    }\n}\n"_s},
        {u"ui/HistoryView.qml"_s, u"import QtQuick\n\nItem {\n    function sorted(list) {\n        const marked = [];\n        marked.push(1);\n        return marked;\n    }\n}\n"_s},
    };
    // The card itself is still used; HistoryView's `marked` is its own.
    CHECK_EQ(findings(checked(before, with(before, u"ui/BlastCard.qml"_s, QString()))),
             (QStringList{u"ui/MessageDelegate.qml > BlastCard > 4 - BlastCard was in ui/BlastCard.qml, which was deleted (by name)"_s}));
}

TEST(a_connections_target_may_be_a_path)
{
    const QString header = u"#pragma once\n#include <QObject>\n\nclass Session : public QObject\n{\n    Q_OBJECT\nsignals:\n    void %1();\n};\n"_s;
    const QString pane = u"import QtQuick\n"
                         u"Item {\n"
                         u"    id: pane\n"
                         u"    required property Session session\n"
                         u"    Connections {\n"
                         u"        target: pane.session\n"
                         u"        function onReplayingChanged() {}\n"
                         u"    }\n"
                         u"}\n"_s;
    const Sources before{{u"src/session.h"_s, header.arg(u"replayingChanged"_s)}, {u"ui/ChatPane.qml"_s, pane}};
    CHECK_EQ(findings(checked(before, with(before, u"src/session.h"_s, header.arg(u"replayChanged"_s)))),
             (QStringList{u"ui/ChatPane.qml > onReplayingChanged > 7 - the signal replayingChanged() of Session was renamed to replayChanged() in src/session.h; QML still handles onReplayingChanged here (by name)"_s}));
}

namespace
{

// `functions` functions removed from src/lib.rs, each still called in
// `files` files.
Blast::Report removedAndCalled(int functions, int files)
{
    QString lib;
    for (int f = 0; f < functions; ++f) {
        lib += u"pub fn gone%1() {}\n\n"_s.arg(f);
    }
    Sources before{{u"src/lib.rs"_s, QString(lib + u"pub fn kept() {}\n"_s)}};
    for (int n = 0; n < files; ++n) {
        QString body = u"fn f() {\n    kept();\n"_s;
        for (int f = 0; f < functions; ++f) {
            body += u"    gone%1();\n"_s.arg(f);
        }
        before.append({u"src/user%1.rs"_s.arg(n, 2, 10, u'0'), QString(body + u"}\n"_s)});
    }
    return checked(before, with(before, u"src/lib.rs"_s, u"pub fn kept() {}\n"_s));
}

}

// From PlasmaLLM's run on its own code (item 51), when the code map came to
// list a C++ class's signals and Q_PROPERTYs: a gone signal is found where
// C++ still emits it, a gone property only where QML reads it (not where
// the word is a parameter, `setReplaying(bool replaying)`), and a property
// is no stand-in for a removed function of its name.
TEST(a_cpp_signal_is_found_where_cpp_emits_it_and_a_property_where_qml_reads_it)
{
    const QString header = u"#pragma once\n#include <QObject>\n\nclass Session : public QObject\n{\n    Q_OBJECT\n"
                           u"%1"
                           u"    Q_PROPERTY(QString title READ title CONSTANT)\n"
                           u"public:\n    void setReplaying(bool replaying);\n    QString title() const;\n%2};\n"_s;
    const QString source = u"#include \"session.h\"\n\nvoid Session::setReplaying(bool replaying)\n{\n    m_replaying = replaying;\n"
                           u"    Q_EMIT replayingChanged();\n}\n%1"_s;
    const Sources before{
        {u"src/session.h"_s,
         header.arg(u"    Q_PROPERTY(bool replaying READ isReplaying NOTIFY replayingChanged)\n"_s, u"Q_SIGNALS:\n    void replayingChanged();\n"_s)},
        {u"src/session.cpp"_s, source.arg(u"\nQString Session::title() const\n{\n    return {};\n}\n"_s)},
        {u"src/main.cpp"_s, u"#include \"session.h\"\n\nint main()\n{\n    Session s;\n    return s.title().size();\n}\n"_s},
        {u"ui/Pane.qml"_s, u"import QtQuick\n\nItem {\n    required property Session session\n    visible: !session.replaying\n}\n"_s},
    };
    Sources after = with(before, u"src/session.h"_s, header.arg(QString(), QString()));
    after = with(after, u"src/session.cpp"_s, source.arg(QString()));
    CHECK_EQ(findings(checked(before, after)),
             (QStringList{
                 u"src/main.cpp > title > 6 - title() was removed from src/session.cpp; still called here (by name)"_s,
                 u"src/session.cpp > replayingChanged > 6 - replayingChanged() was removed from src/session.h; still called here (by name)"_s,
                 u"src/session.h > title > 10 - title() was removed from src/session.cpp; still called here (by name)"_s,
                 u"ui/Pane.qml > replaying > 5 - the property replaying of Session was removed from src/session.h; QML still uses it here (by name)"_s,
             }));
}

TEST(the_report_lists_5_places_a_name)
{
    const Blast::Report report = removedAndCalled(3, 12);
    CHECK_EQ(report.findings.size(), 3 * Blast::MaxPerName);
    CHECK_EQ(report.more, 3 * 12 - 3 * Blast::MaxPerName);
    const QStringList lines = report.text().split(u'\n');
    CHECK_EQ(lines.first(), u"blast radius has found:"_s);
    CHECK_EQ(lines.at(1), u"src/user00.rs > gone0 > 3 - gone0() was removed from src/lib.rs; still called here (by name)"_s);
    CHECK_EQ(lines.at(lines.size() - 2), u"(and 21 more: gone0 7, gone1 7, gone2 7)"_s);
    CHECK_EQ(lines.last(), u"Changed: 1 file. The most used of them: src/lib.rs (used by 12 files)."_s);
}

TEST(the_report_lists_30_in_all)
{
    const Blast::Report report = removedAndCalled(8, 6);
    CHECK_EQ(report.findings.size(), Blast::MaxFindings);
    CHECK_EQ(report.more, 8 * 6 - Blast::MaxFindings);
    const QStringList lines = report.text().split(u'\n');
    CHECK(lines.at(lines.size() - 2).startsWith(u"(and 18 more: gone"_s));
    CHECK(lines.at(lines.size() - 2).endsWith(u", …)"_s));
}

TEST(a_findings_key_leaves_its_line_out)
{
    Blast::Finding a;
    a.rel = u"src/main.rs"_s;
    a.name = u"alpha"_s;
    a.reason = u"alpha() was removed from src/lib.rs; still called here"_s;
    a.line = 12;
    Blast::Finding b = a;
    b.line = 40;
    CHECK_EQ(a.key(), b.key());
    b.rel = u"src/other.rs"_s;
    CHECK(a.key() != b.key());
}

TEST(parameters_are_read_per_language)
{
    const auto shown = [](const QString &signature, const QString &rel, bool method = false) {
        const Blast::Parameters p = Blast::parametersOf(signature, rel, method);
        return p.known ? u"%1..%2"_s.arg(p.least).arg(p.most) : u"unknown"_s;
    };
    CHECK_EQ(shown(u"start(const QString &why, int tries = 3)"_s, u"a.cpp"_s), u"1..2"_s);
    CHECK_EQ(shown(u"f(void)"_s, u"a.c"_s), u"0..0"_s);
    CHECK_EQ(shown(u"f()"_s, u"a.c"_s), u"0..0"_s);
    CHECK_EQ(shown(u"log(const char *f, ...)"_s, u"a.c"_s), u"1..-1"_s);
    CHECK_EQ(shown(u"set(std::function<void(int, int)> cb, QMap<int, QString> m)"_s, u"a.cpp"_s), u"2..2"_s);
    CHECK_EQ(shown(u"load<T: Into<String>>( path: T, )"_s, u"a.rs"_s), u"1..1"_s);
    CHECK_EQ(shown(u"grow(&mut self, by: Vec<(i32, i32)>, f: impl Fn(i32) -> i32)"_s, u"a.rs"_s, true), u"2..2"_s);
    CHECK_EQ(shown(u"save(self, path, tries=3)"_s, u"a.py"_s, true), u"1..2"_s);
    CHECK_EQ(shown(u"run(a, *args, **kw)"_s, u"a.py"_s), u"1..-1"_s);
    CHECK_EQ(shown(u"run(a, /, b)"_s, u"a.py"_s), u"2..2"_s);
    CHECK_EQ(shown(u"run(a, *, b)"_s, u"a.py"_s), u"unknown"_s);
    CHECK_EQ(shown(u"fetch( url: String, tries: Int = 2, )"_s, u"a.kt"_s), u"1..2"_s);
    CHECK_EQ(shown(u"f(this: Window, a?: number, b: string)"_s, u"a.ts"_s), u"1..2"_s);
    CHECK_EQ(shown(u"Stop(why string, now bool)"_s, u"a.go"_s), u"2..2"_s);
    CHECK_EQ(shown(u"Sum(nums ...int)"_s, u"a.go"_s), u"0..-1"_s);
    CHECK_EQ(shown(u"Log(string m, params object[] rest)"_s, u"a.cs"_s), u"1..-1"_s);
    CHECK_EQ(shown(u"spawn(at: Vector2, speed := 3.0, safe = a == b)"_s, u"a.gd"_s), u"1..3"_s);
    CHECK_EQ(shown(u"pick(QString s = QStringLiteral(\")\"), int n)"_s, u"a.cpp"_s), u"1..2"_s);
    CHECK_EQ(shown(u"broken"_s, u"a.cpp"_s), u"unknown"_s);
    // A lifetime is no quote; a Python lambda's commas are its own.
    CHECK_EQ(shown(u"text_at<'a>(lines: &'a [String], at: usize, wide: bool)"_s, u"a.rs"_s), u"3..3"_s);
    CHECK_EQ(shown(u"sort(items, key=lambda a, b: a < b, back=False)"_s, u"a.py"_s), u"1..3"_s);
}

TEST(arguments_are_counted_on_one_line)
{
    CHECK_EQ(Blast::argumentsAt(u"let x = add(1, f(2, 3)) + add();"_s, u"add"_s), (QList<int>{2, 0}));
    CHECK_EQ(Blast::argumentsAt(u"    add(1,"_s, u"add"_s), QList<int>{-1});
    CHECK_EQ(Blast::argumentsAt(u"save(p, tries=2)"_s, u"save"_s), QList<int>{-1});
    CHECK_EQ(Blast::argumentsAt(u"save(*args)"_s, u"save"_s), QList<int>{-1});
    CHECK_EQ(Blast::argumentsAt(u"send(...parts)"_s, u"send"_s), QList<int>{-1});
    CHECK_EQ(Blast::argumentsAt(u"f(\"a, b\", 'c', x == y)"_s, u"f"_s), QList<int>{3});
    CHECK_EQ(Blast::argumentsAt(u"reload(1); unload (2)"_s, u"load"_s), QList<int>());
    CHECK_EQ(Blast::argumentsAt(u"add(1, 2,)"_s, u"add"_s), QList<int>{2});
    // Kognit's code map: a closure's parameters are one argument.
    CHECK_EQ(Blast::argumentsAt(u"let lines = lines_with(file, written, |dotted, follow| form.matches(dotted, follow))"_s, u"lines_with"_s, u"a.rs"_s),
             QList<int>{3});
    CHECK_EQ(Blast::argumentsAt(u"run(move || go(1, 2), 3)"_s, u"run"_s, u"a.rs"_s), QList<int>{2});
    CHECK_EQ(Blast::argumentsAt(u"run(lambda a, b: a + b, xs)"_s, u"run"_s, u"a.py"_s), QList<int>{2});
    // A type's `<…>` is a bracket, a comparison's `<` isn't, and a flag's `|`
    // is no closure.
    CHECK_EQ(Blast::argumentsAt(u"put(std::pair<int, int>(1, 2), a < b, c > d)"_s, u"put"_s, u"a.cpp"_s), QList<int>{3});
    CHECK_EQ(Blast::argumentsAt(u"put(HashMap::<K, V>::new(), 1)"_s, u"put"_s, u"a.rs"_s), QList<int>{2});
    CHECK_EQ(Blast::argumentsAt(u"file.open(QIODevice::WriteOnly | QIODevice::Text, 2)"_s, u"open"_s, u"a.cpp"_s), QList<int>{2});
    // C++'s digit separators and a character in quotes.
    CHECK_EQ(Blast::argumentsAt(u"wait(1'000, ',', 2'000)"_s, u"wait"_s, u"a.cpp"_s), QList<int>{3});
    // Left open, it's a misreading: not counted.
    CHECK_EQ(Blast::argumentsAt(u"put(a<b, c)"_s, u"put"_s, u"a.cpp"_s), QList<int>{-1});
    CHECK(!Blast::countsArguments(u"web/a.js"_s));
    CHECK(!Blast::countsArguments(u"ui/Main.qml"_s));
    CHECK(Blast::countsArguments(u"src/a.cpp"_s));
}

// Docs (the project's Markdown) that still name what the change removed, as
// code: in backticks, in a fenced block, `Owner::name`, or `name(` for a
// name that looks like code. After the code's findings. Not in Kognit.
TEST(a_doc_still_naming_a_removed_function_is_found)
{
    const QString lib = u"pub fn first() {}\n\npub fn load_tree() -> i32 {\n    1\n}\n\npub fn run() {}\n\npub struct Store;\n\nimpl Store {\n"
                        u"    pub fn fetch_all(&self) {}\n}\n\npub fn go() {}\n"_s;
    const QString readme = u"# Tree\n"                                       // 1
                           u"\n"                                             // 2
                           u"Call `load_tree()` to read it.\n"               // 3: in backticks
                           u"Then load_tree(path) again.\n"                  // 4: called, and looks like code
                           u"We load the tree with `cargo run`.\n"           // 5: a word of a command
                           u"Or `run` alone.\n"                              // 6: alone in backticks
                           u"The run(s) are long; load_tree is a word.\n"    // 7: a sentence
                           u"See Store::fetch_all for more.\n"               // 8: its type's
                           u"Not `QFile::fetch_all`, nor `Other.fetch_all`.\n" // 9: other types'
                           u"- [x] Remove `load_tree`\n"                     // 10: a task done
                           u"- [ ] Remove `run`\n"                           // 11: a task not done
                           u"```rust\n"                                      // 12
                           u"let n = load_tree();\n"                         // 13: in a fenced block
                           u"let f = load_tree;\n"                           // 14: not called, but fenced
                           u"```\n"                                          // 15
                           u"let f = load_tree;\n"                           // 16: in a sentence, not called
                           u"`BlastReport` and `TerminateProcess` are another project's.\n" // 17
                           u"Let's `go` (too short to tell).\n"_s;
    const Sources before{
        {u"src/lib.rs"_s, lib},
        {u"src/main.rs"_s, u"fn main() {\n    let n = load_tree();\n    first();\n}\n"_s},
        {u"README.md"_s, readme},
        {u"CHANGELOG.md"_s, u"- Removed `load_tree()`.\n"_s},
        {u"docs/guide.md"_s, u"Use `load_tree()`.\n"_s},
    };
    Sources after = with(before, u"src/lib.rs"_s, u"pub fn first() {}\n\npub struct Store;\n\nimpl Store {\n}\n"_s);
    // A line the change wrote, and a doc it added, are its own records.
    after = with(after, u"docs/guide.md"_s, u"Use `load_tree()` no more.\n"_s);
    after = with(after, u"docs/new.md"_s, u"`load_tree()` is gone.\n"_s);
    const Blast::Report report = checked(before, after);
    CHECK_EQ(findings(report), (QStringList{
                                   u"src/main.rs > load_tree > 2 - load_tree() was removed from src/lib.rs; still called here (by name)"_s,
                                   u"README.md > load_tree > 3 - load_tree() was removed from src/lib.rs; this doc still names it (by name)"_s,
                                   u"README.md > load_tree > 4 - load_tree() was removed from src/lib.rs; this doc still names it (by name)"_s,
                                   u"README.md > run > 6 - run() was removed from src/lib.rs; this doc still names it (by name)"_s,
                                   u"README.md > fetch_all > 8 - fetch_all() was removed from src/lib.rs; this doc still names it (by name)"_s,
                                   u"README.md > run > 11 - run() was removed from src/lib.rs; this doc still names it (by name)"_s,
                                   u"README.md > load_tree > 13 - load_tree() was removed from src/lib.rs; this doc still names it (by name)"_s,
                                   u"README.md > load_tree > 14 - load_tree() was removed from src/lib.rs; this doc still names it (by name)"_s,
                               }));
    if (report.findings.size() == 8) {
        CHECK(report.findings.at(1).kind == Blast::Finding::Kind::InDocs);
        CHECK_EQ(report.findings.at(1).definedIn, u"src/lib.rs"_s);
        CHECK_EQ(report.findings.at(1).definedLine, 3);
    }
    // The text has them in the same order: the docs' last.
    CHECK(report.text().indexOf(u"src/main.rs > load_tree"_s) < report.text().indexOf(u"README.md > load_tree"_s));
}

TEST(a_doc_still_naming_a_renamed_function_says_its_new_name)
{
    Sources before = with(rustProject, u"README.md"_s, u"`alpha()` reads it.\n`alpha()` is now `gamma()`.\n"_s);
    const Blast::Report report = checked(before, with(before, u"src/lib.rs"_s, u"pub fn first() {}\n\npub fn gamma() -> i32 {\n    1\n}\n\npub fn last() {}\n"_s));
    // The line naming both is the rename's own record.
    CHECK_EQ(findings(report), (QStringList{
                                   u"src/main.rs > alpha > 2 - alpha() was renamed to gamma in src/lib.rs; this still says alpha (by name)"_s,
                                   u"README.md > alpha > 1 - alpha() was renamed to gamma in src/lib.rs; this doc still says alpha (by name)"_s,
                               }));
}

TEST(a_doc_still_naming_a_deleted_or_moved_file_is_found)
{
    const QString guide = u"See src/a.rs for it.\n"                  // 1: its path
                          u"Or [the code](../src/a.rs).\n"            // 2: from the doc's folder
                          u"The file `a.rs` too, not a.rs here.\n"    // 3: its name alone, in backticks
                          u"And src/b.rs:12 there.\n"                 // 4: moved
                          u"`b.rs` by name is fine.\n"                // 5: still there, moved
                          u"Now src/c/b.rs, once src/b.rs.\n"         // 6: the move's own record
                          u"Also src/a.rsx and lib/src/a.rs.\n"_s;    // 7: other files
    const Sources before{
        {u"src/a.rs"_s, u"pub fn helper_a() {}\n"_s},
        {u"src/b.rs"_s, u"pub fn helper_b() {}\n"_s},
        {u"src/x/util.rs"_s, u"pub fn helper_x() {}\n"_s},
        {u"src/y/util.rs"_s, u"pub fn helper_y() {}\n"_s},
        {u"src/main.rs"_s, u"fn main() {}\n"_s},
        {u"docs/guide.md"_s, QString(guide + u"Then `util.rs`, as another file has that name.\n"_s)},
    };
    Sources after = with(before, u"src/a.rs"_s, QString());
    after = with(after, u"src/b.rs"_s, QString());
    after = with(after, u"src/x/util.rs"_s, QString());
    after = with(after, u"src/c/b.rs"_s, u"pub fn helper_b() {}\n"_s);
    CHECK_EQ(findings(checked(before, after)), (QStringList{
                                                   u"docs/guide.md > src/a.rs > 1 - src/a.rs was deleted; this doc still names it (by name)"_s,
                                                   u"docs/guide.md > src/a.rs > 2 - src/a.rs was deleted; this doc still names it (by name)"_s,
                                                   u"docs/guide.md > src/a.rs > 3 - src/a.rs was deleted; this doc still names it (by name)"_s,
                                                   u"docs/guide.md > src/b.rs > 4 - src/b.rs was moved to src/c/b.rs; this doc still names its old place (by name)"_s,
                                               }));
}

TEST(a_doc_naming_what_is_still_defined_or_the_languages_own_is_left_alone)
{
    // `alpha` is still Python's; `size()` is also every container's; a QML
    // id is its own file's.
    const Sources before{
        {u"src/lib.rs"_s, u"pub fn alpha() -> i32 {\n    1\n}\n"_s},
        {u"tools/make.py"_s, u"def alpha():\n    return 1\n"_s},
        {u"src/box.cpp"_s, u"int Box::size() const\n{\n    return 1;\n}\n"_s},
        {u"ui/List.qml"_s, u"import QtQuick\n\nListView {\n    id: listView\n}\n"_s},
        {u"README.md"_s, u"Call `alpha()`, and `Box::size()`. The `listView`.\n"_s},
    };
    Sources after = with(before, u"src/lib.rs"_s, u"pub fn beta() -> i32 {\n    1\n}\n"_s);
    after = with(after, u"src/box.cpp"_s, u"int Box::count() const\n{\n    return 1;\n}\n"_s);
    after = with(after, u"ui/List.qml"_s, u"import QtQuick\n\nListView {\n    id: list\n}\n"_s);
    CHECK_EQ(findings(checked(before, after)), QStringList());
}
