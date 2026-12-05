// Tests of calledforyou.h, ported from Kognit's called_for_you.rs: one TEST
// for each of its four #[test]s, with the same inputs and results. A name
// that must be found is checked with CHECK; one that must not be, with
// CHECK_EQ against "", so a failure prints the reason it was given.

#include "calledforyou.h"

#include "check.h"

#include <QStringList>

using namespace Qt::StringLiterals;

namespace
{

// Why `name`, defined as `keyword` (inside a class or not) in the file `rel`
// holding `text`, is reached ("" when no list says it is).
QString why(const QString &rel, const QString &text, const QString &keyword, const QString &name, bool inClass)
{
    return CalledForYou::reason({rel, text, keyword, name, inClass});
}

}

TEST(test_runners_call_their_set_up_and_hooks)
{
    const QString py = u"import unittest\n"_s;
    CHECK(!why(u"tests/test_io.py"_s, py, u"def"_s, u"setUp"_s, true).isEmpty());
    CHECK(!why(u"app/checks.py"_s, py, u"def"_s, u"tearDownModule"_s, false).isEmpty());
    // pytest's names only in the files pytest collects.
    CHECK(!why(u"tests/test_io.py"_s, QString(), u"def"_s, u"setup_method"_s, true).isEmpty());
    CHECK(!why(u"tests/io_test.py"_s, QString(), u"def"_s, u"teardown_module"_s, false).isEmpty());
    CHECK_EQ(why(u"app/io.py"_s, QString(), u"def"_s, u"setup_method"_s, true), QString());
    CHECK(!why(u"conftest.py"_s, QString(), u"def"_s, u"pytest_configure"_s, false).isEmpty());
    CHECK(!why(u"tests/test_io.py"_s, QString(), u"class"_s, u"TestReading"_s, false).isEmpty());
    CHECK_EQ(why(u"app/io.py"_s, QString(), u"class"_s, u"TestReading"_s, false), QString());
    // Go: benchmarks, fuzz tests and examples, in test files only.
    CHECK(!why(u"sort_test.go"_s, QString(), u"func"_s, u"BenchmarkSort"_s, false).isEmpty());
    CHECK(!why(u"sort_test.go"_s, QString(), u"func"_s, u"FuzzParse"_s, false).isEmpty());
    CHECK(!why(u"sort_test.go"_s, QString(), u"func"_s, u"ExampleSort_reverse"_s, false).isEmpty());
    CHECK(!why(u"sort_test.go"_s, QString(), u"func"_s, u"Example"_s, false).isEmpty());
    CHECK_EQ(why(u"sort_test.go"_s, QString(), u"func"_s, u"Benchmarking"_s, false), QString());
    CHECK_EQ(why(u"sort.go"_s, QString(), u"func"_s, u"BenchmarkSort"_s, false), QString());
}

TEST(django_hooks_count_only_in_files_that_import_django)
{
    const QString django = u"from django.views.generic import ListView\n"_s;
    CHECK(!why(u"shop/views.py"_s, django, u"def"_s, u"get_queryset"_s, true).isEmpty());
    CHECK(!why(u"shop/views.py"_s, django, u"def"_s, u"get"_s, true).isEmpty());
    CHECK(!why(u"shop/forms.py"_s, django, u"def"_s, u"clean_email"_s, true).isEmpty());
    CHECK(!why(u"shop/models.py"_s, django, u"class"_s, u"Meta"_s, true).isEmpty());
    CHECK(!why(u"shop/apps.py"_s, django, u"def"_s, u"ready"_s, true).isEmpty());
    // Not a method, not in a Django file, or a bare `clean_`.
    CHECK_EQ(why(u"shop/views.py"_s, django, u"def"_s, u"get"_s, false), QString());
    CHECK_EQ(why(u"shop/cache.py"_s, u"import json\n"_s, u"def"_s, u"get_queryset"_s, true), QString());
    CHECK_EQ(why(u"shop/forms.py"_s, django, u"def"_s, u"clean_"_s, true), QString());
    CHECK_EQ(why(u"shop/views.py"_s, django, u"def"_s, u"summarise"_s, true), QString());
}

TEST(unity_messages_count_in_unity_scripts)
{
    const QString unity = u"using UnityEngine;\npublic class Player : MonoBehaviour {}\n"_s;
    CHECK(!why(u"Assets/Player.cs"_s, unity, u"void"_s, u"Update"_s, true).isEmpty());
    CHECK(!why(u"Assets/Player.cs"_s, unity, u"void"_s, u"OnTriggerEnter2D"_s, true).isEmpty());
    CHECK_EQ(why(u"Assets/Player.cs"_s, unity, u"void"_s, u"Jump"_s, true), QString());
    // A C# program that is not a Unity script.
    CHECK_EQ(why(u"src/Worker.cs"_s, u"using System;\n"_s, u"void"_s, u"Update"_s, true), QString());
}

TEST(script_lifecycle_methods_count_inside_classes)
{
    // The names not found, so a failure says which (Rust's assert! printed
    // the name).
    QStringList missed;
    const QStringList names = {
        u"connectedCallback"_s, u"formResetCallback"_s, u"render"_s, u"mounted"_s, u"ngOnInit"_s, u"firstUpdated"_s, u"toJSON"_s,
    };
    for (const QString &name : names) {
        if (why(u"src/view.ts"_s, QString(), u"function"_s, name, true).isEmpty()) {
            missed.append(name);
        }
    }
    CHECK_EQ(missed, QStringList());
    // A plain function of that name is the project's own.
    CHECK_EQ(why(u"src/view.ts"_s, QString(), u"function"_s, u"render"_s, false), QString());
    CHECK_EQ(why(u"src/view.ts"_s, QString(), u"function"_s, u"update"_s, true), QString());
}

// Not in Kognit: Godot's callbacks, from the engine's own list, for the
// classes a script extends. The cases are a Godot project's, where the map was tried.
TEST(godot_calls_its_callbacks_for_the_classes_a_script_extends)
{
    const QString node = u"extends Node\n\nfunc _ready():\n\tpass\n"_s;
    CHECK(!why(u"ui/menu.gd"_s, node, u"func"_s, u"_ready"_s, true).isEmpty());
    CHECK(!why(u"ui/menu.gd"_s, node, u"func"_s, u"_process"_s, true).isEmpty());
    // A Godot project's own `_` names are private, not the engine's: scene_view.gd's
    // `_rebuild_scene` (199 calls), and user_prefs.gd's `_save`, though
    // ResourceFormatSaver has a `_save` (a script that extends it).
    CHECK_EQ(why(u"src/render/scene_view.gd"_s, u"extends Control\n"_s, u"func"_s, u"_rebuild_scene"_s, true), QString());
    CHECK_EQ(why(u"src/core/user_prefs.gd"_s, u"class_name UserPrefs\nextends RefCounted\n"_s, u"func"_s, u"_save"_s, true), QString());
    CHECK(!why(u"io/saver.gd"_s, u"extends ResourceFormatSaver\n"_s, u"func"_s, u"_save"_s, true).isEmpty());
    // An ancestor's: Node2D is a CanvasItem, which has `_draw`; Control's
    // `_gui_input` is not Node2D's.
    CHECK(!why(u"a.gd"_s, u"extends Node2D\n"_s, u"func"_s, u"_draw"_s, true).isEmpty());
    CHECK_EQ(why(u"a.gd"_s, u"extends Node2D\n"_s, u"func"_s, u"_gui_input"_s, true), QString());
    // An inner class's, as a Godot project's start_screen.gd has (`class Front extends
    // Control:` and its `_draw`), and `class_name … extends …` on one line.
    const QString inner = u"extends Node\n\nclass Front extends Control:\n\tfunc _draw():\n\t\tpass\n"_s;
    CHECK(!why(u"src/ui/start_screen.gd"_s, inner, u"func"_s, u"_draw"_s, true).isEmpty());
    CHECK_EQ(why(u"src/ui/start_screen.gd"_s, node, u"func"_s, u"_draw"_s, true), QString());
    CHECK(!why(u"hero.gd"_s, u"class_name Hero extends CharacterBody2D\n"_s, u"func"_s, u"_physics_process"_s, true).isEmpty());
    // A script run by `godot -s`, as a Godot project's test runners are.
    CHECK(!why(u"tests/run_tests.gd"_s, u"extends SceneTree\n"_s, u"func"_s, u"_initialize"_s, true).isEmpty());
    // Object's, on any script.
    CHECK(!why(u"src/core/ledger.gd"_s, u"class_name Ledger\n"_s, u"func"_s, u"_init"_s, true).isEmpty());
    CHECK(!why(u"src/render/main.gd"_s, u"extends Control\n"_s, u"func"_s, u"_notification"_s, true).isEmpty());
    // Another script's class: what it extends can't be seen here, so any
    // class's virtual counts, and the project's own names still don't.
    const QString other = u"extends \"res://src/ui/panel.gd\"\n"_s;
    CHECK(!why(u"src/ui/map_panel.gd"_s, other, u"func"_s, u"_ready"_s, true).isEmpty());
    CHECK_EQ(why(u"src/ui/map_panel.gd"_s, other, u"func"_s, u"_rebuild_scene"_s, true), QString());
    // A signal's handler by the editor's name for one, and Kognit's scene
    // case (codemap's scenes_count_as_mentions… test).
    CHECK(!why(u"ui/menu.gd"_s, node, u"func"_s, u"_on_button_pressed"_s, true).isEmpty());
    CHECK_EQ(why(u"ui/menu.gd"_s, node, u"func"_s, u"_on_"_s, true), QString());
    CHECK_EQ(why(u"ui/menu.gd"_s, node, u"func"_s, u"used_by_scene"_s, true), QString());
    CHECK_EQ(why(u"ui/menu.gd"_s, node, u"func"_s, u"ready"_s, true), QString());
}
