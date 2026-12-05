// Tests of codemap.h, ported from Kognit's codemap.rs (docs/code-map.md):
// the same projects, the same expected answers.

#include "codemap.h"
#include "codemap_p.h"

#include "check.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace
{

// A check that `text` holds `part`, printing the text when it doesn't.
void checkHas(const char *file, int line, const QString &text, const QString &part, bool wanted = true)
{
    if (text.contains(part) != wanted) {
        Check::fail(file, line, (wanted ? u"missing: "_s : u"should not hold: "_s) + part + u"\n      in:\n"_s + text);
    }
}

#define CHECK_HAS(text, part) checkHas(__FILE__, __LINE__, (text), (part))
#define CHECK_LACKS(text, part) checkHas(__FILE__, __LINE__, (text), (part), false)

QStringList namesOf(const QList<CodeMap::Definition> &defs)
{
    QStringList names;
    for (const CodeMap::Definition &def : defs) {
        names.append(def.name);
    }
    return names;
}

// "rel name" for each, sorted.
QStringList placesOf(const QList<CodeMap::Definition> &defs)
{
    QStringList places;
    for (const CodeMap::Definition &def : defs) {
        places.append(def.rel + u' ' + def.name);
    }
    places.sort();
    return places;
}

const QString Lib = uR"rs(pub struct Tree {
    size: usize,
}

impl Tree {
    pub fn new() -> Self {
        Tree { size: 0 }
    }

    pub fn grow(&mut self) {
        self.size += helper(1);
    }
}

impl std::fmt::Display for Tree {
    fn fmt(&self, f: &mut std::fmt::Formatter) -> std::fmt::Result {
        write!(f, "tree")
    }
}

fn helper(n: usize) -> usize {
    n
}

fn forgotten() {}

// old_name() was renamed; forgotten() is mentioned only here.

#[cfg(test)]
mod tests {
    #[test]
    fn it_grows() {}
}
)rs"_s;

const QString Main = uR"rs(mod lib;
use lib::Tree;

fn main() {
    let mut tree = Tree::new();
    tree.grow();
    tree.grow();
    let f = shout; // passed, not called
    println!("{tree}");
}

fn shout() {}
)rs"_s;

CodeMap rustMap()
{
    return CodeMap::of({{u"src/lib.rs"_s, Lib}, {u"src/main.rs"_s, Main}});
}

}

TEST(definitions_are_found_with_how_they_are_reached)
{
    QStringList found;
    for (const CodeMap::Definition &def : rustMap().definitions()) {
        found.append(def.keyword + u' ' + def.name + (def.reachedBy.isEmpty() ? QString() : u" | "_s + def.reachedBy));
    }
    CHECK_EQ(found,
             QStringList({u"struct Tree"_s,
                          u"fn new"_s,
                          u"fn grow"_s,
                          u"fn fmt | a trait method, called through the trait"_s,
                          u"fn helper"_s,
                          u"fn forgotten"_s,
                          u"mod tests | a module"_s,
                          u"fn it_grows | a test, run by the test runner"_s,
                          u"mod lib | a module"_s,
                          u"fn main | the program's entry point"_s,
                          u"fn shout"_s}));
}

TEST(a_name_is_reported_with_its_callers_and_their_lines)
{
    const CodeMap map = rustMap();
    const QString grow = map.aboutName(u"grow"_s);
    CHECK_HAS(grow, u"fn grow (of Tree) is defined at src/lib.rs:10-12\n"_s);
    CHECK_HAS(grow, u"2 calls in 1 file:"_s);
    CHECK_HAS(grow, u"- src/main.rs: 2 (in main: 6, 7)"_s);
    // And the other way: what `grow` calls.
    CHECK_HAS(grow, u"It calls 1 function of the project's own:\n- helper (src/lib.rs:21): 1"_s);
    CHECK_HAS(map.aboutName(u"helper"_s), u"It calls none of the project's own"_s);
    // `Tree::new` picks the `new` that belongs to `Tree`.
    const QString made = map.aboutName(u"Tree::new"_s);
    CHECK_HAS(made, u"fn new (of Tree) is defined at src/lib.rs:6"_s);
    CHECK_HAS(made, u"- src/main.rs: 1 (in main: 5)"_s);
    const QString wrong = map.aboutName(u"Bush::new"_s);
    CHECK_HAS(wrong, u"No `new` belongs to `Bush`"_s);
    CHECK_HAS(wrong, u"belonging to: Tree"_s);
    // A type is counted by mentions, in its own file too (not its definition
    // line).
    const QString tree = map.aboutName(u"Tree"_s);
    CHECK_HAS(tree, u"struct Tree is defined at src/lib.rs:1"_s);
    CHECK_HAS(tree, u"src/main.rs: 2"_s);
    CHECK_HAS(tree, u"src/lib.rs: 3"_s);
    // A function only passed by name is not called, but is not lost.
    const QString shout = map.aboutName(u"shout"_s);
    CHECK_HAS(shout, u"Not called anywhere"_s);
    CHECK_HAS(shout, u"written without a call"_s);
    CHECK_HAS(shout, u"- src/main.rs: 8"_s);
    // A typo gets the near names.
    CHECK_HAS(map.aboutName(u"gro"_s), u"Names containing it: grow"_s);
    CHECK_HAS(map.aboutName(u"zzz"_s), u"No definition named"_s);
    // Not found, the caller's word on where else to look comes after; found,
    // it's left out.
    const QString elsewhere = u"The project has another worktree, ~/app-coop (branch coop): the worktree argument reads it."_s;
    CHECK_EQ(map.aboutName(u"zzz"_s, elsewhere), u"No definition named `zzz` was found in the project's code. "_s + elsewhere);
    CHECK(map.aboutName(u"Bush::new"_s, elsewhere).endsWith(u"belonging to: Tree. "_s + elsewhere));
    CHECK(!map.aboutName(u"grow"_s, elsewhere).contains(elsewhere));
    CHECK(!map.aboutName(u"zzz"_s).endsWith(u' '));
}

TEST(a_cmakelists_names_files_not_code)
{
    // `spare` is named in CMakeLists.txt only, as a target: no use of the
    // function. The file is read for the files it lists (blast_radius).
    const CodeMap map = CodeMap::of({
        {u"src/a.cpp"_s, u"void spare()\n{\n}\n\nint main()\n{\n    return 0;\n}\n"_s},
        {u"src/CMakeLists.txt"_s, u"add_executable(spare a.cpp gone.cpp)\n"_s},
    });
    CHECK_EQ(namesOf(map.possiblyUnused()), QStringList({u"spare"_s}));
    CHECK(map.files().contains(u"src/CMakeLists.txt"_s));
    QStringList listed;
    for (const CodeMap::Import &import : map.importsOf(u"src/CMakeLists.txt"_s)) {
        listed.append(QString(import.source + u" -> "_s + import.target));
    }
    CHECK_EQ(listed, (QStringList{u"a.cpp -> src/a.cpp"_s, u"gone.cpp -> "_s}));
    CHECK(CodeMap::reads(u"CMakeLists.txt"_s) && !CodeMap::reads(u"notes.txt"_s));
}

TEST(only_what_nothing_mentions_is_a_suspect)
{
    const CodeMap map = rustMap();
    // `forgotten` is named only in a comment. Not suspects: `shout` (passed
    // by name), `fmt` and the test (reached another way), `helper` (called).
    CHECK_EQ(namesOf(map.possiblyUnused()), QStringList({u"forgotten"_s}));
    const QString report = map.unusedReport(QString());
    CHECK_HAS(report, u"src/lib.rs\n- line 25: fn forgotten"_s);
    CHECK_HAS(report, u"suspects, not proof"_s);
    CHECK_HAS(map.unusedReport(u"src/main"_s), u"Nothing looks unused"_s);
}

TEST(a_file_shows_what_it_defines_and_which_files_it_is_tied_to)
{
    const CodeMap map = rustMap();
    const QString main = map.aboutFile(u"./src/main.rs"_s);
    CHECK_HAS(main, u"- lines 4-10: fn main (0 uses, the program's entry point)"_s);
    // main.rs uses Tree (twice), grow (twice) and new (once) from lib.rs.
    // `lib` itself is defined here, by `mod lib`.
    CHECK_HAS(main, u"Uses code from 1 file:\n- src/lib.rs: 5 uses"_s);
    CHECK_HAS(main, u"Used by: no other file."_s);
    const QString lib = map.aboutFile(u"src/lib.rs"_s);
    CHECK_HAS(lib, u"Used by 1 file:\n- src/main.rs: 5 uses"_s);
    CHECK_HAS(lib, u"- lines 21-23: fn helper (1 use)"_s);
    CHECK_HAS(map.aboutFile(u"nope.rs"_s), u"not among the files read"_s);
    const QString summary = map.summary();
    CHECK_HAS(summary, u"11 definitions in 2 code files"_s);
    CHECK_HAS(summary, u"Possibly unused: 1"_s);
}

TEST(classes_own_their_methods_in_the_c_like_languages_and_basic)
{
    const QString cart = uR"cs(namespace Shop
{
    public class Cart
    {
        public Cart(int size)
        {
        }

        public int Total()
        {
            return Helper(1);
        }

        [Fact]
        public void Checked() {
        }

        private static int Helper(int x) => x;
        private void Spare() {
        }
    }
}
)cs"_s;
    const QString user = u"class Till {\n    void Ring(Cart cart) {\n        cart.Total();\n    }\n}\n"_s;
    const QString form =
        u"Public Class Form1\n    Private Sub Save_Click(sender As Object) Handles Save.Click\n        Store(1)\n    End Sub\n    Private Sub Store(n As Integer)\n    End Sub\n    ' Unused(1) is only in this comment\n    Private Sub Unused(n As Integer)\n    End Sub\nEnd Class\n"_s;
    CodeMap map = CodeMap::of({{u"Cart.cs"_s, cart}, {u"Till.cs"_s, user}, {u"Form1.vb"_s, form}});
    const QString total = map.aboutName(u"Total"_s);
    CHECK_HAS(total, u"function Total (of Cart) is defined at Cart.cs:9"_s);
    CHECK_HAS(total, u"- Till.cs: 1 (in Ring: 3)"_s);
    CHECK_HAS(total, u"- Helper (Cart.cs:18): 1"_s);
    // Not suspects: the constructor, the annotated test, the event handler,
    // and what is called. Suspects: what nothing names, which in this small
    // sample includes two classes nothing makes.
    CHECK_EQ(namesOf(map.possiblyUnused()), QStringList({u"Spare"_s, u"Till"_s, u"Ring"_s, u"Form1"_s, u"Unused"_s}));
    // JavaScript: a method two spaces in belongs to its class and is found
    // through `this.` and `combat.`; a function in a written-out object and
    // one hung on `window` are found by any call.
    const QString js =
        u"class Combat {\n  start() {\n    this.tick();\n  }\n  tick() {\n  }\n  spare() {\n  }\n}\nconst api = {\n  load() {\n  },\n};\nwindow.boot = () => {\n};\n"_s;
    const QString page = u"<body onload=\"boot()\"><script>api.load(); new Combat().start();</script></body>\n"_s;
    map = CodeMap::of({{u"js/combat.js"_s, js}, {u"index.html"_s, page}});
    const QString tick = map.aboutName(u"tick"_s);
    CHECK_HAS(tick, u"function tick (of Combat)"_s);
    CHECK_HAS(tick, u"- js/combat.js: 1 (in start: 3)"_s);
    CHECK_EQ(namesOf(map.possiblyUnused()), QStringList({u"spare"_s}));
    // A method is found through a variable named after its class
    // (`combat.start()`, in a file that never writes `Combat`), and a
    // function given to `on…` is the browser's to call.
    const QString user2 = u"function go(combat) {\n  combat.start();\n  reader.onload = () => {\n  };\n}\n"_s;
    map = CodeMap::of({{u"js/combat.js"_s, js}, {u"js/user.js"_s, user2}, {u"index.html"_s, u"<script>go()</script>"_s}});
    CHECK_HAS(map.aboutName(u"start"_s), u"- js/user.js: 1 (in go: 2)"_s);
    CHECK_HAS(map.aboutName(u"onload"_s), u"an event handler, called by the browser"_s);
    CHECK(CodeMapText::isMinified(u"libs/three.min.js"_s, u"x"_s));
    CHECK(CodeMapText::isMinified(u"libs/big.js"_s, QString(6000, u'a')));
    CHECK(!CodeMapText::isMinified(u"src/app.js"_s, u"function a() {}\n"_s));
    // A designer's file and the class it is half of are not suspects; a
    // handler that lost its `Handles` clause is.
    const QString designer = u"Partial Class Form2\n    Private Sub InitializeComponent()\n    End Sub\nEnd Class\n"_s;
    const QString code =
        u"Public Class Form2\n    Private Sub Ok_Click(sender As Object) Handles Ok.Click\n    End Sub\n    Private Sub Gone_Click(sender As Object)\n    End Sub\nEnd Class\n"_s;
    map = CodeMap::of({{u"Form2.Designer.vb"_s, designer}, {u"Form2.vb"_s, code}});
    CHECK_EQ(namesOf(map.possiblyUnused()), QStringList({u"Gone_Click"_s}));
    // An annotation only shields code a framework would call by it.
    CHECK(CodeMapText::callsByAnnotation(u"@Test"));
    CHECK(CodeMapText::callsByAnnotation(u"[HttpGet(\"/x\")]"));
    CHECK(CodeMapText::callsByAnnotation(u"@app.route(\"/\")"));
    CHECK(!CodeMapText::callsByAnnotation(u"@Composable"));
    CHECK(!CodeMapText::callsByAnnotation(u"@functools.lru_cache(maxsize=8)"));
    CHECK(!CodeMapText::callsByAnnotation(u"#[derive(Debug)]"));
    // A Kotlin composable nothing calls is a suspect; a class named in the
    // Android manifest is not.
    const QString kt = u"@Composable\nfun Shown() {\n}\n@Composable\nfun Orphan() {\n}\nclass Screener\nfun use() {\n    Shown()\n}\n"_s;
    const QString manifest = u"<service android:name=\".Screener\" />\n<activity android:onClick=\"use\" />\n"_s;
    map = CodeMap::of({{u"App.kt"_s, kt}, {u"AndroidManifest.xml"_s, manifest}});
    CHECK_EQ(namesOf(map.possiblyUnused()), QStringList({u"Orphan"_s}));
}

TEST(names_a_framework_or_test_runner_calls_are_not_suspects)
{
    const QString views =
        u"from django.views.generic import ListView\n\nclass Shop(ListView):\n    def get_queryset(self):\n        return []\n\n    def tidy(self):\n        pass\n\n    class Meta:\n        ordering = []\n"_s;
    const QString tests = u"import unittest\n\nclass TestShop(unittest.TestCase):\n    def setUp(self):\n        pass\n\n    def test_open(self):\n        pass\n"_s;
    const QString unity = u"using UnityEngine;\n\npublic class Player : MonoBehaviour\n{\n    void Update()\n    {\n    }\n\n    void Jump()\n    {\n    }\n}\n"_s;
    const QString bench = u"package sort\n\nfunc BenchmarkSort(b *testing.B) {\n}\n\nfunc helper() {\n}\n"_s;
    const CodeMap map = CodeMap::of({{u"shop/views.py"_s, views}, {u"shop/test_shop.py"_s, tests}, {u"Assets/Player.cs"_s, unity}, {u"sort/sort_test.go"_s, bench}});
    // Only the project's own unused names; `Shop` and `Player` are classes
    // nothing names, as before.
    CHECK_EQ(namesOf(map.possiblyUnused()), QStringList({u"Shop"_s, u"tidy"_s, u"Player"_s, u"Jump"_s, u"helper"_s}));
}

TEST(scenes_count_as_mentions_and_engine_callbacks_are_not_suspects)
{
    const QString gd =
        u"extends Node\n\nfunc _ready():\n\tpass\n\nfunc _on_button_pressed():\n\tpass\n\nfunc used_by_scene():\n\tpass\n\nfunc orphan():\n\tpass # orphan() again, in a comment\n"_s;
    const QString scene = u"[connection signal=\"pressed\" from=\"Button\" to=\".\" method=\"used_by_scene\"]\n"_s;
    CodeMap map = CodeMap::of({{u"ui/menu.gd"_s, gd}, {u"ui/menu.tscn"_s, scene}});
    // The scene's method and `_` names are reached.
    CHECK_EQ(namesOf(map.possiblyUnused()), QStringList({u"orphan"_s}));
    // A script's functions are looked for where the script is named: by its
    // class_name, or its file name as a word.
    const QString ledger = u"class_name Ledger\n\nfunc size():\n\treturn 1\n"_s;
    const QString user = u"var ledger = Ledger.new()\nfunc _ready():\n\tprint(ledger.size())\n"_s;
    const QString other = u"func _ready():\n\tprint([1, 2].size())\n"_s;
    map = CodeMap::of({{u"core/ledger.gd"_s, ledger}, {u"ui/user.gd"_s, user}, {u"ui/other.gd"_s, other}});
    const QString size = map.aboutName(u"size"_s);
    CHECK_HAS(size, u"1 call in 1 file:"_s);
    CHECK_HAS(size, u"- ui/user.gd: 1 (in _ready: 3)"_s);
    // Two things with one name: a use is found whichever it is of, and each
    // file's list says the name is shared.
    const QString a = u"struct A;\nimpl A {\n    fn run(&self) {}\n}\n"_s;
    const QString b = u"struct B;\nimpl B {\n    fn run(&self) {}\n}\nfn go(b: B) {\n    b.run();\n}\n"_s;
    map = CodeMap::of({{u"a.rs"_s, a}, {u"b.rs"_s, b}});
    const QString run = map.aboutName(u"run"_s);
    CHECK_HAS(run, u"2 definitions share this name"_s);
    CHECK_HAS(run, u"- b.rs: 1 (in go: 6)"_s);
    CHECK_HAS(run, u"Ask for `Owner::run` to look at one"_s);
    const QString ofB = map.aboutName(u"B.run"_s);
    CHECK_HAS(ofB, u"fn run (of B) is defined at b.rs:3"_s);
    CHECK_LACKS(ofB, u"a.rs"_s);
    CHECK_HAS(map.aboutFile(u"a.rs"_s), u"fn run (0 uses of this name, shared with 1 other definition)"_s);
    CHECK_EQ(CodeMapText::pascalCase(u"area_map"_s), u"AreaMap"_s);
    CHECK_EQ(CodeMapText::implType(u"<T: Debug> Tree<T>"), u"Tree"_s);
    CHECK_EQ(CodeMapText::implType(u"fmt::Display for sim::Tree"), u"Tree"_s);
    // Comments are told from code, addresses and attributes.
    CHECK_EQ(CodeMapText::withoutComment(u"a // b", u"//"_s), u"a "_s);
    CHECK_EQ(CodeMapText::withoutComment(u"see https://x.y/z", u"//"_s), u"see https://x.y/z"_s);
    CHECK_EQ(CodeMapText::withoutComment(u"#[test] # no", u"#"_s), u"#[test] "_s);
    CHECK_EQ(CodeMapText::withoutComment(u"x = \"#fff\"", u"#"_s), u"x = \"#fff\""_s);
}

namespace
{

// A small project of JavaScript modules: a store, an app that imports from
// it, a folder whose index.js hands a class on, a page nothing imports, an
// old-style script, and a vendored library.
CodeMap modules()
{
    const QString store = uR"js(export let state = { n: 0 };
export function saveState() {}
export function clearAll() {}
export const byId = (list, id) => list.find((x) => x.id === id);
function hidden() {}
function helper() { return 1; }
export function total() { return helper() + state.n; }
export function leftBehind() {}
export default function boot() {}
)js"_s;
    const QString app = uR"js(import boot, { state, saveState as save, byId, leftBehind } from './store.js';
import * as covers from './covers.js';
import { Button } from './ui';
import './setup.js';
import { html } from 'lit';

function hidden() { return 2; }
function start() {
  const inner = () => {
    save();
  };
  inner();
  save();
  hidden();
  covers.fetchCover(byId(state.list, 1));
  document.addEventListener('click', onClick);
  new Button();
  boot();
}
function onClick() {}
start();
)js"_s;
    const QString covers = u"export function fetchCover(x) { return x; }\nexport function unusedCover() {}\n"_s;
    const QString button = u"export default class Button {}\nexport function size() {}\n"_s;
    const QString index = u"export { default as Button } from './button.js';\n"_s;
    const QString page = u"import { total } from './store.js';\nexport function render() { return total(); }\n"_s;
    // No imports: it cannot reach the store's `saveState`.
    const QString other = u"function old() { saveState(); clearAll(); }\nold();\n"_s;
    return CodeMap::of({
        {u"js/store.js"_s, store},
        {u"js/app.js"_s, app},
        {u"js/covers.js"_s, covers},
        {u"js/ui/button.js"_s, button},
        {u"js/ui/index.js"_s, index},
        {u"js/setup.js"_s, u"console.log('ready');\n"_s},
        {u"js/page.js"_s, page},
        {u"js/other.js"_s, other},
        {u"vendor/lib/tool.js"_s, u"export function vendored() {}\n"_s},
        {u"index.html"_s, u"<script type=\"module\" src=\"js/app.js\"></script>\n"_s},
    });
}

}

TEST(between_javascript_modules_a_use_needs_an_import)
{
    const CodeMap map = modules();
    // Called under the name the import gave it, and not credited with the
    // old-style script's call of some other `saveState`.
    const QString save = map.aboutName(u"saveState"_s);
    CHECK_HAS(save, u"2 calls in 1 file:"_s);
    CHECK_HAS(save, u"- js/app.js: 2 (in inner: 10; in start: 13)"_s);
    CHECK_LACKS(save, u"other.js"_s);
    // An exported variable is mapped: here and where it is imported.
    const QString state = map.aboutName(u"state"_s);
    CHECK_HAS(state, u"let state is defined at js/store.js:1"_s);
    CHECK_HAS(state, u"2 uses in 2 files:"_s);
    // An arrow function's own line is not a call of it.
    CHECK_HAS(map.aboutName(u"byId"_s), u"1 call in 1 file:"_s);
    // Through a name for the whole file, through the default export, and
    // through a folder's index.js that only hands it on.
    CHECK_HAS(map.aboutName(u"fetchCover"_s), u"- js/app.js: 1 (in start: 15)"_s);
    CHECK_HAS(map.aboutName(u"boot"_s), u"- js/app.js: 1 (in start: 18)"_s);
    const QString button = map.aboutName(u"Button"_s);
    CHECK_HAS(button, u"class Button is defined at js/ui/button.js:1"_s);
    CHECK_HAS(button, u"- js/app.js: 1 (in start: 17)"_s);
    // Two files each have a `hidden` of their own.
    const QString hidden = map.aboutName(u"hidden"_s);
    CHECK_HAS(hidden, u"- js/app.js: 1 (in start: 14)"_s);
    CHECK_LACKS(hidden, u"- js/store.js"_s);
    // Code at the left edge is in no function; a function handed over by
    // name is not called, and is not lost.
    CHECK_HAS(map.aboutName(u"start"_s), u"- js/app.js: 1 (outside any function: 21)"_s);
    // A function inside another is called in its own file.
    CHECK_HAS(map.aboutName(u"inner"_s), u"- js/app.js: 1 (in start: 12)"_s);
    const QString click = map.aboutName(u"onClick"_s);
    CHECK_HAS(click, u"Not called anywhere"_s);
    CHECK_HAS(click, u"- js/app.js: 16"_s);
}

TEST(what_no_module_imports_and_uses_is_a_suspect)
{
    const CodeMap map = modules();
    CHECK_EQ(placesOf(map.possiblyUnused()),
             QStringList({// Exported, and no file takes it (the old-style
                          // script's `clearAll()` is not this one).
                          u"js/covers.js unusedCover"_s,
                          u"js/store.js clearAll"_s,
                          // Not exported, and its own file does not call it
                          // (the app's `hidden()` is the app's own).
                          u"js/store.js hidden"_s,
                          // Imported by the app, which never uses it.
                          u"js/store.js leftBehind"_s,
                          u"js/ui/button.js size"_s}));
    // What a file nothing imports exports is for whoever loads it.
    CHECK_HAS(map.aboutName(u"render"_s), u"an entry point"_s);
    // Vendored code is mapped, and kept out of the lists.
    const QString summary = map.summary();
    CHECK_HAS(summary, u"and 1 more in 1 file of third-party code (vendor/)"_s);
    CHECK_LACKS(summary, u"vendored"_s);
    CHECK_HAS(map.aboutName(u"vendored"_s), u"third-party code"_s);
}

TEST(a_module_leans_on_the_files_it_imports_from)
{
    const CodeMap map = modules();
    const QString app = map.aboutFile(u"js/app.js"_s);
    CHECK_HAS(app, u"Uses code from 5 files:"_s);
    CHECK_HAS(app, u"- js/store.js: 5 uses (imports byId, default, leftBehind, saveState, state)"_s);
    CHECK_HAS(app, u"- js/covers.js: 1 use (imports everything)"_s);
    // The class comes from button.js, by way of the folder's index.
    CHECK_HAS(app, u"- js/ui/button.js: 1 use\n"_s);
    CHECK_HAS(app, u"- js/ui/index.js: imports Button\n"_s);
    CHECK_HAS(app, u"- js/setup.js: imported for what it does when loaded"_s);
    CHECK_HAS(app, u"Also imports from outside the files read (packages): lit."_s);
    CHECK_HAS(app, u"function onClick (0 calls, but named 1 time)"_s);
    const QString store = map.aboutFile(u"js/store.js"_s);
    CHECK_HAS(store, u"Used by 2 files:"_s);
    CHECK_HAS(store, u"- js/page.js: 1 use (imports total)"_s);
    CHECK_LACKS(store, u"other.js"_s);
}

TEST(the_kept_map_is_handed_out_until_a_file_changes)
{
    QTemporaryDir dir;
    CHECK(dir.isValid());
    const auto write = [&](const QString &text) {
        QFile file(dir.filePath(u"a.rs"_s));
        CHECK(file.open(QIODevice::WriteOnly | QIODevice::Truncate));
        file.write(text.toUtf8());
    };
    write(u"fn one() {}\n"_s);
    const std::shared_ptr<const CodeMap> first = CodeMap::shared(dir.path());
    CHECK_EQ(first->definitions().size(), 1);
    // Nothing changed: the very same map.
    CHECK(first == CodeMap::shared(dir.path()));
    // A file grew: a new map, which is then the kept one.
    write(u"fn one() {}\nfn two() {}\n"_s);
    const std::shared_ptr<const CodeMap> second = CodeMap::shared(dir.path());
    CHECK_EQ(second->definitions().size(), 2);
    CHECK(second == CodeMap::shared(dir.path()));
}

TEST(a_line_is_in_the_function_whose_indentation_holds_it)
{
    const QString rust = uR"rs(fn outer() {
    fn inner() {
        helper();
    }
    helper();
}

fn make<T: Default>() -> T {
    T::default()
}

static READY: bool = helper();

fn helper() -> bool {
    let _n: u8 = make::<u8>();
    true
}
)rs"_s;
    const CodeMap map = CodeMap::of({{u"src/lib.rs"_s, rust}});
    CHECK_HAS(map.aboutName(u"helper"_s), u"- src/lib.rs: 3 (in inner: 3; in outer: 5; outside any function: 12)"_s);
    // A function with type parameters: its own line is not a call, and the
    // call that writes the type out is.
    CHECK_HAS(map.aboutName(u"make"_s), u"- src/lib.rs: 1 (in helper: 15)"_s);
}

namespace
{

// CommonJS, Python and Vue, side by side.
CodeMap mixed()
{
    return CodeMap::of({
        {u"lib/store.js"_s, u"function load() {}\nfunction save() {}\nfunction unusedCjs() {}\nmodule.exports = { load, save, unusedCjs };\n"_s},
        {u"server.js"_s, u"const store = require('./lib/store');\nconst { save } = require('./lib/store');\nstore.load();\nsave();\n"_s},
        // An old-style script: it requires nothing, so its call is of some
        // other `unusedCjs`.
        {u"old.js"_s, u"function old() { unusedCjs(); }\nold();\n"_s},
        {u"app/__init__.py"_s, QString()},
        {u"app/models.py"_s, u"class Note:\n    pass\n\n\ndef orphan():\n    pass\n"_s},
        {u"app/views.py"_s, u"from .models import Note\n\n\ndef show():\n    return Note()\n"_s},
        {u"main.py"_s, u"from app import views\n\nviews.show()\n"_s},
        {u"tests/test_views.py"_s, u"from app.views import show\n"_s},
        {u"scripts/dead.py"_s, u"import os\n"_s},
        {u"lib/fmt.js"_s, u"export function fmt(x) { return x; }\nexport function nobody() {}\n"_s},
        {u"components/Card.vue"_s, u"<template>\n  <p>{{ fmt(item) }}</p>\n</template>\n<script setup>\nimport { fmt } from '../lib/fmt.js'\n</script>\n"_s},
        // Nuxt brings `useAuto` in unasked: no import, and still a use.
        {u"pages/index.vue"_s, u"<template><Card :x=\"useAuto()\" /></template>\n"_s},
        {u"lib/auto.js"_s, u"export function useAuto() {}\n"_s},
    });
}

}

TEST(commonjs_python_and_components_tie_files_by_their_imports)
{
    const CodeMap map = mixed();
    // `require` and `module.exports` follow the import rule.
    CHECK_HAS(map.aboutName(u"load"_s), u"- server.js: 1"_s);
    CHECK_HAS(map.aboutFile(u"server.js"_s), u"- lib/store.js: 2 uses (imports default, everything, save)"_s);
    CHECK_EQ(placesOf(map.possiblyUnused()), QStringList({u"app/models.py orphan"_s, u"lib/fmt.js nobody"_s, u"lib/store.js unusedCjs"_s}));
    // Python: `from .models import Note`, and the module `views` of the
    // package `app`. A guess that led nowhere is not a package. (In Python
    // the import line itself counts: see Imports::scanPython.)
    const QString views = map.aboutFile(u"app/views.py"_s);
    CHECK_HAS(views, u"- app/models.py: 2 uses (imports Note)"_s);
    CHECK_HAS(views, u"- main.py: 1 use"_s);
    CHECK_LACKS(views, u"packages"_s);
    CHECK_HAS(map.aboutFile(u"scripts/dead.py"_s), u"(packages): os."_s);
    // A component's import ties it to the file it names.
    CHECK_HAS(map.aboutFile(u"components/Card.vue"_s), u"- lib/fmt.js: 1 use (imports fmt)"_s);
}

TEST(files_nothing_imports_are_listed)
{
    const CodeMap map = mixed();
    // Not the old-style script, the package's __init__.py, or a test.
    CHECK_EQ(map.notImported(),
             QStringList({u"server.js"_s, u"main.py"_s, u"scripts/dead.py"_s, u"components/Card.vue"_s, u"pages/index.vue"_s, u"lib/auto.js"_s}));
    const QString report = map.unusedReport(QString());
    CHECK_HAS(report, u"Files nothing here imports (6)"_s);
    CHECK_HAS(report, u"- scripts/dead.py\n"_s);
    CHECK_HAS(map.unusedReport(u"scripts"_s), u"Files nothing here imports (1)"_s);
    // A project with no ties of that kind has no such list.
    const CodeMap loose = CodeMap::of({{u"a.py"_s, u"def a():\n    b()\n"_s}, {u"b.py"_s, u"def b():\n    a()\n"_s}});
    CHECK(loose.notImported().isEmpty());
}

TEST(a_function_given_to_module_exports_is_reached_by_require)
{
    const CodeMap map = CodeMap::of({
        {u"utils/ping.js"_s, u"module.exports = async (opts) => {\n  return opts;\n};\n"_s},
        {u"utils/flags.js"_s, u"const relax = (c) => ({ ...c });\nmodule.exports.relax = relax;\n"_s},
        {u"cmd.js"_s, u"const ping = require('./utils/ping');\nconst { relax } = require('./utils/flags');\nconst all = { ...relax(1) };\nping(all);\n"_s},
    });
    CHECK_HAS(map.aboutFile(u"utils/ping.js"_s), u"function exports (1 use)"_s);
    // A spread, `...relax(1)`, is a call of `relax`, not a method.
    CHECK_HAS(map.aboutName(u"relax"_s), u"- cmd.js: 1"_s);
    CHECK(map.possiblyUnused().isEmpty());
}

// Not in Kognit: QML files are types, their ids are their own, and a
// script they import is reached through the name they give it.
CodeMap qmlProject()
{
    return CodeMap::of({
        {u"ui/Row.qml"_s, uR"qml(import QtQuick
import "utils.js" as Utils

Item {
    id: row
    property int index
    property string text
    property int unusedThing
    signal reported(string what)
    function placeRows() {
        row.index = 1
    }
    function onShowRequested() {}
    Text {
        id: label
        text: Utils.shout(row.text)
    }
    Component.onCompleted: row.placeRows()
}
)qml"_s},
        {u"ui/View.qml"_s, uR"qml(import QtQuick

ListView {
    id: view
    delegate: Row {
        index: 2
        onReported: console.log(what)
        onTextChanged: view.forceLayout()
    }
}
)qml"_s},
        {u"ui/Other.qml"_s, uR"qml(import QtQuick

Item {
    id: other
    property int index: 3
    Text { id: label; text: other.index }
}
)qml"_s},
        {u"ui/utils.js"_s, u".pragma library\nfunction shout(text) {\n    return text.toUpperCase()\n}\nfunction whisper(text) {\n    return text\n}\n"_s},
        {u"ConfigGeneral.qml"_s, u"import QtQuick\n\nItem {\n    property string cfg_agentCommand\n}\n"_s},
    });
}

TEST(a_qml_file_is_a_type_that_owns_what_it_defines)
{
    const CodeMap map = qmlProject();
    const QString row = map.aboutName(u"Row"_s);
    CHECK_HAS(row, u"type Row is defined at ui/Row.qml:4"_s);
    CHECK_HAS(row, u"- ui/View.qml: 1 (outside any function: 5)"_s);
    // Called through its object, `row.placeRows()`, as QML does.
    const QString placeRows = map.aboutName(u"placeRows"_s);
    CHECK_HAS(placeRows, u"function placeRows (of Row) is defined at ui/Row.qml:10"_s);
    CHECK_HAS(placeRows, u"- ui/Row.qml: 1 (outside any function: 18)"_s);
    // A script imported as `Utils` is called as `Utils.shout(…)`.
    const QString shout = map.aboutName(u"shout"_s);
    CHECK_HAS(shout, u"function shout (of Utils) is defined at ui/utils.js:2"_s);
    CHECK_HAS(shout, u"- ui/Row.qml: 1 (outside any function: 16)"_s);
    const QString file = map.aboutFile(u"ui/Row.qml"_s);
    CHECK_HAS(file, u"Uses code from 1 file:\n- ui/utils.js: 1 use"_s);
    CHECK_HAS(file, u"Used by 1 file:\n- ui/View.qml: 3 uses"_s);
}

TEST(qml_handlers_are_uses_and_ids_stay_in_their_file)
{
    const CodeMap map = qmlProject();
    // `onReported:` handles the signal `reported`; `onTextChanged:` watches
    // the property `text`.
    CHECK_HAS(map.aboutName(u"reported"_s), u"- ui/View.qml: 1 (outside any function: 7)"_s);
    CHECK_HAS(map.aboutName(u"text"_s), u"- ui/View.qml: 1 (outside any function: 8)"_s);
    // Row's `label` is a suspect though Other.qml has a `label` of its own;
    // a handler written as a function and a setting the dialog fills are not.
    CHECK_EQ(placesOf(map.possiblyUnused()),
             QStringList({u"ConfigGeneral.qml ConfigGeneral"_s, u"ui/Other.qml Other"_s, u"ui/Row.qml label"_s, u"ui/Row.qml unusedThing"_s,
                          u"ui/View.qml View"_s, u"ui/utils.js whisper"_s}));
    CHECK_HAS(map.aboutFile(u"ui/Row.qml"_s), u"function onShowRequested (0 uses, a signal handler, called by Qt)"_s);
    const QList<CodeMap::Definition> defs = map.definitions();
    const auto setting = std::find_if(defs.cbegin(), defs.cend(), [](const CodeMap::Definition &def) {
        return def.name == u"cfg_agentCommand"_s;
    });
    CHECK(setting != defs.cend() && setting->reachedBy == u"a setting, filled in by the settings dialog"_s);
    // An id is busy in its own file only, so the overview leaves it out.
    CHECK_LACKS(map.summary(), u"id row"_s);
}

TEST(a_destructor_is_reached_when_one_goes_away)
{
    const CodeMap map = CodeMap::of({{u"tree.cpp"_s, u"Tree::~Tree()\n{\n}\n"_s}});
    CHECK_EQ(namesOf(map.definitions()), QStringList({u"~Tree"_s}));
    CHECK(map.possiblyUnused().isEmpty());
}

// Not in Kognit: a use counts only in a language that can reach the
// definition (from a Godot project's check: a JavaScript `get` had every GDScript and
// Python `.get()`).
TEST(uses_count_only_between_languages_that_work_together)
{
    const CodeMap map = CodeMap::of({
        {u"tools/hook.js"_s, u"function get(key) {\n    return key\n}\nget(1)\n"_s},
        {u"src/state.gd"_s, u"func load():\n\tvar d = {}\n\treturn d.get(\"a\")\n"_s},
        {u"tools/fetch.py"_s, u"def fetch(d):\n    return d.get(\"a\")\n"_s},
        {u"web/index.html"_s, u"<button onclick=\"get(2)\">Get</button>\n"_s},
        {u"src/backend.cpp"_s, u"int Backend::count()\n{\n    return 1;\n}\n"_s},
        {u"ui/Main.qml"_s, u"import QtQuick\n\nText {\n    text: backend.count()\n}\n"_s},
    });
    const QString get = map.aboutName(u"get"_s);
    CHECK_HAS(get, u"2 calls in 2 files:"_s);
    CHECK_HAS(get, u"- web/index.html: 1"_s);
    CHECK_LACKS(get, u"state.gd"_s);
    CHECK_LACKS(get, u"fetch.py"_s);
    CHECK_HAS(map.aboutFile(u"src/state.gd"_s), u"Uses code from: no other file."_s);
    // QML calls its C++ backend.
    CHECK_HAS(map.aboutName(u"count"_s), u"- ui/Main.qml: 1"_s);
}

TEST(python_scripts_run_by_themselves_are_not_files_nothing_imports)
{
    const CodeMap map = CodeMap::of({
        {u"app/core.py"_s, u"def work():\n    pass\n"_s},
        {u"app/cli.py"_s, u"from app.core import work\n\nif __name__ == '__main__':\n    work()\n"_s},
        {u"tools/build.py"_s, u"#!/usr/bin/env python3\nfrom app.core import work\nwork()\n"_s},
        {u"tools/old.py"_s, u"from app.core import work\nwork()\n"_s},
    });
    CHECK_EQ(map.notImported(), QStringList({u"tools/old.py"_s}));
}

TEST(a_python_method_of_a_class_built_on_an_outside_one_may_be_an_override)
{
    const CodeMap map = CodeMap::of({
        {u"tools/smoke.py"_s,
         u"import http.server\n\nclass Base:\n    pass\n\nclass Quiet(http.server.SimpleHTTPRequestHandler, Base, metaclass=type):\n    def log_message(self, *args):\n        pass\n\nclass Own(Base):\n    def tidy(self):\n        pass\n\nQuiet()\nOwn()\n"_s},
    });
    const QString report = map.unusedReport(QString());
    CHECK_HAS(report, u"- line 7: def log_message (may override a method of SimpleHTTPRequestHandler, which isn't defined here)\n"_s);
    CHECK_HAS(report, u"- line 11: def tidy\n"_s);
}

// Not in Kognit, from DroidACP's check of the map on its Kotlin app.
TEST(a_method_called_where_its_type_is_never_written_is_a_maybe)
{
    const CodeMap map = CodeMap::of({
        {u"core/AgentController.kt"_s, u"class AgentController {\n    fun sendPrompt(text: String) {\n    }\n\n    fun cancelTurn() {\n    }\n}\n"_s},
        {u"app/DroidAcpApp.kt"_s, u"class DroidAcpApp {\n    val controller = AgentController()\n    fun start() {\n        controller.sendPrompt(\"hi\")\n    }\n}\n"_s},
        {u"app/MainActivity.kt"_s, u"class MainActivity {\n    fun onSend() {\n        app.controller.sendPrompt(text)\n        app.controller.cancelTurn()\n    }\n}\n"_s},
    });
    const QString send = map.aboutName(u"sendPrompt"_s);
    CHECK_HAS(send, u"1 call in 1 file:\n- app/DroidAcpApp.kt: 1 (in start: 4)\n"_s);
    CHECK_HAS(send, u"Maybe also 1 call in 1 file that never names AgentController (the type may be inferred"_s);
    CHECK_HAS(send, u"- app/MainActivity.kt: 1 (in onSend: 3)\n"_s);
    // Never "not called" while a call is written.
    const QString cancel = map.aboutName(u"cancelTurn"_s);
    CHECK_LACKS(cancel, u"anywhere"_s);
    CHECK_HAS(cancel, u"Not called in any file that names its type.\nMaybe 1 call in 1 file"_s);
}

TEST(a_function_handed_on_by_name_is_used)
{
    const CodeMap map = CodeMap::of({
        {u"Folders.kt"_s, u"fun shortFolder(path: String): String {\n    return path\n}\n"_s},
        {u"Chat.kt"_s, u"fun show(p: String?) {\n    p?.let(::shortFolder)\n}\n"_s},
        {u"src/tree.cpp"_s, u"void Tree::grown()\n{\n}\n"_s},
        {u"src/view.cpp"_s, u"void View::watch(Tree *tree)\n{\n    connect(tree, &Tree::grown, this, &View::update);\n}\n"_s},
    });
    CHECK_HAS(map.aboutName(u"shortFolder"_s), u"- Chat.kt: 1 (in show: 2)"_s);
    CHECK_HAS(map.aboutName(u"grown"_s), u"- src/view.cpp: 1 (in watch: 3)"_s);
}

TEST(test_classes_and_functions_inside_functions)
{
    const CodeMap map = CodeMap::of({
        {u"core/src/test/kotlin/io/x/AfterRebootTest.kt"_s, u"class AfterRebootTest {\n    @Test\n    fun comesBack() {\n    }\n}\n"_s},
        {u"tools/preview.py"_s,
         u"def sheet():\n    def put(x):\n        return x\n\n    put(1)\n    render()\n\n\ndef render():\n    pass\n\n\nsheet()\n"_s},
        {u"app/Json.kt"_s, u"fun build() {\n    put(\"key\", 1)\n}\n"_s},
    });
    // Not the test class, nor a function only its own function sees.
    CHECK_EQ(namesOf(map.possiblyUnused()), QStringList({u"build"_s}));
    const QString put = map.aboutName(u"put"_s);
    CHECK_HAS(put, u"1 call in 1 file:\n- tools/preview.py: 1 (in sheet: 5)\n"_s);
    // Its body ends with its indentation: the rest of `sheet` is not its.
    CHECK_HAS(put, u"It calls none of the project's own functions."_s);
    CHECK_LACKS(map.summary(), u"def put"_s);
}

TEST(a_method_named_like_the_languages_own_says_so)
{
    const CodeMap map = CodeMap::of({
        {u"core/ledger.gd"_s, u"class_name Ledger\n\nfunc size():\n\treturn 1\n\nfunc stock():\n\treturn 2\n"_s},
        {u"ui/user.gd"_s, u"extends Node\nvar ledger = Ledger.new()\nfunc _ready():\n\tprint(ledger.size(), [1].size(), ledger.stock(), ledger.stock())\n"_s},
    });
    CHECK_HAS(map.aboutName(u"size"_s), u"Its name is also a method of the language's own types (Array.size, Dictionary.size"_s);
    CHECK_LACKS(map.aboutName(u"stock"_s), u"language's own"_s);
    // Left out of the overview, which would rank it by others' calls.
    CHECK_LACKS(map.summary(), u"func size"_s);
    CHECK_HAS(map.summary(), u"func stock"_s);
    // `_ready` is a Node's callback, from the list of Godot's.
    CHECK(map.possiblyUnused().isEmpty());
}

// From a Godot project. A GDScript variable is read, never called (a Callable held
// in one is called with `.call()`), so `map(…)` is Array's. A file whose
// header says a tool wrote it is generated, but not the tool that writes
// that header further down. An exported variable is set by the scene; one
// the script fills in when ready is still a suspect.
TEST(gdscript_variables_are_read_not_called)
{
    const CodeMap map = CodeMap::of({
        {u"core/app_state.gd"_s,
         u"class_name AppState\nextends RefCounted\n\nvar map := {}\nvar seen := []\n@export var font: Font\n@onready var label = $Label\n"_s},
        {u"ui/view.gd"_s, u"extends Node\nvar gs := AppState.new()\nfunc _ready():\n\tprint(gs.map, [1].map(func(x): return x), gs.seen.map(str))\n"_s},
        {u"render/font_metrics.gd"_s,
         u"class_name FontMetrics\n\n## GENERATED by tools/make_metrics.gd from the font.\n## Do not edit: run the tool again.\n\nconst ASCENT := 1.02\n"_s},
        {u"tools/make_metrics.gd"_s,
         u"extends SceneTree\n\nfunc _init():\n\tvar lines = []\n\tlines.append(\"## GENERATED by this tool. Do not edit.\")\n\nfunc unused_helper():\n\tpass\n"_s},
    });
    // `gs.map` is a use; `[1].map(…)` and `gs.seen.map(str)` are Array's.
    CHECK_HAS(map.aboutName(u"map"_s), u"1 use in 1 file:\n- ui/view.gd: 1 (in _ready: 4)"_s);
    CHECK_HAS(map.aboutName(u"seen"_s), u"1 use in 1 file"_s);
    CHECK_HAS(map.aboutName(u"font"_s), u"(exported: the scene or the editor may set it)"_s);
    CHECK_HAS(map.aboutName(u"ASCENT"_s), u"(generated code)"_s);
    QStringList unused;
    for (const CodeMap::Definition &def : map.possiblyUnused()) {
        unused.append(def.name);
    }
    // `@export var font` above it is no annotation of `label`'s.
    CHECK_EQ(unused, (QStringList{u"label"_s, u"unused_helper"_s}));
}

// From a Godot project: a script the README tells you to run is run by hand, not
// imported. Not in Kognit.
TEST(a_script_named_in_the_readme_is_run_by_hand)
{
    const CodeMap map = CodeMap::of({
        {u"README.md"_s, u"# Art\n\nRun `python3 tools/live_cells.py --watch` to see the cells.\n"_s},
        {u"tools/live_cells.py"_s, u"import common\n\ncommon.go()\n"_s},
        {u"tools/stale.py"_s, u"import common\n\ncommon.go()\n"_s},
        {u"tools/common.py"_s, u"def go():\n    pass\n"_s},
    });
    CHECK_EQ(map.notImported(), QStringList{u"tools/stale.py"_s});
}

// A link inside the project may lead into another project (or round in a
// circle): the map stays inside its own folder. Not in Kognit.
TEST(links_out_of_the_project_are_not_followed)
{
    QTemporaryDir projects;
    CHECK(projects.isValid());
    const QDir dir(projects.path());
    CHECK(dir.mkpath(u"mine"_s) && dir.mkpath(u"theirs"_s));
    const auto write = [&](const QString &rel, const QString &text) {
        QFile file(dir.filePath(rel));
        CHECK(file.open(QIODevice::WriteOnly));
        file.write(text.toUtf8());
    };
    write(u"mine/a.rs"_s, u"fn mine() {}\n"_s);
    write(u"theirs/b.rs"_s, u"fn theirs() {}\n"_s);
    CHECK(QFile::link(dir.filePath(u"theirs"_s), dir.filePath(u"mine/theirs"_s)));
    CHECK(QFile::link(dir.filePath(u"theirs/b.rs"_s), dir.filePath(u"mine/b.rs"_s)));
    const CodeMap map = CodeMap::build(dir.filePath(u"mine"_s));
    QStringList names;
    for (const CodeMap::Definition &def : map.definitions()) {
        names.append(def.name);
    }
    CHECK_EQ(names, QStringList{u"mine"_s});
}

// From DroidACP's check. KDoc and block comments are prose; a call through
// a library's type (`Base64.decode`) is that type's, even where the
// project's own type is named; an extension property is only used after a
// `.`, and an import's path names packages. Not in Kognit.
TEST(comments_other_types_and_extension_properties)
{
    const CodeMap map = CodeMap::of({
        {u"core/Decoder.kt"_s,
         u"package com.x.core\n\nclass AndroidImageDecoder {\n    fun decode(bytes: ByteArray): Int = 1\n    fun wanted(): Boolean = true\n}\n\n"
         "val ChatState.activity: String get() = \"\"\n\nclass ChatState\n"_s},
        {u"core/Platform.kt"_s,
         u"package com.x.core\n\nimport androidx.activity.compose.setContent\n\n/**\n * The decoder (see [AndroidImageDecoder]) is wanted (\n * here.\n */\n"
         "fun platform(decoder: AndroidImageDecoder, state: ChatState, activity: String) {\n"
         "    Base64.decode(\"x\", 0) /* decode( */\n    val a = activity\n    println(state.activity)\n}\n"_s},
    });
    // `Base64.decode` is Base64's, and `wanted (` sits in a KDoc comment.
    CHECK_HAS(map.aboutName(u"decode"_s), u"Not called anywhere"_s);
    CHECK_HAS(map.aboutName(u"wanted"_s), u"Not called anywhere"_s);
    // Only `state.activity`: not the parameter, nor the import's package.
    CHECK_HAS(map.aboutName(u"activity"_s), u"1 use in 1 file:\n- core/Platform.kt: 1 (in platform: 12)"_s);
    QStringList unused;
    for (const CodeMap::Definition &def : map.possiblyUnused()) {
        unused.append(def.name);
    }
    CHECK_EQ(unused, (QStringList{u"decode"_s, u"wanted"_s, u"platform"_s}));
}

// `"//"` in a string starts no comment (Kognit cut the line there, and lost
// the call after it), while a real `//` comment after it still does.
TEST(slashes_in_a_string_are_no_comment)
{
    const CodeMap map = CodeMap::of({
        {u"a.cpp"_s,
         u"QString clean(const QString &t)\n{\n    return t;\n}\n\nQString tidy(const QString &t)\n{\n    return t;\n}\n\n"
         "QString pick(const QString &marker, const QString &t)\n{\n    return marker == u\"//\"_s ? clean(t) : t; // not tidy(t)\n}\n"_s},
        {u"b.cpp"_s, u"void use()\n{\n    pick(u\"https://x\"_s, u\"\"_s);\n}\n"_s},
    });
    QStringList unused;
    for (const CodeMap::Definition &def : map.possiblyUnused()) {
        unused.append(def.name);
    }
    CHECK_EQ(unused, (QStringList{u"tidy"_s, u"use"_s}));
}

// From tabLauncher's check on TabDesk. Another type's `fun reload()` line
// is no call of FolderPanel's, nor are the plain `reload()` calls inside
// that type; `.show()` on what `Toast.makeText(…)` gave back is Android's,
// though an extension of a library's type is still called that way. And
// the answers say whose companion object it is, and which function a
// function is inside. Not in Kognit.
TEST(own_methods_library_results_and_where_things_are)
{
    const CodeMap map = CodeMap::of({
        {u"FolderPanel.kt"_s, u"class FolderPanel {\n    fun reload() {}\n    fun show() {}\n}\n"_s},
        {u"Apps.kt"_s, u"object Apps {\n    fun reload() {}\n    fun refresh() {\n        reload()\n    }\n}\n"_s},
        {u"Desktop.kt"_s, u"class DesktopLayout {\n    fun reload() {}\n}\n\nfun refreshViews(p: FolderPanel) {\n    p.reload()\n}\n"_s},
        {u"Tab.kt"_s, u"fun toast(p: FolderPanel, s: String) {\n    Toast.makeText(this, s, 0).show()\n    p.show()\n}\n"_s},
        {u"Json.kt"_s, u"fun JsonElement.pretty(): String = \"\"\n\nfun dump(s: String) = Json.parseToJsonElement(s).pretty()\n"_s},
        {u"Files.kt"_s,
         u"class FilesActivity {\n    companion object {\n        fun intent() = 1\n    }\n}\n\nfun pickFolder() {\n    fun choose() {}\n    choose()\n}\n"_s},
    });
    const QString reload = map.aboutName(u"FolderPanel.reload"_s);
    CHECK_HAS(reload, u"1 call in 1 file:\n- Desktop.kt: 1 (in refreshViews: 6)\n"_s);
    CHECK_LACKS(reload, u"Apps.kt"_s);
    CHECK_HAS(map.aboutName(u"FolderPanel.show"_s), u"1 call in 1 file:\n- Tab.kt: 1 (in toast: 3)\n"_s);
    CHECK_HAS(map.aboutName(u"pretty"_s), u"- Json.kt: 1 (in dump: 3)"_s);
    CHECK_HAS(map.aboutFile(u"Files.kt"_s), u"object Companion (the companion object of FilesActivity, reached through it)"_s);
    CHECK_HAS(map.aboutName(u"choose"_s), u"fun choose (in pickFolder) is defined at Files.kt:8"_s);
}

// A sentence in a string holds no uses ("the map reads (see …)"); a string
// that is just a name names it, without calling it; and `${…}`, Swift's
// `\(…)` and a Python f-string's `{…}` inside one are code. Not in Kognit.
TEST(a_string_names_but_does_not_call)
{
    const CodeMap map = CodeMap::of({
        {u"a.kt"_s, u"fun reads(): Int = 1\nfun total(): Int = 2\n"_s},
        {u"d.swift"_s, u"func count() -> Int {\n    return 3\n}\n"_s},
        {u"b.kt"_s, u"fun say() {\n    println(\"the map reads (see the list)\")\n    println(\"sum: ${total()}\")\n    call(\"reads\")\n}\n"_s},
        {u"e.py"_s, u"def shown():\n    return 1\n\ndef later():\n    return 2\n\n"
                    "def log():\n    \"\"\"Calls shown (once) and later.\"\"\"\n    print(f\"now {later()} and # not a comment\")\n"_s},
        {u"c.swift"_s, u"func show() {\n    print(\"n: \\(count())\")\n}\n"_s},
    });
    CHECK_HAS(map.aboutName(u"reads"_s), u"Not called anywhere in the files read.\nIts name is written without a call (passed as a value, or in text):\n- b.kt: 4\n"_s);
    CHECK_HAS(map.aboutName(u"shown"_s), u"Not called anywhere in the files read."_s);
    CHECK_LACKS(map.aboutName(u"shown"_s), u"e.py: 8"_s);
    CHECK_HAS(map.aboutName(u"later"_s), u"1 call in 1 file:\n- e.py: 1 (in log: 9)"_s);
    CHECK_HAS(map.aboutName(u"total"_s), u"1 call in 1 file"_s);
    CHECK_HAS(map.aboutName(u"count"_s), u"1 call in 1 file"_s);
}

// From a Godot project. A script built on another of the project's overrides the
// functions they share, which GDScript doesn't mark: SceneView's own
// `_camera_size()` call reaches StartHome's. And a plain call in a script
// that has its own function of that name is that one, not another
// script's. Not in Kognit.
TEST(a_gdscript_function_its_base_script_also_has_is_an_override)
{
    const CodeMap map = CodeMap::of({
        {u"render/scene_view.gd"_s,
         u"class_name SceneView\nextends Control\n\nfunc _camera_size() -> float:\n\treturn 1.0\n\nfunc rebuild():\n\tprint(_camera_size())\n"_s},
        {u"render/start_home.gd"_s, u"class_name StartHome\nextends SceneView\n\nfunc _camera_size() -> float:\n\treturn 2.0\n"_s},
        {u"ui/legend_panel.gd"_s, u"class_name LegendPanel\nextends Control\n\nfunc _ready():\n\tprint(_key_row())\n\nfunc _key_row():\n\treturn 1\n"_s},
        {u"ui/sidebar.gd"_s, u"class_name Sidebar\nextends Control\n\nfunc _key_row():\n\treturn 2\n"_s},
        {u"ui/menu.gd"_s, u"extends Control\n\nfunc _ready():\n\tSceneView.new().rebuild()\n"_s},
        // From a Godot project's check: an inner class extends the base too, and the
        // base's own calls reach its versions.
        {u"tools/probe.gd"_s,
         u"extends SceneTree\n\nclass Counted extends SceneView:\n\tvar attempts := 0\n\tfunc _camera_size() -> float:\n"
         "\t\tattempts += 1\n\t\treturn super()\n\tfunc _spare():\n\t\treturn 3\n\nfunc _initialize():\n\tprint(Counted.new().attempts)\n"_s},
    });
    CHECK_HAS(map.aboutName(u"StartHome._camera_size"_s), u"(overrides SceneView's, called through it)"_s);
    CHECK_HAS(map.aboutFile(u"tools/probe.gd"_s), u"overrides SceneView's, called through it"_s);
    QStringList unused;
    for (const CodeMap::Definition &def : map.possiblyUnused()) {
        if (def.keyword == u"func"_s) {
            unused.append(def.rel + u':' + QString::number(def.line));
        }
    }
    unused.sort();
    // Sidebar's `_key_row` is called nowhere: LegendPanel's calls are its own.
    // The probe's `_spare` is no base's.
    CHECK_EQ(unused, (QStringList{u"tools/probe.gd:8"_s, u"ui/sidebar.gd:4"_s}));
}

// From DroidACP's check. `override` among a data class's parameters makes no
// override of the class; Kotlin's own `initialize()` is no constructor; and
// a call on the line of a definition of the same name is still listed.
TEST(kotlin_overrides_constructors_and_calls_on_a_definition_line)
{
    const CodeMap map = CodeMap::of({
        {u"Items.kt"_s,
         u"interface Item {\n    val key: Long\n}\n\ndata class DeadItem(override val key: Long) : Item\n\n"
         "class AgentController {\n    private suspend fun initialize() {}\n    fun stopTablet() {}\n}\n"_s},
        {u"Main.kt"_s,
         u"interface Host {\n    fun stopTablet()\n}\n\nclass Main(val controller: AgentController) : Host {\n"
         "    override fun stopTablet() = controller.stopTablet()\n}\n"_s},
    });
    QStringList unused;
    for (const CodeMap::Definition &def : map.possiblyUnused()) {
        unused.append(def.name);
    }
    CHECK(unused.contains(u"DeadItem"_s));
    CHECK(unused.contains(u"initialize"_s));
    CHECK_HAS(map.aboutName(u"AgentController::stopTablet"_s), u"- Main.kt: 1 (in stopTablet: 6)"_s);
}

// From a Godot project's check: a 30,000-line script's outline was 80 KB, more than a
// tool's answer can hold. It comes 250 rows at a time, and by line range.
TEST(a_big_files_outline_comes_in_parts)
{
    QString big;
    for (int i = 1; i <= 300; ++i) {
        big += u"func step_"_s + QString::number(i) + u"():\n\tpass\n"_s;
    }
    const CodeMap map = CodeMap::of({{u"big.gd"_s, big}});
    const QString whole = map.aboutFile(u"big.gd"_s);
    CHECK_HAS(whole, u"Defines 300:\n"_s);
    CHECK_HAS(whole, u"- lines 499-500: func step_250 "_s);
    CHECK_LACKS(whole, u"func step_251 "_s);
    CHECK_HAS(whole, u"(and 50 more from line 501: ask again with `lines: \"501-\"`, or a smaller range)"_s);
    const QString part = map.aboutFile(u"big.gd"_s, 501, 0);
    CHECK_HAS(part, u"Defines 300, 50 of them between lines 501 and the end:\n- lines 501-502: func step_251 "_s);
    CHECK_LACKS(part, u"func step_250 "_s);
    // The file's ties came with the first page (PlasmaLLM's run, item 51: a
    // page of 13 rows was 90 lines with them).
    CHECK_HAS(whole, u"Uses code from: no other file."_s);
    CHECK_LACKS(part, u"Uses code from"_s);
    CHECK_HAS(part, u"(What it uses and what uses it come without `lines`.)"_s);
}

// From DroidACP's check: a file's outline said "0 uses" for a method whose
// only callers never name its type, so it looked dead. It counts the
// maybes, and lists the files they are in. Not in Kognit.
TEST(a_files_outline_counts_the_maybes)
{
    const CodeMap map = CodeMap::of({
        {u"AgentController.kt"_s, u"class AgentController {\n    fun clearLog() {}\n    fun sendPrompt() {}\n}\n"_s},
        {u"Main.kt"_s, u"class Main(val app: App) {\n    fun go() {\n        val controller = app.controller\n"
                       "        controller.sendPrompt()\n        onClear = controller::clearLog\n    }\n}\n"_s},
    });
    const QString file = map.aboutFile(u"AgentController.kt"_s);
    CHECK_HAS(file, u"- line 2: fun clearLog (0 uses, 1 maybe)"_s);
    CHECK_HAS(file, u"Used by: no other file.\n\nMaybe also used by 1 file that never names the type"_s);
    CHECK_HAS(file, u"- Main.kt: 2 uses\n"_s);
}

// From a Godot project's check: main.gd names StartScreen, so every `.open(` there was
// counted as StartScreen's, other panels' too. A variable's declared type
// says whose it is; `Variant` says nothing, nor (in GDScript) an engine type,
// which may hold one of the project's own scripts. An import line is told
// apart from other code outside functions. Not in Kognit.
TEST(a_variables_declared_type_says_whose_method_is_called)
{
    const CodeMap map = CodeMap::of({
        {u"ui/start_screen.gd"_s, u"class_name StartScreen\nextends Control\n\nfunc open():\n\tpass\n"_s},
        {u"ui/choice_panel.gd"_s, u"class_name ChoicePanel\nextends Control\n\nfunc open():\n\tpass\n"_s},
        {u"render/cell_grid.gd"_s, u"class_name CellGrid\nextends Control\n\nfunc set_aim():\n\tpass\n"_s},
        {u"main.gd"_s,
         u"extends Node\n\nvar start: StartScreen\nvar choice: ChoicePanel\nvar _map_view: Variant\nvar scene: Control\n\n"
         "func go():\n\tstart.open()\n\tchoice.open()\n\tchoice.open()\n\t_map_view = CellGrid.new()\n\t_map_view.set_aim()\n\tscene.set_aim()\n"_s},
        {u"core/ChatState.kt"_s, u"package com.x\n\nclass ChatState\n"_s},
        {u"app/Main.kt"_s, u"import com.x.ChatState\n\nfun show(state: ChatState) {}\n"_s},
    });
    const QString open = map.aboutName(u"StartScreen.open"_s);
    CHECK_HAS(open, u"One of 2 definitions named open: a call below on a value whose type isn't written may be another type's.\n"_s);
    CHECK_HAS(open, u"1 call in 1 file:\n- main.gd: 1 (in go: 9)\n"_s);
    CHECK_HAS(map.aboutName(u"set_aim"_s), u"2 calls in 1 file:\n- main.gd: 2 (in go: 13, 14)\n"_s);
    CHECK_HAS(map.aboutName(u"ChatState"_s), u"- app/Main.kt: 2 (in the imports: 1; in show: 3)"_s);
}

// From DroidACP's check: a parameter `people: List<…>` of one function made
// every `people.` in the file a List's, and dropped another function's
// `val people = defaultPeople()` calls. A declared type counts inside its
// own function, and a name declared there with none written has none.
TEST(a_declared_type_counts_inside_its_own_function)
{
    const CodeMap map = CodeMap::of({
        {u"core/PixelPeople.kt"_s,
         u"package com.x\n\nclass PixelPeople {\n    fun nextChange(at: Long): Long? = null\n}\n\nfun defaultPeople(): PixelPeople = PixelPeople()\n"_s},
        {u"ui/PeopleStrip.kt"_s,
         u"import com.x.PixelPeople\n\nfun PeopleStrip(\n    people: List<String>,\n) {\n    people.nextChange(2)\n}\n\n"
         "fun rememberMoment() {\n    val people = defaultPeople()\n    people.nextChange(1)\n}\n"_s},
        {u"core/Acp.kt"_s,
         u"package com.x\n\nfun JsonObject.objects(key: String): List<String> = listOf()\n\nclass Client {\n    fun list() {\n"
         "        val result = request() as? JsonObject\n        result.objects(\"sessions\")\n    }\n"
         "    private fun parse(result: JsonElement) = result.toString()\n}\n"_s},
    });
    CHECK_HAS(map.aboutName(u"nextChange"_s), u"1 call in 1 file:\n- ui/PeopleStrip.kt: 1 (in rememberMoment: 11)\n"_s);
    CHECK_HAS(map.aboutName(u"objects"_s), u"- core/Acp.kt: 1 (in list: 8)"_s);
}

// ---- Not in Kognit: what blast_radius asks the map (docs/blast-radius.md)

TEST(a_function_has_its_signature_over_several_lines)
{
    // (The outline finds a C++ definition only when its `(` and `)` are on
    // its first line, so C++'s are one line here: docs/code-map.md's weak
    // spots.)
    const CodeMap map = CodeMap::of({
        {u"src/server.cpp"_s,
         u"void Server::start(const QString &why, int tries = 3)\n{\n}\n\n"
         "int Server::count() const\n{\n    return 0;\n}\n\nstruct Plain {\n};\n\n"
         "void Server::pick(QString s = QStringLiteral(\")\"), int n)\n{\n}\n"_s},
        {u"lib.rs"_s,
         u"pub fn load<T: Into<String>>(\n    path: T, // where\n) -> Result<(), String> {\n    Ok(())\n}\n\n"
         "pub fn never(\n    a: i32,\n    b: i32,\n    c: i32,\n    d: i32,\n    e: i32,\n    f: i32,\n    g: i32,\n    h: i32,\n) {\n}\n"_s},
        {u"a.py"_s, u"class Store:\n    def save(self, path, tries=3):  # keeps it\n        pass\n"_s},
        {u"m.go"_s, u"package m\n\nfunc (s *Server) Stop(why string, now bool) {\n}\n"_s},
        {u"K.kt"_s, u"fun fetch(\n    url: String,\n    tries: Int = 2,\n): String {\n    return url\n}\n"_s},
    });
    QHash<QString, QString> signatures;
    QHash<QString, bool> functions;
    QHash<QString, QStringList> owners;
    for (const CodeMap::Definition &def : map.definitions()) {
        signatures.insert(def.name, def.signature);
        functions.insert(def.name, def.function);
        owners.insert(def.name, def.owners);
    }
    CHECK_EQ(signatures.value(u"start"_s), u"start(const QString &why, int tries = 3)"_s);
    CHECK_EQ(signatures.value(u"count"_s), u"count()"_s);
    CHECK_EQ(signatures.value(u"pick"_s), u"pick(QString s = QStringLiteral(\")\"), int n)"_s);
    CHECK_EQ(signatures.value(u"load"_s), u"load<T: Into<String>>( path: T, )"_s);
    // Longer than 8 lines: not read.
    CHECK(functions.value(u"never"_s));
    CHECK_EQ(signatures.value(u"never"_s), QString());
    CHECK_EQ(signatures.value(u"save"_s), u"save(self, path, tries=3)"_s);
    CHECK_EQ(signatures.value(u"Stop"_s), u"Stop(why string, now bool)"_s);
    CHECK_EQ(signatures.value(u"fetch"_s), u"fetch( url: String, tries: Int = 2, )"_s);
    CHECK(functions.value(u"start"_s));
    CHECK(!functions.value(u"Plain"_s));
    CHECK_EQ(signatures.value(u"Plain"_s), QString());
    CHECK(owners.value(u"start"_s).contains(u"Server"_s));
    CHECK(owners.value(u"save"_s).contains(u"Store"_s));
    CHECK(owners.value(u"fetch"_s).isEmpty());
}

TEST(where_a_name_is_written_even_once_nothing_defines_it)
{
    const CodeMap map = CodeMap::of({
        {u"src/lib.rs"_s, u"pub struct Tree;\n\nimpl Tree {\n    pub fn grow(&self) {}\n}\n"_s},
        {u"src/main.rs"_s,
         u"use crate::Tree;\n\n// load() is gone\nfn main() {\n    let t = Tree::load(1);\n    t.load(); load\n    helper(load);\n}\n\nfn helper(f: fn()) {}\n"_s},
    });
    const QList<CodeMap::Written> places = map.writtenAt(u"load"_s);
    CHECK_EQ(places.size(), 3);
    if (places.size() == 3) {
        CHECK_EQ(places.at(0).rel, u"src/main.rs"_s);
        CHECK_EQ(places.at(0).line, 5);
        CHECK(places.at(0).call);
        CHECK_EQ(places.at(0).qualifier, u"Tree"_s);
        CHECK_EQ(places.at(0).inside, u"main"_s);
        CHECK_EQ(places.at(0).code, u"    let t = Tree::load(1);"_s);
        // A call and a mention on one line: once, as a call.
        CHECK_EQ(places.at(1).line, 6);
        CHECK(places.at(1).call);
        CHECK(places.at(1).dotted);
        CHECK_EQ(places.at(2).line, 7);
        CHECK(!places.at(2).call);
    }
    // A definition's own name isn't a place it's written.
    CHECK(map.writtenAt(u"helper"_s).size() == 1);
    CHECK(map.writtenAt(u"nothing"_s).isEmpty());

    // Only in a string that holds the name, it's named; in a sentence, it
    // isn't there; in code too on that line, it's more than named.
    const CodeMap texts = CodeMap::of({
        {u"stats.gd"_s, u"const LABELS := {&\"amber\": \"AMBER\"}\nvar line := \"AMBER's shade\"\nvar both := [\"AMBER\", AMBER]\n"_s},
    });
    const QList<CodeMap::Written> found = texts.writtenAt(u"AMBER"_s);
    CHECK_EQ(found.size(), 2);
    if (found.size() == 2) {
        CHECK_EQ(found.at(0).line, 1);
        CHECK(found.at(0).named);
        CHECK_EQ(found.at(1).line, 3);
        CHECK(!found.at(1).named);
    }
}

TEST(a_files_imports_and_includes_with_their_lines_and_targets)
{
    const CodeMap map = CodeMap::of({
        {u"web/app.js"_s, u"import { load } from './store.js';\nimport lit from 'lit';\nimport { x } from './gone.js';\nload(); x();\n"_s},
        {u"web/store.js"_s, u"export function load() {}\n"_s},
        {u"src/a.cpp"_s, u"#include \"a.h\"\n#include <vector>\n#include \"gone.h\"\nint main() { return f(); }\n"_s},
        {u"src/a.h"_s, u"int f();\n"_s},
        {u"ui/Main.qml"_s, u"import QtQuick\nimport \"parts\"\nItem {}\n"_s},
        {u"ui/parts/Button.qml"_s, u"Item {}\n"_s},
    });
    const auto shown = [&](const QString &rel) {
        QStringList out;
        for (const CodeMap::Import &import : map.importsOf(rel)) {
            out.append(u"%1:%2 -> %3"_s.arg(import.source).arg(import.line).arg(import.target));
        }
        return out;
    };
    CHECK_EQ(shown(u"web/app.js"_s), (QStringList{u"./store.js:1 -> web/store.js"_s, u"lit:2 -> "_s, u"./gone.js:3 -> "_s}));
    CHECK_EQ(shown(u"src/a.cpp"_s), (QStringList{u"a.h:1 -> src/a.h"_s, u"gone.h:3 -> "_s}));
    CHECK_EQ(shown(u"ui/Main.qml"_s), QStringList{u"parts:2 -> ui/parts/Button.qml"_s});
    CHECK(map.importsOf(u"not/read.js"_s).isEmpty());
}

TEST(the_files_their_text_and_how_used_they_are)
{
    const CodeMap map = CodeMap::of({
        {u"src/lib.rs"_s, u"pub fn alpha() {}\n"_s},
        {u"src/main.rs"_s, u"fn main() { alpha(); }\n"_s},
        {u"src/other.rs"_s, u"fn other() { alpha(); }\n"_s},
    });
    CHECK_EQ(map.files(), (QStringList{u"src/lib.rs"_s, u"src/main.rs"_s, u"src/other.rs"_s}));
    CHECK_EQ(map.text(u"src/main.rs"_s), u"fn main() { alpha(); }\n"_s);
    CHECK(map.text(u"src/none.rs"_s).isNull());
    CHECK_EQ(map.usedByFiles(u"src/lib.rs"_s), 2);
    CHECK_EQ(map.usedByFiles(u"src/main.rs"_s), 0);
}

// From PlasmaLLM's run on its own code (item 51): `code_map name: replaying`
// found no definition, though QML reads it in 6 places. A C++ class's
// Q_PROPERTYs, signals and enum values are definitions now. Not in Kognit.
TEST(a_cpp_classs_properties_signals_and_enum_values_are_definitions)
{
    const CodeMap map = CodeMap::of({
        {u"src/session.h"_s, u"#pragma once\n"         // 1
                             u"#include <QObject>\n"
                             u"\n"
                             u"class Session : public QObject\n"
                             u"{\n"                    // 5
                             u"    Q_OBJECT\n"
                             u"    Q_PROPERTY(bool replaying READ isReplaying NOTIFY replayingChanged)\n"
                             u"    Q_PROPERTY(QString spare READ spare CONSTANT)\n"
                             u"    Q_PROPERTY(int level\n"
                             u"               READ level CONSTANT)\n" // 10
                             u"public:\n"
                             u"    enum Status {\n"
                             u"        Stopped,\n"
                             u"#ifdef EXTRA\n"
                             u"        Extra,\n"       // 15
                             u"#endif\n"
                             u"        AuthRequired = 2,\n"
                             u"        Ready, // the last\n"
                             u"    };\n"
                             u"    Q_ENUM(Status)\n"   // 20
                             u"    enum class Kind { Plain = 1 << 2, Odd };\n"
                             u"    bool isReplaying() const\n"
                             u"    {\n"
                             u"        return m_replaying;\n"
                             u"    }\n"                // 25
                             u"    void setReplaying(bool replaying);\n"
                             u"    Q_SIGNAL void pinged();\n"
                             u"\n"
                             u"Q_SIGNALS:\n"
                             u"    void replayingChanged();\n" // 30
                             u"    void unheard(int x);\n"
                             u"\n"
                             u"private:\n"
                             u"    void helper();\n"
                             u"    struct Inner {\n"   // 35
                             u"        Q_GADGET\n"
                             u"        Q_PROPERTY(int depth MEMBER depth)\n"
                             u"        int depth = 0;\n"
                             u"    };\n"
                             u"    bool m_replaying = false;\n" // 40
                             u"};\n"_s},
        {u"src/session.cpp"_s, u"#include \"session.h\"\n\nvoid Session::setReplaying(bool replaying)\n{\n    m_replaying = replaying;\n"
                               u"    qDebug() << property(\"replaying\");\n    Q_EMIT replayingChanged();\n}\n"_s},
        {u"src/mode.h"_s, u"#pragma once\n\nenum class Mode { Fast };\n"_s},
        {u"src/main.cpp"_s, u"#include \"session.h\"\n\nint main()\n{\n    return int(Session::Kind::Odd) + Session::Ready + int(Mode::Fast);\n}\n"_s},
        {u"ui/Pane.qml"_s, u"import QtQuick\n"
                           u"\n"
                           u"Item {\n"
                           u"    required property Session session\n"
                           u"    visible: !session.replaying && session.status !== Session.AuthRequired\n"
                           u"    Connections {\n"
                           u"        target: session\n"
                           u"        function onReplayingChanged() {}\n"
                           u"    }\n"
                           u"}\n"_s},
    });
    // In C++ the word is a parameter (`setReplaying(bool replaying)`): a
    // property is read from C++ through its READ function, or named in a
    // string.
    CHECK_HAS(map.aboutName(u"replaying"_s), u"Q_PROPERTY replaying (of Session) is defined at src/session.h:7\n"
                                             u"  Q_PROPERTY(bool replaying READ isReplaying NOTIFY replayingChanged)\n2 uses in 2 files:\n"
                                             u"- src/session.cpp: 1 (in setReplaying: 6)\n- ui/Pane.qml: 1 (outside any function: 5)\n"_s);
    CHECK_HAS(map.aboutName(u"level"_s), u"Q_PROPERTY level (of Session) is defined at src/session.h:9-10\n"_s);
    // A signal's uses are its emits and its handlers, also one written as a
    // function in a Connections. It has no body to call anything from.
    const QString changed = map.aboutName(u"replayingChanged"_s);
    CHECK_HAS(changed, u"signal replayingChanged (of Session) is defined at src/session.h:30\n  void replayingChanged();\n2 uses in 2 files:\n"_s);
    CHECK_HAS(changed, u"- ui/Pane.qml: 1 (in onReplayingChanged: 8)"_s);
    CHECK_HAS(changed, u"- src/session.cpp: 1 (in setReplaying: 7)"_s);
    CHECK_LACKS(changed, u"It calls"_s);
    // An enum's values, past an `#ifdef`, a comment and `1 << 2`.
    CHECK_HAS(map.aboutName(u"AuthRequired"_s), u"enumerator AuthRequired (of Status) is defined at src/session.h:17\n  AuthRequired = 2,\n1 use in 1 file:\n- ui/Pane.qml: 1"_s);
    CHECK_HAS(map.aboutName(u"Ready"_s), u"- src/main.cpp: 1 (in main: 5)"_s);
    CHECK_HAS(map.aboutName(u"Odd"_s), u"enumerator Odd (of Kind) is defined at src/session.h:21\n  enum class Kind { Plain = 1 << 2, Odd };\n1 use in 1 file:\n- src/main.cpp: 1"_s);
    CHECK_HAS(map.aboutName(u"Fast"_s), u"enumerator Fast (of Mode) is defined at src/mode.h:3\n"_s);
    CHECK_HAS(map.aboutFile(u"src/session.h"_s), u"- line 13: enumerator Stopped (0 uses)\n- line 15: enumerator Extra (0 uses)\n"_s);
    // A nested class's property is its own.
    CHECK_HAS(map.aboutName(u"depth"_s), u"Q_PROPERTY depth (of Inner) is defined at src/session.h:37\n"_s);
    // Nothing names these. (setReplaying is never called, but its
    // declaration keeps it off the list, as an override's must; `helper`,
    // after `private:`, is no signal.)
    CHECK_EQ(placesOf(map.possiblyUnused()),
             (QStringList{u"src/session.h Extra"_s, u"src/session.h Inner"_s, u"src/session.h Plain"_s, u"src/session.h Stopped"_s,
                          u"src/session.h depth"_s, u"src/session.h level"_s, u"src/session.h pinged"_s, u"src/session.h spare"_s,
                          u"src/session.h unheard"_s, u"ui/Pane.qml Pane"_s}));
}

// From PlasmaLLM's run (item 51): `blastNotAProblem` said "3 calls in 3
// files", one of them its declaration in the header. A declaration is no
// call, nor is a variable made in place (`QFile file(path);`). Not in Kognit.
TEST(a_cpp_declaration_is_no_call)
{
    const CodeMap map = CodeMap::of({
        {u"src/tree.h"_s, u"#pragma once\n\nclass Tree\n{\npublic:\n    void load(int tries);\n    static Tree *make();\n    void spare();\n"
                          u"    explicit Tree(int size);\n};\n"_s},
        {u"src/tree.cpp"_s, u"#include \"tree.h\"\n"
                            u"#include \"util.h\"\n"
                            u"\n"
                            u"void Tree::load(int tries)\n"
                            u"{\n"
                            u"    QFile file(path);\n"
                            u"}\n"
                            u"\n"
                            u"Tree *Tree::make()\n"
                            u"{\n"
                            u"    return new Tree;\n"
                            u"}\n"
                            u"\n"
                            u"void Tree::spare()\n"
                            u"{\n"
                            u"}\n"_s},
        {u"src/util.h"_s, u"#pragma once\n\nint file(int x);\nint twice(int x);\nbool valid(Tree *t);\nint read(int x);\n#define TWICE_ONE twice(1)\n"
                          u"#define READ_ZERO *read(0)\n"_s},
        {u"src/util.cpp"_s, u"int file(int x)\n{\n    return x;\n}\n\nint twice(int x)\n{\n    return read(x) * 2;\n}\n\nbool valid(Tree *t)\n{\n    return t;\n}\n"
                            u"\nint read(int x)\n{\n    return x;\n}\n"_s},
        {u"src/main.cpp"_s, u"#include \"tree.h\"\n"
                            u"bool valid(Tree *t);\n"
                            u"int main()\n"
                            u"{\n"
                            u"    Tree *t = Tree::make();\n"
                            u"    t->load(3);\n"
                            u"    out << t->load(4);\n"
                            u"    in >> read(1);\n"
                            u"    const bool ok = t\n"
                            u"        && valid(t);\n"
                            u"    return ok ? TWICE_ONE : 1;\n"
                            u"}\n"_s},
    });
    const QString load = map.aboutName(u"load"_s);
    // Through a pointer, after `<<`, after `>>`.
    CHECK_HAS(load, u"2 calls in 1 file:\n- src/main.cpp: 2 (in main: 6, 7)\n"_s);
    // After `return`, and in a macro's body after a word or an operator.
    const QString read = map.aboutName(u"read"_s);
    CHECK_HAS(read, u"3 calls in 3 files:\n"_s);
    CHECK_HAS(read, u"- src/main.cpp: 1 (in main: 8)\n"_s);
    CHECK_HAS(read, u"- src/util.cpp: 1 (in twice: 8)\n"_s);
    CHECK_HAS(read, u"- src/util.h: 1 (outside any function: 8)\n"_s);
    CHECK_LACKS(load, u"src/tree.h"_s);
    CHECK_HAS(map.aboutName(u"make"_s), u"1 call in 1 file:\n- src/main.cpp: 1 (in main: 5)\n"_s);
    // A line going on from the one above calls; the file's own declaration
    // of it is no line of its uses.
    CHECK_HAS(map.aboutName(u"valid"_s), u"1 call in 1 file:\n- src/main.cpp: 1 (in main: 10)\n"_s);
    CHECK_HAS(map.aboutName(u"twice"_s), u"1 call in 1 file:\n- src/util.h: 1 (outside any function: 7)\n"_s);
    CHECK_HAS(map.aboutName(u"file"_s), u"Not called anywhere in the files read.\n"_s);
    // A constructor's declaration is no use of its type, nor a line of them.
    CHECK_HAS(map.aboutName(u"Tree"_s), u"- src/tree.h: 1 (outside any function: 7)\n"_s);
    // A function declared but never called stays off the list: an override
    // (`void paintEvent(QPaintEvent *) override;`) says so only there.
    CHECK(!namesOf(map.possiblyUnused()).contains(u"spare"_s));
    CHECK_HAS(map.aboutFile(u"src/tree.cpp"_s), u"- lines 14-16: function spare (0 uses)\n"_s);
    // blast_radius still reads a declaration, to compare its parameters.
    QStringList written;
    for (const CodeMap::Written &place : map.writtenAt(u"load"_s)) {
        written.append(u"%1:%2 call %3 declares %4"_s.arg(place.rel).arg(place.line).arg(place.call).arg(place.declares));
    }
    CHECK_EQ(written, (QStringList{u"src/tree.h:6 call 1 declares 1"_s, u"src/main.cpp:6 call 1 declares 0"_s, u"src/main.cpp:7 call 1 declares 0"_s}));
}

// From PlasmaLLM's run (item 51): `MessageDelegate` was used in a test's
// strings, the code a test of a code reader reads. A test's strings are its
// data, though a name only there stays off the unused list. Not GDScript's,
// whose tests call and connect by name. Not in Kognit.
TEST(a_tests_strings_are_its_data)
{
    const CodeMap map = CodeMap::of({
        {u"ui/Card.qml"_s, u"import QtQuick\n\nItem {\n    property string told\n    property int spareCount\n}\n"_s},
        {u"ui/Page.qml"_s, u"import QtQuick\n\nItem {\n    Card { told: \"x\" }\n}\n"_s},
        {u"src/card_test.cpp"_s, u"const Source card{u\"ui/Card.qml\"_s, u\"Card\"_s};\nconst char *count = \"spareCount\";\n"_s},
        {u"tests/cards.py"_s, u"MESSAGE = {\"told\": 1}\n"_s},
        {u"src/enemy.gd"_s, u"extends Node\n\nsignal hit\n"_s},
        {u"tests/test_enemy.gd"_s, u"extends GutTest\n\nfunc test_hit():\n\tassert_signal_emitted(enemy, \"hit\")\n"_s},
    });
    const QString card = map.aboutName(u"Card"_s);
    CHECK_HAS(card, u"1 use in 1 file:\n- ui/Page.qml: 1"_s);
    CHECK_LACKS(card, u"card_test"_s);
    CHECK_LACKS(map.aboutName(u"told"_s), u"cards.py"_s);
    CHECK_HAS(map.aboutName(u"spareCount"_s), u"Not used anywhere in the files read.\n"_s);
    CHECK(!namesOf(map.possiblyUnused()).contains(u"spareCount"_s));
    CHECK_HAS(map.aboutName(u"hit"_s), u"- tests/test_enemy.gd: 1"_s);
}

// A handler written as a function counts as a use of its signal (the C++
// test above): only a handler's name, `onX`. A GDScript script's file name
// is an alias of its class too, and a `var party` elsewhere is no use of the
// class Party. Not in Kognit.
TEST(a_scripts_file_name_is_no_handler)
{
    const CodeMap map = CodeMap::of({
        {u"src/party.gd"_s, u"class_name Party\nextends Node\n"_s},
        {u"src/game.gd"_s, u"extends Node\n\nvar party\n"_s},
    });
    CHECK_HAS(map.aboutName(u"Party"_s), u"Not used anywhere in the files read.\n"_s);
}

// Each definition's last line, in each kind of language (Ends): braces
// (a C++ initializer list and a comment in it, a namespace, an `#if` before
// the body, a `;` before a block, a char `'('`, raw strings and Rust's
// strings over lines, Rust's `where` and lifetimes, a JavaScript template),
// Python's and GDScript's indentation (a dedented docstring, an f-string),
// Ruby's and Lua's `end` (and a method with none), and a shell script's
// guess from the next definition. What braces misread is a guess too: an
// `#ifdef` that opens two braces and closes one, a regular expression's `{`
// that runs past the next method. Not in Kognit.
TEST(a_definition_says_where_it_ends)
{
    const CodeMap map = CodeMap::of({
        {u"Main.kt"_s,
             u"data class User(\n"
             u"    val name: String,\n"
             u"    val age: Int,\n"
             u")\n"
             u"\n"
             u"fun twice(x: Int): Int =\n"
             u"    x * 2\n"
             u"\n"
             u"class Greeter : Base(),\n"
             u"    Named {\n"
             u"    override fun greet() {\n"
             u"        println(\"hi\")\n"
             u"    }\n"
             u"}\n"_s},
        {u"Main.qml"_s,
             u"import QtQuick\n"
             u"\n"
             u"Item {\n"
             u"    id: root\n"
             u"    property int count: 0\n"
             u"    signal done(string why)\n"
             u"\n"
             u"    function bump() {\n"
             u"        count++\n"
             u"    }\n"
             u"\n"
             u"    Rectangle {\n"
             u"        width: 10\n"
             u"    }\n"
             u"}\n"_s},
        {u"end.rb"_s,
             u"class Shop\n"
             u"  def open = true\n"
             u"end\n"_s},
        {u"fstring.py"_s,
             u"def f():\n"
             u"    x = f\"{s.startswith('[')}\"\n"
             u"    return x\n"
             u"\n"
             u"y = 1\n"_s},
        {u"lib.rb"_s,
             u"class Greeter\n"
             u"  def initialize(name)\n"
             u"    @name = name\n"
             u"  end\n"
             u"\n"
             u"  def hi = \"hi\"\n"
             u"\n"
             u"  def greet\n"
             u"    [1].each do |x|\n"
             u"      puts x\n"
             u"    end\n"
             u"  end\n"
             u"end\n"_s},
        {u"m.lua"_s,
             u"local function add(a, b)\n"
             u"  return a + b\n"
             u"end\n"
             u"\n"
             u"function M.go() return 1 end\n"_s},
        {u"main.go"_s,
             u"package main\n"
             u"\n"
             u"type Celsius float64\n"
             u"\n"
             u"type Point struct {\n"
             u"\tX, Y int\n"
             u"}\n"
             u"\n"
             u"func (p Point) Sum() int {\n"
             u"\treturn p.X + p.Y\n"
             u"}\n"_s},
        {u"player.gd"_s,
             u"extends Node\n"
             u"\n"
             u"signal hit(damage)\n"
             u"\n"
             u"enum State {\n"
             u"\tIDLE,\n"
             u"\tRUN,\n"
             u"}\n"
             u"\n"
             u"var speed := 5.0\n"
             u"\n"
             u"func _ready() -> void:\n"
             u"\tif speed > 0:\n"
             u"\t\tprint(\"ok\")\n"
             u"\n"
             u"func _process(delta):\n"
             u"\tpass\n"_s},
        {u"run.sh"_s,
             u"#!/bin/sh\n"
             u"\n"
             u"build() {\n"
             u"  make\n"
             u"}\n"
             u"\n"
             u"# Runs the tests.\n"
             u"check() {\n"
             u"  make test\n"
             u"}\n"_s},
        {u"src/a.cpp"_s,
             u"#include \"a.h\"\n"
             u"\n"
             u"Tree::Tree(int size)\n"
             u"    : m_size{size}\n"
             u"    , m_name{\"tree\"}\n"
             u"{\n"
             u"    grow();\n"
             u"}\n"
             u"\n"
             u"void Tree::grow()\n"
             u"{\n"
             u"    const char *close = \"}\"; // a brace in a string\n"
             u"    char open = '{';\n"
             u"    if (m_size > 0) {\n"
             u"        m_size--;\n"
             u"    }\n"
             u"}\n"
             u"\n"
             u"int twice(int x) { return x * 2; }\n"
             u"\n"
             u"void declared(int x);\n"
             u"\n"
             u"namespace Util {\n"
             u"int helper()\n"
             u"{\n"
             u"    return 1;\n"
             u"}\n"
             u"}\n"
             u"\n"
             u"struct Point {\n"
             u"    int x;\n"
             u"    int y;\n"
             u"};\n"
             u"\n"
             u"void a()\n"
             u"{\n"
             u"#ifdef X\n"
             u"    if (x) {\n"
             u"#else\n"
             u"    if (y) {\n"
             u"#endif\n"
             u"    }\n"
             u"}\n"
             u"\n"
             u"void b()\n"
             u"{\n"
             u"}\n"_s},
        {u"src/app.js"_s,
             u"export function render(items) {\n"
             u"  const html = `<ul>${items.map((i) => `<li>${i}</li>`).join(\"\")}</ul>`;\n"
             u"  return html + \"}\";\n"
             u"}\n"
             u"\n"
             u"export const LIMIT = 5\n"
             u"\n"
             u"const pick = (a, b) =>\n"
             u"  a > b ? a : b;\n"
             u"\n"
             u"export class View {\n"
             u"  show() {\n"
             u"    return 1;\n"
             u"  }\n"
             u"}\n"_s},
        {u"src/kind.h"_s,
             u"enum class Kind {\n"
             u"    Red,\n"
             u"    Green,\n"
             u"    Blue,\n"
             u"};\n"_s},
        {u"src/lib.rs"_s,
             u"pub fn longest<'a>(a: &'a str, b: &'a str) -> &'a str\n"
             u"where\n"
             u"    'a: 'static,\n"
             u"{\n"
             u"    let c = '{';\n"
             u"    if a.len() > b.len() { a } else { b }\n"
             u"}\n"
             u"\n"
             u"pub struct Meters(pub f64);\n"
             u"\n"
             u"pub const LIMIT: u32 = 5;\n"
             u"\n"
             u"pub enum Shape {\n"
             u"    Circle { r: f64 },\n"
             u"    Square(f64),\n"
             u"}\n"_s},
        {u"src/pp.cpp"_s,
             u"void g()\n"
             u"#if 1\n"
             u"{\n"
             u"}\n"
             u"#endif\n"_s},
        {u"src/raw.cpp"_s,
             u"void fixture()\n"
             u"{\n"
             u"    const char *code = R\"cpp(int f() {\n"
             u"    return '(';\n"
             u"}\n"
             u")cpp\";\n"
             u"    char open = '(';\n"
             u"    use(code, open);\n"
             u"}\n"
             u"\n"
             u"Thing::Thing()\n"
             u"    : m_a(1) // the first\n"
             u"    // and a comment line\n"
             u"    , m_b{2}\n"
             u"{\n"
             u"}\n"
             u"\n"
             u"int depth(char c)\n"
             u"{\n"
             u"    if (c == '}' || c == '\\'') {\n"
             u"        return 0;\n"
             u"    }\n"
             u"    return 1;\n"
             u"}\n"_s},
        {u"src/raw.rs"_s,
             u"fn reads_json() {\n"
             u"    let text = r#\"{\"a\": {\"b\": 1\"#;\n"
             u"    let path = r\"{\\\";\n"
             u"    let more = \"line one {\n"
             u"} two\";\n"
             u"    check(text, path, more);\n"
             u"}\n"
             u"\n"
             u"fn after() {}\n"_s},
        {u"src/regex.js"_s,
             u"class A {\n"
             u"  f() {\n"
             u"    return /{/.test(x);\n"
             u"  }\n"
             u"  g() {\n"
             u"    return 1;\n"
             u"  }\n"
             u"}\n"_s},
        {u"src/semi.js"_s,
             u"export const handlers = makeHandlers();\n"
             u"{\n"
             u"  handlers.start();\n"
             u"}\n"_s},
        {u"tool.py"_s,
             u"import os\n"
             u"\n"
             u"\n"
             u"def load(path,\n"
             u"         mode=\"r\"):\n"
             u"    \"\"\"Read a file.\n"
             u"\n"
             u"Dedented docstring text.\n"
             u"\"\"\"\n"
             u"    with open(path, mode) as f:\n"
             u"        return f.read()\n"
             u"\n"
             u"    # a trailing comment\n"
             u"\n"
             u"\n"
             u"@decorator\n"
             u"def short(): return 1\n"
             u"\n"
             u"\n"
             u"class Store:\n"
             u"    LIMIT = {\n"
             u"        \"a\": 1,\n"
             u"    }\n"
             u"\n"
             u"    def get(self):\n"
             u"        return self.LIMIT\n"
             u"\n"
             u"\n"
             u"X = 5\n"_s},
    });
    QStringList rows;
    for (const QString &rel : map.files()) {
        for (const QString &line : map.aboutFile(rel).split(u'\n')) {
            if (line.startsWith(u"- line"_s)) {
                rows.append(QString(rel + u"  "_s + line.left(line.indexOf(u" ("_s))));
            }
        }
    }
    CHECK_EQ(rows, QStringList({
                          u"Main.kt  - lines 1-4: class User"_s,
                          u"Main.kt  - lines 6-7: fun twice"_s,
                          u"Main.kt  - lines 9-14: class Greeter"_s,
                          u"Main.kt  - lines 11-13: fun greet"_s,
                          u"Main.qml  - lines 3-15: type Main"_s,
                          u"Main.qml  - line 4: id root"_s,
                          u"Main.qml  - line 5: property count"_s,
                          u"Main.qml  - line 6: signal done"_s,
                          u"Main.qml  - lines 8-10: function bump"_s,
                          u"end.rb  - lines 1-3: class Shop"_s,
                          u"end.rb  - line 2: def open"_s,
                          u"fstring.py  - lines 1-3: def f"_s,
                          u"lib.rb  - lines 1-13: class Greeter"_s,
                          u"lib.rb  - lines 2-4: def initialize"_s,
                          u"lib.rb  - line 6: def hi"_s,
                          u"lib.rb  - lines 8-12: def greet"_s,
                          u"m.lua  - lines 1-3: function add"_s,
                          u"m.lua  - line 5: function go"_s,
                          u"main.go  - lines 5-7: type Point"_s,
                          u"main.go  - lines 9-11: func Sum"_s,
                          u"player.gd  - line 3: signal hit"_s,
                          u"player.gd  - lines 5-8: enum State"_s,
                          u"player.gd  - line 10: var speed"_s,
                          u"player.gd  - lines 12-14: func _ready"_s,
                          u"player.gd  - lines 16-17: func _process"_s,
                          u"run.sh  - lines 3-5: function build"_s,
                          u"run.sh  - lines 8-10: function check"_s,
                          u"src/a.cpp  - lines 3-8: function Tree"_s,
                          u"src/a.cpp  - lines 10-17: function grow"_s,
                          u"src/a.cpp  - line 19: function twice"_s,
                          u"src/a.cpp  - lines 23-28: namespace Util"_s,
                          u"src/a.cpp  - lines 24-27: function helper"_s,
                          u"src/a.cpp  - lines 30-33: struct Point"_s,
                          u"src/a.cpp  - lines 35-43: function a"_s,
                          u"src/a.cpp  - lines 45-47: function b"_s,
                          u"src/app.js  - lines 1-4: function render"_s,
                          u"src/app.js  - line 6: const LIMIT"_s,
                          u"src/app.js  - lines 8-9: function pick"_s,
                          u"src/app.js  - lines 11-15: class View"_s,
                          u"src/app.js  - lines 12-14: function show"_s,
                          u"src/kind.h  - lines 1-5: enum Kind"_s,
                          u"src/kind.h  - line 2: enumerator Red"_s,
                          u"src/kind.h  - line 3: enumerator Green"_s,
                          u"src/kind.h  - line 4: enumerator Blue"_s,
                          u"src/lib.rs  - lines 1-7: fn longest"_s,
                          u"src/lib.rs  - line 9: struct Meters"_s,
                          u"src/lib.rs  - lines 13-16: enum Shape"_s,
                          u"src/pp.cpp  - lines 1-4: function g"_s,
                          u"src/raw.cpp  - lines 1-9: function fixture"_s,
                          u"src/raw.cpp  - lines 11-16: function Thing"_s,
                          u"src/raw.cpp  - lines 18-24: function depth"_s,
                          u"src/raw.rs  - lines 1-7: fn reads_json"_s,
                          u"src/raw.rs  - line 9: fn after"_s,
                          u"src/regex.js  - lines 1-8: class A"_s,
                          u"src/regex.js  - lines 2-4: function f"_s,
                          u"src/regex.js  - lines 5-7: function g"_s,
                          u"src/semi.js  - line 1: const handlers"_s,
                          u"tool.py  - lines 4-11: def load"_s,
                          u"tool.py  - line 17: def short"_s,
                          u"tool.py  - lines 20-26: class Store"_s,
                          u"tool.py  - lines 25-26: def get"_s,
                          }));
    CHECK_HAS(map.aboutName(u"load"_s), u"def load is defined at tool.py:4-11\n"_s);
    CHECK_HAS(map.aboutName(u"after"_s), u"fn after is defined at src/raw.rs:9\n"_s);
}

// The map keeps the project's Markdown, for blast_radius's check of the
// docs that still name what a turn removed. Not in Kognit.
TEST(the_map_keeps_the_projects_markdown)
{
    const CodeMap map = CodeMap::of({
        {u"README.md"_s, u"Run `python3 tools/fonts.py`.\n"_s},
        {u"src/a.rs"_s, u"fn a() {}\n"_s},
        {u"docs/x.md"_s, u"# X\n"_s},
    });
    CHECK_EQ(map.docs(), QStringList({u"README.md"_s, u"docs/x.md"_s}));
    CHECK_EQ(map.docText(u"docs/x.md"_s), u"# X\n"_s);
    CHECK(map.docText(u"src/a.rs"_s).isNull());
    CHECK(!map.files().contains(u"README.md"_s));
    CHECK(CodeMap::readableDoc(u"notes.md"_s, "hi") == std::optional<QString>(u"hi"_s));
    CHECK(!CodeMap::readableDoc(u"a.rs"_s, "fn a() {}"));
    CHECK(!CodeMap::readableDoc(u"big.md"_s, QByteArray(8 * 1024 * 1024 + 1, 'x')));

    QTemporaryDir dir;
    CHECK(dir.isValid());
    for (const auto &[rel, text] : {std::pair(u"README.md"_s, u"See `a()`.\n"_s), std::pair(u"src/a.rs"_s, u"fn a() {}\n"_s)}) {
        QDir().mkpath(QFileInfo(dir.filePath(rel)).path());
        QFile file(dir.filePath(rel));
        CHECK(file.open(QIODevice::WriteOnly));
        file.write(text.toUtf8());
    }
    const CodeMap built = CodeMap::build(dir.path());
    CHECK_EQ(built.docs(), QStringList({u"README.md"_s}));
    CHECK_EQ(built.docText(u"README.md"_s), u"See `a()`.\n"_s);
    CHECK_EQ(built.files(), QStringList({u"src/a.rs"_s}));
}

// What extends a type, or overrides a method, by name: find_implementations'
// answer where no language server gives one. Not in Kognit.
TEST(what_extends_a_type_or_overrides_a_method_is_found_by_name)
{
    const CodeMap map = CodeMap::of({
        {u"src/shapes.h"_s,
             u"class Shape\n"
             u"{\n"
             u"public:\n"
             u"    virtual double area() const = 0;\n"
             u"};\n"
             u"\n"
             u"class Holder : public QList<Shape>\n" // a type argument: no base
             u"{\n"
             u"};\n"_s},
        {u"src/circle.h"_s,
             u"#include \"shapes.h\"\n"
             u"// class Fake : public Shape\n"
             u"class Circle final : public Shape\n"
             u"{\n"
             u"};\n"
             u"\n"
             u"class BigCircle\n"
             u"    : public Circle // bigger\n"
             u"{\n"
             u"};\n"
             u"\n"
             u"class Plain // : public Shape\n"
             u"{\n"
             u"};\n"_s},
        {u"src/circle.cpp"_s,
             u"#include \"circle.h\"\n"
             u"\n"
             u"double Circle::area() const\n"
             u"{\n"
             u"    return 3.0;\n"
             u"}\n"_s},
        {u"src/square.cpp"_s,
             u"struct Square : Shape {\n"
             u"    double area() const override { return 1.0; }\n"
             u"};\n"
             u"\n"
             u"struct Inner : Shape::Part {\n"
             u"};\n"_s},
        {u"src/draw.rs"_s,
             u"pub trait Drawable {\n"
             u"    fn draw(&self) {}\n"
             u"}\n"
             u"\n"
             u"pub trait Fancy: Drawable {}\n"
             u"\n"
             u"pub struct Dot;\n"
             u"\n"
             u"impl Drawable for Dot {\n"
             u"    fn draw(&self) {}\n"
             u"}\n"
             u"\n"
             u"impl<T: Drawable> fmt::Debug for Wrap<T> {}\n"
             u"\n"
             u"impl<T> Drawable for Vec<T> {}\n"
             u"\n"
             u"pub struct Holder<T> where T: Drawable {}\n"_s},
        {u"enemy.gd"_s,
             u"class_name Enemy\n"
             u"extends Node\n"
             u"\n"
             u"func hit():\n"
             u"\tpass\n"_s},
        {u"boss.gd"_s,
             u"extends Enemy\n"
             u"\n"
             u"func hit():\n"
             u"\tprint(1)\n"_s},
        {u"minion.gd"_s, u"extends \"res://enemy.gd\"\n"_s},
        {u"final_boss.gd"_s, u"class_name FinalBoss\nextends \"res://boss.gd\"\n"_s},
        {u"level.gd"_s,
             u"extends Node\n"
             u"\n"
             u"class Ghost extends Enemy:\n"
             u"\tfunc hit():\n"
             u"\t\tpass\n"
             u"\n"
             u"class Shade:\n"
             u"\textends Enemy\n"
             u"\n"
             u"class Hunter:\n"
             u"\tvar target: Enemy\n"_s},
        {u"models.py"_s,
             u"class Model:\n"
             u"    def save(self):\n"
             u"        pass\n"
             u"\n"
             u"class User(base.Model):\n"
             u"    def save(self):\n"
             u"        pass\n"
             u"\n"
             u"class Page(View):\n"
             u"    pass\n"_s},
        {u"ui/Base.qml"_s, u"import QtQuick\n\nItem {\n}\n"_s},
        {u"ui/Fancy.qml"_s, u"import QtQuick\n\nBase {\n    Rectangle {\n    }\n}\n"_s},
        {u"Zoo.kt"_s,
             u"open class Animal\n"
             u"\n"
             u"class Dog(val name: String) : Animal()\n"
             u"\n"
             u"class Cage(val pet: Animal)\n"_s},
        {u"view.ts"_s,
             u"export class View {}\n"
             u"export class ListView<T extends View> extends View implements Named {}\n"_s},
    });
    const auto section = [&](const QString &name) {
        const QString text = map.aboutImplementations(name);
        return text.left(text.indexOf(u"(Found by matching"_s));
    };
    CHECK_EQ(section(u"Shape"_s),
             u"class Shape is defined at src/shapes.h:1-5\n"
             u"Extended by (by name):\n"
             u"- class Circle at src/circle.h:3\n"
             u"- struct Square at src/square.cpp:1\n"
             u"- class BigCircle at src/circle.h:7 (through Circle)\n"_s);
    CHECK_EQ(section(u"Circle::area"_s).section(u'\n', 1),
             u"Nothing in the files read extends or overrides it, by name.\n"_s);
    CHECK_EQ(section(u"Drawable"_s).section(u'\n', 1),
             u"Extended by (by name):\n- trait Fancy at src/draw.rs:5\n- impl Drawable for Dot at src/draw.rs:9\n- impl Drawable for Vec at src/draw.rs:15\n"_s);
    CHECK_EQ(section(u"Enemy"_s),
             u"class_name Enemy is defined at enemy.gd:1\n"
             u"Extended by (by name):\n"
             u"- script boss.gd at boss.gd:1\n"
             u"- class Ghost at level.gd:3\n"
             u"- class Shade at level.gd:7\n"
             u"- script minion.gd at minion.gd:1\n"
             u"- class_name FinalBoss at final_boss.gd:2 (through boss.gd)\n"_s);
    CHECK_HAS(map.aboutImplementations(u"Enemy.hit"_s),
              u"Overridden by (by name, in what extends its type):\n"
              u"- func hit (of Boss) at boss.gd:3\n"
              u"- func hit (of Ghost) at level.gd:4\n"_s);
    CHECK_HAS(section(u"Model"_s), u"Extended by (by name):\n- class User at models.py:5\n"_s);
    CHECK_HAS(section(u"Model.save"_s), u"Overridden by (by name, in what extends its type):\n- def save (of User) at models.py:6\n"_s);
    CHECK_HAS(section(u"Base"_s), u"Extended by (by name):\n- type Fancy at ui/Fancy.qml:3\n"_s);
    CHECK_HAS(section(u"Animal"_s), u"Extended by (by name):\n- class Dog at Zoo.kt:3\n"_s);
    CHECK(!section(u"Animal"_s).contains(u"Cage"_s));
    // Python's `View` would be another one.
    CHECK_EQ(section(u"View"_s).section(u'\n', 1), u"Extended by (by name):\n- class ListView at view.ts:2\n"_s);
    // The `name` answer has it too, after where it's defined (`open class
    // Animal` says nothing more, so no first line).
    CHECK_HAS(map.aboutName(u"Animal"_s), u"class Animal is defined at Zoo.kt:1\nExtended by (by name):\n- class Dog at Zoo.kt:3\n"_s);
    CHECK_HAS(map.aboutImplementations(u"Dog"_s), u"Nothing in the files read extends or overrides it, by name.\n"_s);
}

// Not in Kognit.
TEST(a_name_answer_gives_each_definitions_first_line)
{
    QString longLine = u"int longOne("_s;
    for (int i = 0; i < 20; ++i) {
        longLine += (i > 0 ? u", int a"_s : u"int a"_s) + QString::number(i);
    }
    longLine += u')';
    // A signature over more lines than are joined.
    QString wide = u"def wide(\n"_s;
    for (int i = 0; i < 10; ++i) {
        wide += u"    a"_s + QString::number(i) + (i < 9 ? u",\n"_s : u"):\n"_s);
    }
    wide += u"    return 0\n"_s;
    QString jobs;
    for (int i = 0; i < 6; ++i) {
        jobs += u"class A"_s + QString::number(i) + u":\n    def run(self, x):\n        return x\n"_s;
        if (i < 5) {
            jobs += u"    def stop(self):\n        return 0\n"_s;
        }
    }
    const CodeMap map = CodeMap::of({
        {u"src/lib.rs"_s,
             u"pub struct Tree {\n"
             u"    size: u32,\n"
             u"}\n"
             u"\n"
             u"impl Tree {\n"
             u"    pub fn grow(&mut self,   by: u32) -> u32 { // grows it\n"
             u"        self.size + by\n"
             u"    }\n"
             u"\n"
             u"    pub fn many(a: u32,\n"
             u"        b: u32) -> u32 {\n"
             u"        a + b\n"
             u"    }\n"
             u"\n"
             u"    fn after() {}\n"
             u"\n"
             u"    async fn spread(\n"
             u"        &self, // the tree\n"
             u"        // how far\n"
             u"        by: u32,\n"
             u"    ) -> u32 {\n"
             u"        by\n"
             u"    }\n"
             u"}\n"_s},
        {u"tool.py"_s,
             u"class Store:\n"
             u"    def load(self,   path):  # reads it\n"
             u"        return path\n"
             u"\n"
             u"def ping():\n"
             u"    return 1\n"
             u"\n"
             u"def split(text, sep=\"(\", parts=2):\n"
             u"    return text\n"_s},
        {u"src/kind.h"_s, u"enum Kind {\n    Red,\n    Green = 2,\n};\n"_s},
        {u"src/long.cpp"_s, longLine + u"\n{\n    return 0;\n}\n"_s},
        {u"wide.py"_s, wide},
        {u"src/more.rs"_s,
             u"pub(crate) fn tidy() {\n"
             u"}\n"
             u"\n"
             u"pub struct P { x: f32 }\n"
             u"\n"
             u"fn origin() -> P { P { x: 0.0 } }\n"_s},
        {u"src/shelf.cpp"_s,
             u"class Shelf\n"
             u"{\n"
             u"public:\n"
             u"    Shelf(int w) : m_w(w) {}\n"
             u"    int size() const { return m_w; } // how many\n"
             u"    int m_w = 0;\n"
             u"};\n"
             u"\n"
             u"QString\n"
             u"Shelf::label(int id) const\n"
             u"{\n"
             u"    return {};\n"
             u"}\n"
             u"\n"
             u"int area(/* unit */ int scale)\n"
             u"{\n"
             u"    return scale;\n"
             u"}\n"
             u"\n"
             u"int pick(char c = '(')\n"
             u"{\n"
             u"    return c;\n"
             u"}\n"
             u"\n"
             u"template <typename T>\n"
             u"T largest(T a, T b)\n"
             u"{\n"
             u"    return a < b ? b : a;\n"
             u"}\n"_s},
        {u"shape.rb"_s, u"def shape_area(w, h) # in metres\n  w * h\nend\n"_s},
        {u"src/box.h"_s,
             u"class Box : public QObject\n"
             u"{\n"
             u"    Q_OBJECT\n"
             u"    Box(QObject *parent = nullptr) : QObject(parent) {}\n"
             u"};\n"_s},
        {u"panel.js"_s, u"export default class Panel {\n}\n"_s},
        {u"jobs.py"_s, jobs},
    });
    // Under where it's defined: without its comment, each run of spaces made
    // one.
    CHECK_HAS(map.aboutName(u"grow"_s), u"fn grow (of Tree) is defined at src/lib.rs:6-8\n  pub fn grow(&mut self, by: u32) -> u32 {\n"_s);
    CHECK_HAS(map.aboutName(u"load"_s), u"def load (of Store) is defined at tool.py:2-3\n  def load(self, path):\n"_s);
    CHECK_HAS(map.aboutName(u"Green"_s), u"is defined at src/kind.h:3\n  Green = 2,\n"_s);
    // A type's line keeps what's in its braces; a function's body is left
    // out, only its `{` kept.
    CHECK_HAS(map.aboutName(u"P"_s), u"is defined at src/more.rs:4\n  pub struct P { x: f32 }\n"_s);
    CHECK_HAS(map.aboutName(u"origin"_s), u"is defined at src/more.rs:6\n  fn origin() -> P {\n"_s);
    CHECK_HAS(map.aboutName(u"size"_s), u"\n  int size() const {\n"_s);
    CHECK_HAS(map.aboutName(u"Shelf.Shelf"_s), u"\n  Shelf(int w) : m_w(w) {\n"_s);
    // A comment inside brackets leaves no space; a bracket in a string or a
    // character opens nothing.
    CHECK_HAS(map.aboutName(u"area"_s), u"\n  int area(int scale)\n"_s);
    CHECK_HAS(map.aboutName(u"pick"_s), u"\n  int pick(char c = '(')\n"_s);
    CHECK_HAS(map.aboutName(u"split"_s), u"\n  def split(text, sep=\"(\", parts=2):\n"_s);
    // A comment in a language the lexer doesn't read, cut at its marker.
    CHECK_HAS(map.aboutName(u"shape_area"_s), u"\n  def shape_area(w, h)\n"_s);
    // In C++, a return type on the line above; not a label nor a macro.
    CHECK_HAS(map.aboutName(u"label"_s), u"is defined at src/shelf.cpp:10-13\n  QString Shelf::label(int id) const\n"_s);
    CHECK_HAS(map.aboutName(u"Box.Box"_s), u"\n  Box(QObject *parent = nullptr) : QObject(parent) {\n"_s);
    // Only above a line that starts with the name: this one has its type.
    CHECK_HAS(map.aboutName(u"largest"_s), u"\n  T largest(T a, T b)\n"_s);
    // A signature over several lines, joined while its brackets are open,
    // without comments; at most 8 lines of it.
    CHECK_HAS(map.aboutName(u"many"_s), u"is defined at src/lib.rs:10-13\n  pub fn many(a: u32, b: u32) -> u32 {\n"_s);
    CHECK_HAS(map.aboutName(u"spread"_s), u"is defined at src/lib.rs:17-23\n  async fn spread(&self, by: u32,) -> u32 {\n"_s);
    CHECK_HAS(map.aboutName(u"wide"_s), u"\n  def wide(a0, a1, a2, a3, a4, a5, a6,\n"_s);
    // None when it says no more than the line above it.
    for (const QString &name : {u"after"_s, u"ping"_s, u"Store"_s, u"Red"_s, u"Tree"_s, u"tidy"_s, u"Panel"_s}) {
        const QString answer = map.aboutName(name);
        CHECK(answer.contains(u" is defined at "_s));
        CHECK_LACKS(answer, u"\n  "_s);
    }
    // A long one is cut at 120 characters.
    CHECK_HAS(map.aboutName(u"longOne"_s), u"is defined at src/long.cpp:1-4\n  "_s + longLine.left(119) + u"…\n"_s);
    CHECK_LACKS(map.aboutName(u"longOne"_s), longLine.left(121));
    // A name defined in more than 5 places has none; asked as one, it has.
    CHECK_EQ(map.aboutName(u"stop"_s).count(u"\n  def stop(self):\n"_s), 5);
    CHECK_LACKS(map.aboutName(u"run"_s), u"  def run(self, x):"_s);
    CHECK_HAS(map.aboutName(u"A3.run"_s), u"def run (of A3) is defined at jobs.py:"_s);
    CHECK_HAS(map.aboutName(u"A3.run"_s), u"\n  def run(self, x):\n"_s);
    // Not in a file's outline, nor in find_implementations' answer.
    CHECK_LACKS(map.aboutFile(u"src/lib.rs"_s), u"pub fn grow"_s);
    CHECK_LACKS(map.aboutImplementations(u"P"_s), u"x: f32"_s);
}

// TASKLIST item 56. Not in Kognit.
TEST(a_search_for_a_name_gets_a_short_answer)
{
    // The name a search's pattern asks for.
    CHECK_EQ(CodeMap::searchedName(u"saveStore"_s), u"saveStore"_s);
    CHECK_EQ(CodeMap::searchedName(u"  saveStore "_s), u"saveStore"_s);
    CHECK_EQ(CodeMap::searchedName(u"\\bsaveStore\\b"_s), u"saveStore"_s);
    CHECK_EQ(CodeMap::searchedName(u"\\<saveStore\\>"_s), u"saveStore"_s);
    CHECK_EQ(CodeMap::searchedName(u"^saveStore$"_s), u"saveStore"_s);
    CHECK_EQ(CodeMap::searchedName(u"Store::save"_s), u"Store::save"_s);
    CHECK_EQ(CodeMap::searchedName(u"Store.save"_s), u"Store.save"_s);
    CHECK_EQ(CodeMap::searchedName(u"Store\\.save"_s), u"Store.save"_s);
    CHECK_EQ(CodeMap::searchedName(u"fn saveStore"_s), u"saveStore"_s);
    CHECK_EQ(CodeMap::searchedName(u"def\\s+saveStore"_s), u"saveStore"_s);
    CHECK_EQ(CodeMap::searchedName(u"pub fn saveStore"_s), u"saveStore"_s);
    CHECK_EQ(CodeMap::searchedName(u"class\\s+Store\\b"_s), u"Store"_s);
    CHECK_EQ(CodeMap::searchedName(u"saveStore\\("_s), u"saveStore"_s);
    CHECK_EQ(CodeMap::searchedName(u"saveStore("_s), u"saveStore"_s);
    CHECK_EQ(CodeMap::searchedName(u"\\bsaveStore\\("_s), u"saveStore"_s);
    CHECK_EQ(CodeMap::searchedName(u"KognitApp::ui"_s), u"KognitApp::ui"_s);
    CHECK_EQ(CodeMap::searchedName(u"class \\bStore\\b"_s), u"Store"_s);
    for (const QString &pattern : {u"save|load"_s, u"save.*"_s, u"sa[vw]e"_s, u"id"_s, u"ui("_s, u""_s, u"fn"_s, u"save store"_s, u"\"saveStore\""_s}) {
        CHECK_EQ(CodeMap::searchedName(pattern), QString());
    }

    const CodeMap map = CodeMap::of({
        {u"store.py"_s,
             u"def save_store(x):\n"
             u"    return x\n"
             u"\n"
             u"class Store:\n"
             u"    def save(self):\n"
             u"        return 1\n"
             u"\n"
             u"def lonely():\n"
             u"    return 0\n"_s},
        {u"a.py"_s, u"from store import save_store\nsave_store(1)\nsave_store(2)\n"_s},
        {u"b.py"_s, u"from store import save_store\nsave_store(3)\n"_s},
        {u"c.py"_s, u"def run(x):\n    return x\n"_s},
        {u"d.py"_s, u"def run(y):\n    return y\n"_s},
        {u"tick.js"_s, u"function onTick() {\n    return 1;\n}\nsetInterval(onTick, 100);\n"_s},
    });
    CHECK(map.defines(u"save_store"_s));
    CHECK(map.defines(u"Store.save"_s));
    CHECK(map.defines(u"Store::save"_s));
    CHECK(!map.defines(u"Other.save"_s));
    CHECK(!map.defines(u"nothing_here"_s));

    // One definition, used in two files, the most uses first (an import is
    // no use).
    const CodeMap::NameBrief brief = map.briefAboutName(u"save_store"_s);
    CHECK_EQ(brief.text, u"`save_store` (def) is defined at store.py:1-2 and used 3 times in 2 files: a.py, b.py (by name).\n"
                         u"code_map name=save_store gives the rest."_s);
    CHECK_EQ(brief.defs.size(), 1);
    CHECK_EQ(brief.defs.first().rel, u"store.py"_s);
    CHECK_EQ(brief.defs.first().line, 1);
    CHECK_EQ(brief.defs.first().lastLine, 2);
    CHECK_EQ(brief.usedIn, (QStringList{u"a.py"_s, u"b.py"_s}));
    // Several definitions; none used; asked with its owner.
    CHECK_HAS(map.briefAboutName(u"run"_s).text, u"`run` (def) is defined 2 times: c.py:1-2, d.py:1-2 and used nowhere else (by name).\n"_s);
    CHECK_HAS(map.briefAboutName(u"lonely"_s).text, u"is defined at store.py:8-9 and used nowhere else (by name).\n"_s);
    CHECK_HAS(map.briefAboutName(u"Store.save"_s).text, u"`Store.save` (def) is defined at store.py:5-6"_s);
    // Handed over by name, never called.
    CHECK_HAS(map.briefAboutName(u"onTick"_s).text, u"is defined at tick.js:1-3, never called but named in 1 file (by name).\n"_s);
    // Not defined: nothing.
    CHECK(map.briefAboutName(u"nothing_here"_s).text.isEmpty());
    CHECK(map.briefAboutName(u"nothing_here"_s).defs.isEmpty());
}

// Not in Kognit.
TEST(a_short_answer_names_at_most_five_places)
{
    QList<std::pair<QString, QString>> sources{{u"lib.py"_s, u"def shared(x):\n    return x\n"_s}};
    for (int i = 0; i < 7; ++i) {
        sources.append({u"use"_s + QString::number(i) + u".py"_s, u"from lib import shared\nshared(1)\n"_s});
    }
    const CodeMap map = CodeMap::of(sources);
    const CodeMap::NameBrief brief = map.briefAboutName(u"shared"_s);
    CHECK_HAS(brief.text, u"used 7 times in 7 files: use0.py, use1.py, use2.py, use3.py, use4.py and 2 more (by name)"_s);
    CHECK_EQ(brief.usedIn.size(), 7);
}
