// Tests of imports.h, ported from Kognit's tests (docs/code-map.md): one
// TEST per Rust test, with the same inputs and the same expected results.

#include "imports.h"

#include "check.h"

#include <algorithm>

using namespace Qt::StringLiterals;

namespace
{

using Names = QList<std::pair<QString, QString>>;

// One import as the Rust tests compare it: (source, names, whole), and for
// Python whether it is only a guess (`optional`).
struct Read {
    QString source;
    Names names;
    bool whole = false;
    bool optional = false;

    bool operator==(const Read &other) const
    {
        return source == other.source && names == other.names && whole == other.whole && optional == other.optional;
    }
};

QDebug operator<<(QDebug debug, const Read &read)
{
    QDebugStateSaver saver(debug);
    debug.nospace() << "(" << read.source << ", " << read.names << ", whole " << read.whole << ", optional " << read.optional << ")";
    return debug;
}

// The JavaScript tests leave `optional` out, as Kognit's do.
QList<Read> reads(const Imports::Module &module)
{
    QList<Read> got;
    for (const Imports::Import &i : module.imports) {
        got.append({i.source, i.names, i.whole, false});
    }
    return got;
}

QList<Read> pythonReads(const Imports::Module &module)
{
    QList<Read> got;
    for (const Imports::Import &i : module.imports) {
        got.append({i.source, i.names, i.whole, i.optional});
    }
    return got;
}

// An exported variable as (keyword, name, line).
struct ValueRead {
    QString keyword;
    QString name;
    int line = 0;

    bool operator==(const ValueRead &other) const
    {
        return keyword == other.keyword && name == other.name && line == other.line;
    }
};

QDebug operator<<(QDebug debug, const ValueRead &value)
{
    QDebugStateSaver saver(debug);
    debug.nospace() << "(" << value.keyword << ", " << value.name << ", " << value.line << ")";
    return debug;
}

// An `export … from` as (source, whole, how many names).
struct Handed {
    QString source;
    bool whole = false;
    qsizetype names = 0;

    bool operator==(const Handed &other) const
    {
        return source == other.source && whole == other.whole && names == other.names;
    }
};

QDebug operator<<(QDebug debug, const Handed &handed)
{
    QDebugStateSaver saver(debug);
    debug.nospace() << "(" << handed.source << ", whole " << handed.whole << ", " << handed.names << " names)";
    return debug;
}

QHash<QString, int> indexOf(const QStringList &names)
{
    QHash<QString, int> files;
    for (int i = 0; i < names.size(); ++i) {
        files.insert(names[i], i);
    }
    return files;
}

// As Rust's str::lines(): no empty line after the last line ending.
QStringList linesOf(const QString &text)
{
    QStringList lines = text.split(u'\n');
    if (!lines.isEmpty() && lines.last().isEmpty()) {
        lines.removeLast();
    }
    return lines;
}

}

TEST(imports_are_read_in_their_usual_forms)
{
    const Imports::Module module = Imports::scan(
        u"import { state, saveState as save } from './store.js';\n"
        u"import Circle, { type Point } from \"./shapes\";\n"
        u"import * as covers from './covers.js'\n"
        u"import './setup.js';\n"
        u"import {\n"
        u"  uid,   // makes an id\n"
        u"  byId,\n"
        u"} from '../lib/ids.js';\n"
        u"import type { Shape } from './shapes';\n"_s);
    CHECK(module.isModule);
    // Each import as (source, names, whether it takes the whole file).
    CHECK_EQ(reads(module), (QList<Read>{
                                {u"./store.js"_s, {{u"state"_s, u"state"_s}, {u"saveState"_s, u"save"_s}}, false},
                                {u"./shapes"_s, {{u"Point"_s, u"Point"_s}, {u"default"_s, u"Circle"_s}}, false},
                                {u"./covers.js"_s, {}, true},
                                {u"./setup.js"_s, {}, false},
                                {u"../lib/ids.js"_s, {{u"uid"_s, u"uid"_s}, {u"byId"_s, u"byId"_s}}, false},
                                {u"./shapes"_s, {{u"Shape"_s, u"Shape"_s}}, false},
                            }));
    // The statement over four lines is one list of names.
    CHECK(module.lists.contains(std::pair{5, 8}));
    CHECK(module.listsNamesAt(6));
    CHECK(!module.listsNamesAt(10));
}

TEST(exports_are_read_in_their_usual_forms)
{
    const Imports::Module module = Imports::scan(
        u"export function load() {}\n"
        u"export async function save() {}\n"
        u"export function* walk() {}\n"
        u"export default class Circle {}\n"
        u"export const origin = { x: 0 };\n"
        u"export let state = defaultState();\n"
        u"export const double = (n) => n * 2;\n"
        u"export interface Shape {}\n"
        u"export type Point = { x: number };\n"
        u"function hidden() {}\n"
        u"export { hidden as shown, load as default2 };\n"
        u"export * from './more.js';\n"
        u"export { default as Button, size } from './button.js';\n"_s);
    CHECK_EQ(module.exports, (Names{
                                 {u"load"_s, u"load"_s},
                                 {u"save"_s, u"save"_s},
                                 {u"walk"_s, u"walk"_s},
                                 {u"default"_s, u"Circle"_s},
                                 {u"origin"_s, u"origin"_s},
                                 {u"state"_s, u"state"_s},
                                 {u"double"_s, u"double"_s},
                                 {u"Shape"_s, u"Shape"_s},
                                 {u"Point"_s, u"Point"_s},
                                 {u"shown"_s, u"hidden"_s},
                                 {u"default2"_s, u"load"_s},
                             }));
    QList<ValueRead> values;
    for (const Imports::Value &v : module.values) {
        values.append({v.keyword, v.name, v.line});
    }
    CHECK_EQ(values, (QList<ValueRead>{
                         {u"const"_s, u"origin"_s, 5},
                         {u"let"_s, u"state"_s, 6},
                         {u"const"_s, u"double"_s, 7},
                     }));
    // The two `export … from` lines hand other files' names on.
    QList<Handed> passed;
    for (const Imports::Import &i : module.imports) {
        passed.append({i.source, i.whole, i.names.size()});
    }
    CHECK_EQ(passed, (QList<Handed>{{u"./more.js"_s, true, 0}, {u"./button.js"_s, false, 2}}));
    CHECK(std::all_of(module.imports.begin(), module.imports.end(), [](const Imports::Import &i) {
        return i.reexport;
    }));
    CHECK_EQ(module.exportedAs(u"hidden"_s), QStringList{u"shown"_s});
}

TEST(a_default_export_has_a_name_or_none)
{
    const Imports::Module named = Imports::scan(u"function App() {}\nexport default App;\n"_s);
    CHECK_EQ(named.exports, (Names{{u"default"_s, u"App"_s}}));
    CHECK(named.listsNamesAt(2));
    CHECK(!named.defaultIsUnnamed());
    const Imports::Module unnamed = Imports::scan(u"function load() {}\nexport default { load };\n"_s);
    CHECK(unnamed.defaultIsUnnamed());
    // The object is written out: `load` in it is a real mention.
    CHECK(!unnamed.listsNamesAt(2));
}

TEST(text_that_only_looks_like_an_import_is_left_alone)
{
    const Imports::Module module = Imports::scan(
        u"const help = `\n"
        u"import your data from the old app, then press \"Go\"\n"
        u"`;\n"
        u"importFile.click();\n"
        u"const page = await import('./page.js');\n"
        u"const url = import.meta.url;\n"
        u"  import { indented } from './inside-a-string.js';\n"_s);
    CHECK(!module.isModule);
    // Only the `import(…)` call was taken, as the whole file.
    CHECK_EQ(module.imports.size(), 1);
    if (module.imports.size() == 1) {
        CHECK_EQ(module.imports[0].source, u"./page.js"_s);
        CHECK(module.imports[0].whole);
    }
}

TEST(a_path_is_looked_up_among_the_project_files)
{
    const QHash<QString, int> files = indexOf({
        u"js/app.js"_s,
        u"js/store.js"_s,
        u"js/ui/index.js"_s,
        u"src/shapes.ts"_s,
        u"src/parts/button.tsx"_s,
    });
    using Imports::resolve;
    const std::optional<int> none;
    CHECK_EQ(resolve(u"js/app.js"_s, u"./store.js"_s, files), std::optional(1));
    CHECK_EQ(resolve(u"js/ui/index.js"_s, u"../store.js"_s, files), std::optional(1));
    // The ending left off, and a folder standing for its index file.
    CHECK_EQ(resolve(u"js/app.js"_s, u"./store"_s, files), std::optional(1));
    CHECK_EQ(resolve(u"js/app.js"_s, u"./ui"_s, files), std::optional(2));
    // TypeScript imported under its built name; `@/` for `src/`.
    CHECK_EQ(resolve(u"src/main.ts"_s, u"./shapes.js"_s, files), std::optional(3));
    CHECK_EQ(resolve(u"src/main.ts"_s, u"@/parts/button"_s, files), std::optional(4));
    // A package, a missing file, and a path out of the project.
    CHECK_EQ(resolve(u"js/app.js"_s, u"lit"_s, files), none);
    CHECK_EQ(resolve(u"js/app.js"_s, u"./gone.js"_s, files), none);
    CHECK_EQ(resolve(u"js/app.js"_s, u"../../etc/passwd"_s, files), none);
}

TEST(commonjs_is_read_like_import_and_export)
{
    const Imports::Module module = Imports::scan(
        u"const fs = require('fs');\n"
        u"const store = require('./store');\n"
        u"const { load, save: keep, ...rest } = require('./io');\n"
        u"const {\n"
        u"  check,\n"
        u"} = require(\"./check.js\");\n"
        u"const one = require('./tools').one;\n"
        u"import legacy = require('./legacy');\n"
        u"require('./setup');\n"
        u"app.use(require('./routes'));\n"
        u"function later() { return myrequire('./not'); }\n"
        u"\n"
        u"module.exports = {\n"
        u"  load,\n"
        u"  saved: keep,\n"
        u"  start() { return 1; },\n"
        u"};\n"
        u"exports.version = version;\n"
        u"module.exports.extra = function () {};\n"_s);
    CHECK(module.isModule);
    CHECK_EQ(reads(module), (QList<Read>{
                                {u"fs"_s, {{u"default"_s, u"fs"_s}}, true},
                                {u"./store"_s, {{u"default"_s, u"store"_s}}, true},
                                {u"./io"_s, {{u"load"_s, u"load"_s}, {u"save"_s, u"keep"_s}}, true},
                                {u"./check.js"_s, {{u"check"_s, u"check"_s}}, false},
                                {u"./tools"_s, {{u"one"_s, u"one"_s}}, false},
                                {u"./legacy"_s, {{u"default"_s, u"legacy"_s}}, true},
                                {u"./setup"_s, {}, true},
                                {u"./routes"_s, {}, true},
                            }));
    CHECK_EQ(module.exports, (Names{
                                 {u"load"_s, u"load"_s},
                                 {u"saved"_s, u"keep"_s},
                                 {u"start"_s, u"start"_s},
                                 {u"default"_s, QString()},
                                 {u"version"_s, u"version"_s},
                                 {u"extra"_s, u"extra"_s},
                             }));
    // The require lines list names; the exports object has a body in it, so
    // its lines stay counted.
    CHECK(module.listsNamesAt(3));
    CHECK(module.listsNamesAt(5));
    CHECK(!module.listsNamesAt(16));
    CHECK(module.listsNamesAt(18));
}

TEST(commonjs_exports_in_their_other_forms)
{
    const auto defaultOf = [](const QString &text) {
        const Imports::Module module = Imports::scan(text);
        return std::pair{module.isModule, module.exports};
    };
    CHECK_EQ(defaultOf(u"function load() {}\nmodule.exports = load;\n"_s), std::pair(true, Names{{u"default"_s, u"load"_s}}));
    CHECK_EQ(defaultOf(u"module.exports = class Store {};\n"_s), std::pair(true, Names{{u"default"_s, u"Store"_s}}));
    CHECK_EQ(defaultOf(u"module.exports = (a) => a;\n"_s), std::pair(true, Names{{u"default"_s, u"exports"_s}}));
    CHECK_EQ(defaultOf(u"module.exports = async function () {};\n"_s), std::pair(true, Names{{u"default"_s, u"exports"_s}}));
    // What it holds is not written here: not a module, so nothing in it is
    // hidden by the import rule.
    CHECK(!Imports::scan(u"module.exports = makeRouter();\n"_s).isModule);
    CHECK(!Imports::scan(u"module.exports = { ...base, extra };\n"_s).isModule);
    CHECK(!Imports::scan(u"Object.assign(module.exports, more);\n"_s).isModule);
    // Handing another file on.
    const Imports::Module module = Imports::scan(u"module.exports = require('./real');\n"_s);
    CHECK(module.isModule);
    CHECK(!module.imports.isEmpty() && module.imports[0].reexport && module.imports[0].whole);
    // A comparison is not an export.
    CHECK(!Imports::scan(u"if (module.exports == null) {}\n"_s).isModule);
}

TEST(python_imports_are_read)
{
    const Imports::Module module = Imports::scanPython(
        u"import os, app.models as m\n"
        u"from . import views\n"
        u"from ..core.db import (\n"
        u"    connect,   # opens it\n"
        u"    Session as S,\n"
        u")\n"
        u"from app.util import *\n"
        u"from helpers import fmt, \\\n"
        u"    parse\n"
        u"    import json\n"
        u"\"\"\"from the start, import nothing\"\"\"\n"_s);
    CHECK(!module.isModule);
    // (source, names, whole, optional)
    CHECK_EQ(pythonReads(module), (QList<Read>{
                                      {u"os"_s, {}, true, false},
                                      {u"app.models"_s, {}, true, false},
                                      {u".views"_s, {}, true, true},
                                      {u"."_s, {{u"views"_s, u"views"_s}}, false, false},
                                      {u"..core.db.connect"_s, {}, true, true},
                                      {u"..core.db.Session"_s, {}, true, true},
                                      {u"..core.db"_s, {{u"connect"_s, u"connect"_s}, {u"Session"_s, u"S"_s}}, false, false},
                                      {u"app.util"_s, {}, true, false},
                                      {u"helpers.fmt"_s, {}, true, true},
                                      {u"helpers.parse"_s, {}, true, true},
                                      {u"helpers"_s, {{u"fmt"_s, u"fmt"_s}, {u"parse"_s, u"parse"_s}}, false, false},
                                      {u"json"_s, {}, true, false},
                                  }));
    CHECK(!module.listsNamesAt(1) && !module.listsNamesAt(4));
}

TEST(python_imports_lead_to_files)
{
    const QHash<QString, int> files = indexOf({
        u"app/__init__.py"_s,
        u"app/models.py"_s,
        u"app/core/db/__init__.py"_s,
        u"app/web/views.py"_s,
        u"src/tools/fmt.py"_s,
    });
    const auto r = [&files](const QString &from, const QString &source) {
        return Imports::resolvePython(from, source, files);
    };
    const std::optional<int> none;
    CHECK_EQ(r(u"main.py"_s, u"app.models"_s), std::optional(1));
    CHECK_EQ(r(u"main.py"_s, u"app"_s), std::optional(0));
    CHECK_EQ(r(u"main.py"_s, u"tools.fmt"_s), std::optional(4)); // from `src/`
    CHECK_EQ(r(u"app/web/views.py"_s, u"..models"_s), std::optional(1));
    CHECK_EQ(r(u"app/web/views.py"_s, u"..core.db"_s), std::optional(2));
    CHECK_EQ(r(u"app/models.py"_s, u"."_s), std::optional(0));
    CHECK_EQ(r(u"app/web/x.py"_s, u".views"_s), std::optional(3));
    CHECK_EQ(r(u"app/models.py"_s, u"os"_s), none);
    CHECK_EQ(r(u"app/models.py"_s, u"....way.up"_s), none);
}

TEST(a_component_keeps_its_script_lines_in_place)
{
    const QString text = u"<template>\n"
                         u"  <Card :item=\"item\" />\n"
                         u"</template>\n"
                         u"<script setup lang=\"ts\">\n"
                         u"  import Card from './Card.vue'\n"
                         u"  import { fmt } from '../util/fmt'\n"
                         u"</script>\n"
                         u"<style>p { color: red }</style>\n"_s;
    const QString part = Imports::scriptPart(text);
    const QStringList lines = linesOf(part);
    CHECK_EQ(lines.size(), 8);
    if (lines.size() == 8) {
        CHECK_EQ(lines[4], u"import Card from './Card.vue'"_s);
        CHECK_EQ(lines[1], QString());
        CHECK_EQ(lines[7], QString());
    }
    const Imports::Module module = Imports::scan(part);
    QStringList sources;
    for (const Imports::Import &i : module.imports) {
        sources.append(i.source);
    }
    CHECK_EQ(sources, (QStringList{u"./Card.vue"_s, u"../util/fmt"_s}));
    CHECK(module.listsNamesAt(6));
}

// ---- Not in Kognit: lines, and the files C, C++ and QML name (blast_radius)

TEST(each_import_knows_its_line)
{
    const Imports::Module js = Imports::scan(u"// a\nimport { load } from './store.js';\nimport {\n  a,\n} from './b.js';\nconst x = await import('./c.js');\nconst s = require('./d.js');\n"_s);
    QList<std::pair<QString, int>> lines;
    for (const Imports::Import &import : js.imports) {
        lines.append({import.source, import.line});
    }
    CHECK_EQ(lines, (QList<std::pair<QString, int>>{{u"./store.js"_s, 2}, {u"./b.js"_s, 3}, {u"./c.js"_s, 6}, {u"./d.js"_s, 7}}));
    const Imports::Module py = Imports::scanPython(u"import os\n\nfrom .models import (\n    Note,\n)\n"_s);
    for (const Imports::Import &import : py.imports) {
        CHECK_EQ(import.line, import.source == u"os"_s ? 1 : 3);
    }
}

TEST(quoted_includes_are_read_and_system_ones_left_out)
{
    const Imports::Module module = Imports::scanIncludes(u"#include <QString>\n#include \"server.h\"\n  #  include \"lsp/manager.h\" // the manager\n#define X \"no.h\"\n#include HEADER\n"_s);
    QList<std::pair<QString, int>> read;
    for (const Imports::Import &import : module.imports) {
        read.append({import.source, import.line});
        CHECK(import.whole);
    }
    CHECK_EQ(read, (QList<std::pair<QString, int>>{{u"server.h"_s, 2}, {u"lsp/manager.h"_s, 3}}));
}

TEST(qml_imports_of_files_and_folders_are_read)
{
    const Imports::Module module = Imports::scanQmlImports(u"import QtQuick\nimport \"components\"\nimport \"utils.js\" as Utils\n.import \"x.js\" as X\n    import \"indented.js\"\n"_s);
    QStringList sources;
    for (const Imports::Import &import : module.imports) {
        sources.append(import.source);
    }
    CHECK_EQ(sources, (QStringList{u"components"_s, u"utils.js"_s, u"x.js"_s}));
}

TEST(an_include_leads_beside_it_then_to_the_one_path_ending_so)
{
    const QHash<QString, int> files{{u"src/a.cpp"_s, 0}, {u"src/a.h"_s, 1}, {u"src/lsp/server.h"_s, 2}, {u"src/x/util.h"_s, 3}, {u"src/y/util.h"_s, 4}};
    const QHash<QString, QStringList> names = Imports::fileNames(files);
    CHECK_EQ(Imports::resolveInclude(u"src/a.cpp"_s, u"a.h"_s, files, names), std::optional<int>(1));
    CHECK_EQ(Imports::resolveInclude(u"src/a.cpp"_s, u"lsp/server.h"_s, files, names), std::optional<int>(2));
    CHECK_EQ(Imports::resolveInclude(u"tests/t.cpp"_s, u"server.h"_s, files, names), std::optional<int>(2));
    // Two files end so: which one is meant isn't known.
    CHECK_EQ(Imports::resolveInclude(u"src/a.cpp"_s, u"util.h"_s, files, names), std::nullopt);
    CHECK_EQ(Imports::resolveInclude(u"src/a.cpp"_s, u"gone.h"_s, files, names), std::nullopt);
    CHECK_EQ(Imports::resolveInclude(u"src/a.cpp"_s, u"ver.h"_s, files, names), std::nullopt); // not "server.h"
}

TEST(godot_paths_are_read_from_scripts_scenes_and_the_project)
{
    const auto sources = [](const Imports::Module &module) {
        QStringList list;
        for (const Imports::Import &import : module.imports) {
            list.append(QString(QString::number(import.line) + u' ' + import.source));
        }
        return list;
    };
    const QString script = u"extends \"res://base.gd\"\n"
                           u"const Enemy = preload(\"res://enemies/enemy.gd\")\n"
                           u"var s = load(\"sound.ogg\") # preload(\"res://old.gd\")\n"
                           u"var x = \"res://levels/\" + name\n"
                           u"var save = load(\"user://save.dat\")\n"
                           u"var tag = \"enemy.gd\"\n"_s;
    CHECK_EQ(sources(Imports::scanGodotPaths(script, true)),
             (QStringList{u"1 res://base.gd"_s, u"2 res://enemies/enemy.gd"_s, u"3 sound.ogg"_s, u"4 res://levels/"_s}));
    const QString scene = u"[gd_scene format=3]\n"
                          u"[ext_resource type=\"Script\" path=\"res://player.gd\" id=\"1\"]\n"
                          u"; [ext_resource path=\"res://old.gd\"]\n"
                          u"script = ExtResource(\"1\")\n"_s;
    CHECK_EQ(sources(Imports::scanGodotPaths(scene, false)), (QStringList{u"2 res://player.gd"_s}));
    const QString project = u"[autoload]\nGlobal=\"*res://autoload/global.gd\"\n"_s;
    CHECK_EQ(sources(Imports::scanGodotPaths(project, false)), (QStringList{u"2 res://autoload/global.gd"_s}));
}

TEST(the_sources_a_cmakelists_lists_are_read)
{
    const QString text = u"project(app VERSION 1.2.3)\n"
                         u"add_library(x STATIC\n"
                         u"    blast.cpp blast.h \"commit.cpp\"\n"
                         u"    ${CMAKE_CURRENT_SOURCE_DIR}/gen.cpp\n"
                         u"    # old.cpp\n"
                         u"    ../lsp/manager.cpp\n"
                         u")\n"
                         u"target_link_libraries(x PUBLIC Qt6::Core)\n"
                         u"qt_add_qml_module(app URI x QML_FILES ui/Main.qml)\n"_s;
    QStringList sources;
    for (const Imports::Import &import : Imports::scanBuildSources(text).imports) {
        sources.append(QString(QString::number(import.line) + u' ' + import.source));
    }
    CHECK_EQ(sources, (QStringList{u"3 blast.cpp"_s, u"3 blast.h"_s, u"3 commit.cpp"_s, u"6 ../lsp/manager.cpp"_s, u"9 ui/Main.qml"_s}));
    const QHash<QString, int> files{{u"src/blast/blast.cpp"_s, 0}, {u"src/lsp/manager.cpp"_s, 1}};
    CHECK_EQ(Imports::resolveBeside(u"src/blast/CMakeLists.txt"_s, u"blast.cpp"_s, files), std::optional<int>(0));
    CHECK_EQ(Imports::resolveBeside(u"src/blast/CMakeLists.txt"_s, u"../lsp/manager.cpp"_s, files), std::optional<int>(1));
    CHECK_EQ(Imports::resolveBeside(u"src/blast/CMakeLists.txt"_s, u"manager.cpp"_s, files), std::nullopt);
}

TEST(a_godot_path_leads_from_its_project_or_its_own_folder)
{
    const QHash<QString, int> files{{u"game/project.godot"_s, 0}, {u"game/player.gd"_s, 1}, {u"game/scenes/main.tscn"_s, 2}, {u"game/scenes/enemy.gd"_s, 3}, {u"player.gd"_s, 4}};
    // res:// is the folder of the nearest project.godot above.
    CHECK_EQ(Imports::resolveGodotPath(u"game/scenes/main.tscn"_s, u"res://player.gd"_s, files), std::optional<int>(1));
    CHECK_EQ(Imports::resolveGodotPath(u"game/scenes/main.tscn"_s, u"res://scenes/enemy.gd"_s, files), std::optional<int>(3));
    CHECK_EQ(Imports::resolveGodotPath(u"game/scenes/main.tscn"_s, u"enemy.gd"_s, files), std::optional<int>(3));
    CHECK_EQ(Imports::resolveGodotPath(u"game/scenes/main.tscn"_s, u"res://gone.gd"_s, files), std::nullopt);
    // With none above, the top.
    CHECK_EQ(Imports::resolveGodotPath(u"other/x.gd"_s, u"res://player.gd"_s, files), std::optional<int>(4));
    CHECK_EQ(Imports::resolveGodotPath(u"player.gd"_s, u"../out.gd"_s, files), std::nullopt);
}

TEST(a_qml_import_leads_to_its_file_or_folder)
{
    const QHash<QString, int> files{{u"ui/Main.qml"_s, 0}, {u"ui/utils.js"_s, 1}, {u"ui/components/B.qml"_s, 3}, {u"ui/components/A.qml"_s, 2}};
    CHECK_EQ(Imports::resolveQmlImport(u"ui/Main.qml"_s, u"utils.js"_s, files), std::optional<int>(1));
    CHECK_EQ(Imports::resolveQmlImport(u"ui/Main.qml"_s, u"components"_s, files), std::optional<int>(2));
    CHECK_EQ(Imports::resolveQmlImport(u"ui/Main.qml"_s, u"gone"_s, files), std::nullopt);
    CHECK_EQ(Imports::resolveQmlImport(u"ui/Main.qml"_s, u"../../out"_s, files), std::nullopt);
}
