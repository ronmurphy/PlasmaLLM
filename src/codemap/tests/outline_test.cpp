// Tests of outline.h: Kognit's six (outline.rs), with the same inputs and
// the same rows, then QML's, then C++ lines Kognit took for definitions
// (neither in Kognit).

#include "outline.h"

#include "check.h"

using namespace Qt::StringLiterals;

namespace Outline
{
// So a failed check prints its rows.
QDebug operator<<(QDebug debug, const Item &item)
{
    QDebugStateSaver saver(debug);
    debug.nospace() << "(" << item.line << ", " << item.depth << ", " << item.label << ")";
    return debug;
}
}

using Rows = QList<Outline::Item>;

static Rows rows(const QString &path, const QString &text)
{
    return Outline::outline(path, text);
}

TEST(markdown_headings_but_not_comments_in_code_blocks)
{
    const QString text = u"# Title\n\ntext\n\n## Part one ##\n\n```sh\n# not a heading\n```\n\n### Deeper\n#nospace\n"_s;
    CHECK_EQ(rows(u"a.md"_s, text),
             (Rows{
                 {1, 0, u"Title"_s},
                 {5, 1, u"Part one"_s},
                 {11, 2, u"Deeper"_s},
             }));
}

TEST(rust_items_with_methods_under_their_impl)
{
    const QString text = uR"(use std::fmt;

pub struct Tree<T> {
    root: T,
}

impl<T: fmt::Debug> Tree<T> {
    pub fn new(root: T) -> Self {
        Self { root }
    }

    pub(crate) async fn load(&self) {}
    const fn size() -> usize { 0 }
}

pub const LIMIT: usize = 3;
enum Kind { A }
fn helper() {}
// fn in_a_comment() {}
let fnord = 1;
)"_s;
    CHECK_EQ(rows(u"a.rs"_s, text),
             (Rows{
                 {3, 0, u"struct Tree"_s},
                 {7, 0, u"impl <T: fmt::Debug> Tree<T>"_s},
                 {8, 1, u"fn new"_s},
                 {12, 1, u"fn load"_s},
                 {13, 1, u"fn size"_s},
                 {17, 0, u"enum Kind"_s},
                 {18, 0, u"fn helper"_s},
             }));
}

TEST(other_languages_by_their_keywords)
{
    const QString py = u"class Dog:\n    def bark(self):\n        pass\n\nasync def main():\n    pass\n"_s;
    CHECK_EQ(rows(u"a.py"_s, py),
             (Rows{
                 {1, 0, u"class Dog"_s},
                 {2, 1, u"def bark"_s},
                 {5, 0, u"def main"_s},
             }));
    const QString gd = u"class_name Player\nsignal died\n\nfunc _ready():\n\tpass\n\nstatic func make() -> Player:\n\tpass\n"_s;
    CHECK_EQ(rows(u"player.gd"_s, gd),
             (Rows{
                 {1, 0, u"class_name Player"_s},
                 {2, 0, u"signal died"_s},
                 {4, 0, u"func _ready"_s},
                 {7, 0, u"func make"_s},
             }));
    const QString js = u"export default async function load(x) {}\nclass View {}\nconst a = 1;\n"_s;
    CHECK_EQ(rows(u"a.ts"_s, js),
             (Rows{
                 {1, 0, u"function load"_s},
                 {2, 0, u"class View"_s},
             }));
    const QString go = u"func (t *Tree) Walk() {}\ntype Tree struct {}\n"_s;
    CHECK_EQ(rows(u"a.go"_s, go),
             (Rows{
                 {1, 0, u"func (t *Tree) Walk"_s},
                 {2, 0, u"type Tree"_s},
             }));
    const QString sh = u"stop() {\n  true\n}\nfunction start {\n  true\n}\necho hi\n"_s;
    CHECK_EQ(rows(u"run.sh"_s, sh),
             (Rows{
                 {1, 0, u"stop()"_s},
                 {4, 0, u"function start"_s},
             }));
    const QString toml = u"name = \"x\"\n[package]\n[[bin]]\n"_s;
    CHECK_EQ(rows(u"Cargo.toml"_s, toml),
             (Rows{
                 {2, 0, u"[package]"_s},
                 {3, 0, u"[[bin]]"_s},
             }));
    // A kind with no outline, and no file at all (Rust's `None` is an
    // empty path here).
    CHECK(rows(u"a.txt"_s, u"fn x() {}"_s).isEmpty());
    CHECK(!Outline::supported(u"a.txt"_s) && !Outline::supported(QString()));
    CHECK(Outline::supported(u"a.rs"_s));
}

TEST(the_c_like_languages_by_shape_and_the_rest_by_keyword)
{
    const QString cs = uR"(namespace Shop
{
    public class Cart
    {
        public Cart(int size)
        {
        }

        [Fact] public async Task<int> TotalAsync(List<Item> items)
        {
            if (items.Count > 0) {
                return Sum(items);
            }
            var x = Compute(1);
            Console.WriteLine(x);
        }

        private int Size() => _size;
        int Declared(int x);
    }
}
)"_s;
    CHECK_EQ(rows(u"Cart.cs"_s, cs),
             (Rows{
                 {1, 0, u"namespace Shop"_s},
                 {3, 1, u"class Cart"_s},
                 {5, 2, u"Cart()"_s},
                 {9, 2, u"TotalAsync()"_s},
                 {18, 2, u"Size()"_s},
             }));
    const QString java =
        u"public class Dog extends Animal {\n    @Override public void bark() {\n        while (true) {\n        }\n    }\n    static int add(int a, int b) {\n        return a + b;\n    }\n}\n"_s;
    CHECK_EQ(rows(u"Dog.java"_s, java),
             (Rows{
                 {1, 0, u"class Dog"_s},
                 {2, 1, u"bark()"_s},
                 {6, 1, u"add()"_s},
             }));
    const QString c = u"struct point make(int x)\n{\n}\nstatic int add(int a, int b) {\n    return add2(a, b);\n}\nint proto(int x);\nvoid Tree::grow() {\n}\n"_s;
    CHECK_EQ(rows(u"a.cpp"_s, c),
             (Rows{
                 {1, 0, u"make()"_s},
                 {4, 0, u"add()"_s},
                 {8, 0, u"Tree::grow()"_s},
             }));
    const QString vb =
        u"Public Class Form1\n    Private Sub Button1_Click(sender As Object) Handles Button1.Click\n    End Sub\n    Public Shared Function Add(a As Integer) As Integer\n        Exit Function\n    End Function\nEnd Class\n"_s;
    CHECK_EQ(rows(u"Form1.vb"_s, vb),
             (Rows{
                 {1, 0, u"Class Form1"_s},
                 {2, 1, u"Sub Button1_Click"_s},
                 {4, 1, u"Function Add"_s},
             }));
    const QString ts =
        u"export const load = async (path: string) => {\n};\nconst limit = (2 + 3) * 4;\nexport class View {\n    static render(x) {\n        if (x) {\n        }\n    }\n}\ntype Id = string;\n"_s;
    CHECK_EQ(rows(u"view.ts"_s, ts),
             (Rows{
                 {1, 0, u"function load"_s},
                 {4, 0, u"class View"_s},
                 {5, 1, u"render()"_s},
                 {10, 0, u"type Id"_s},
             }));
    const QString rb = u"module Shop\n  class Cart\n    def self.build\n    end\n    def empty?\n    end\n  end\nend\n"_s;
    CHECK_EQ(rows(u"cart.rb"_s, rb),
             (Rows{
                 {1, 0, u"module Shop"_s},
                 {2, 1, u"class Cart"_s},
                 {3, 2, u"def build"_s},
                 {5, 2, u"def empty?"_s},
             }));
    CHECK_EQ(rows(u"a.kt"_s,
                  u"class Cart {\n    private fun total(): Int {\n    }\n}\nenum class Rule { ALLOW, BLOCK }\ninline fun <T> pick(x: T): T = x\nprivate companion object {\n"_s),
             (Rows{
                 {1, 0, u"class Cart"_s},
                 {2, 1, u"fun total"_s},
                 {5, 0, u"class Rule"_s},
                 {6, 0, u"fun pick"_s},
                 // Not in Kognit, which leaves the companion object out
                 // (see kotlin_companion_objects).
                 {7, 0, u"object Companion"_s},
             }));
    CHECK_EQ(rows(u"a.swift"_s, u"struct Cart {\n    mutating func add(_ x: Int) {\n    }\n}\n"_s),
             (Rows{
                 {1, 0, u"struct Cart"_s},
                 {2, 1, u"func add"_s},
             }));
    CHECK_EQ(rows(u"a.lua"_s, u"local function helper(x)\nend\nfunction M.run(x)\nend\n"_s),
             (Rows{
                 {1, 0, u"function helper"_s},
                 {3, 0, u"function M.run"_s},
             }));
    CHECK_EQ(rows(u"a.php"_s, u"class Cart {\n    public static function total($x) {\n    }\n}\n"_s),
             (Rows{
                 {1, 0, u"class Cart"_s},
                 {2, 1, u"function total"_s},
             }));
}

TEST(javascript_in_its_older_and_newer_forms)
{
    // Two-space indentation, as most JavaScript has: a method is one level
    // in, not level with its class.
    const QString js = uR"js(class Combat {
  async start(enemies) {
    setTimeout(() => {
      this.tick();
    }, 10);
    if (enemies.length) {
    }
    list.forEach(function (e) {
    });
  }
  tick = () => {
  };
}
const api = {
  load: function (path) {
  },
  save: async (path) => {
  },
  scale: (2 + 3) * 4,
};
Combat.prototype.stop = function () {
};
window.combat = (x) => {
};
module.exports.helper = function (x) {
};
window.Bridge = class Bridge {
};
window.name = "x";
const shown = pick === 'all' ? owned : (sets.find(b => b.id === pick) || {}).mine;
const total = (a + b) * list.map(x => x.n).length;
const twice = x => x * 2;
export function* walk(tree) {
}
export default class extends Combat {
}
class Circle {
  area() { return 3 * this.r; }
  grow(by: number): void { this.r += by; }
}
interface Options {
  onDone: (ok: boolean) => void,
  count: () => number;
  load: (path: string) => Promise<string>
}
)js"_s;
    CHECK_EQ(rows(u"combat.js"_s, js),
             (Rows{
                 {1, 0, u"class Combat"_s},
                 {2, 1, u"start()"_s},
                 {11, 1, u"tick()"_s},
                 {15, 1, u"load()"_s},
                 {17, 1, u"save()"_s},
                 {21, 0, u"Combat.stop()"_s},
                 {23, 0, u"window.combat()"_s},
                 {25, 0, u"exports.helper()"_s},
                 {27, 0, u"class Bridge"_s},
                 {32, 0, u"function twice"_s},
                 // A generator, and methods written on one line.
                 {33, 0, u"function walk"_s},
                 {37, 0, u"class Circle"_s},
                 {38, 1, u"area()"_s},
                 {39, 1, u"grow()"_s},
                 // The functions' types inside it are not functions.
                 {41, 0, u"interface Options"_s},
             }));
}

TEST(the_current_row_is_the_last_one_at_or_above_the_cursor)
{
    // Rust's `None` is -1 here.
    const Rows items = Outline::outline(u"a.md"_s, u"# A\n\n## B\ntext\n## C\n"_s);
    CHECK_EQ(Outline::current(items, 1), 0);
    CHECK_EQ(Outline::current(items, 4), 1);
    CHECK_EQ(Outline::current(items, 99), 2);
    CHECK_EQ(Outline::current({}, 3), -1);
}

// QML, from PlasmaLLM's own package/contents/ui/TodoRow.qml (shortened):
// its id, properties, signal and function, and its objects with ids; not its
// bindings, handlers, or objects without an id.
TEST(qml_from_plasmallms_todo_row)
{
    const QString text = uR"(import QtQuick
import org.kde.kirigami as Kirigami

// One row of the to-do list.
Item {
    id: row

    required property int index
    required property TodoList list

    // What went wrong, or "" (the list's methods return it).
    signal reported(string message)

    property bool ticked: false
    readonly property bool shownDone: done || ticked
    onDoneChanged: ticked = false

    function startEditing() {
        editor.text = row.text;
        editing = true;
    }

    implicitHeight: heading ? headingLabel.implicitHeight : itemRow.implicitHeight + Kirigami.Units.smallSpacing

    HoverHandler {
        id: hover
    }

    PC3.CheckBox {
        checked: row.shownDone
        onToggled: {
            const message = row.list.setDone(row.index, checked);
            checked = Qt.binding(() => row.shownDone);
        }
    }
}
)"_s;
    // An id goes at its object's depth, so what the object holds is drawn
    // under it.
    CHECK_EQ(rows(u"TodoRow.qml"_s, text),
             (Rows{
                 {6, 0, u"id row"_s},
                 {8, 1, u"property index"_s},
                 {9, 1, u"property list"_s},
                 {12, 1, u"signal reported"_s},
                 {14, 1, u"property ticked"_s},
                 {15, 1, u"property shownDone"_s},
                 {18, 1, u"function startEditing"_s},
                 {26, 1, u"id hover"_s},
             }));
}

// The rest of QML's definitions, and the lines that look like them but
// aren't: `id: x,` in a JavaScript object, an animation's `property:`
// binding, a handler.
TEST(qml_components_enums_aliases_and_what_is_left_out)
{
    const QString text = uR"(pragma Singleton
import QtQuick

QtObject {
    id: theme
    enum Size { Small, Large }
    default property alias content: box.data
    property list<Item> rows
    property Kirigami.Action act // the menu's
    property var agents: [
        { id: "all", name: "Every agent" },
    ]
    signal changed
    component Chip: Rectangle {
        id: chip
        required property string label
        function show(x: int): bool {
            const item = {
                id: x,
                name: label
            };
            return true;
        }
        onClicked: show(1)
        NumberAnimation {
            property: "opacity"
        }
    }
    // property of the theme
}
)"_s;
    CHECK_EQ(rows(u"Theme.qml"_s, text),
             (Rows{
                 {5, 0, u"id theme"_s},
                 {6, 1, u"enum Size"_s},
                 {7, 1, u"property content"_s},
                 {8, 1, u"property rows"_s},
                 {9, 1, u"property act"_s},
                 {10, 1, u"property agents"_s},
                 {13, 1, u"signal changed"_s},
                 {14, 1, u"component Chip"_s},
                 {15, 1, u"id chip"_s},
                 {16, 2, u"property label"_s},
                 {17, 2, u"function show"_s},
             }));
    // Prose that starts like a property (in a string, say) is not one.
    CHECK(rows(u"a.qml"_s, u"property of the theme, as said\nid: the one\n"_s).isEmpty());
}

// Not in Kognit's tests: how a comment starts in each kind, which the code
// map reads only for code, and QML among it.
TEST(code_comments_by_kind)
{
    CHECK_EQ(Outline::codeComment(u"ui/Main.qml"_s), u"//"_s);
    CHECK_EQ(Outline::codeComment(u"src/Shell.kt"_s), u"//"_s);
    CHECK_EQ(Outline::codeComment(u"tools/run.sh"_s), u"#"_s);
    CHECK_EQ(Outline::codeComment(u"a.lua"_s), u"--"_s);
    CHECK_EQ(Outline::codeComment(u"Form1.VB"_s), u"'"_s);
    // Headings and tables, not code.
    CHECK(Outline::codeComment(u"README.md"_s).isEmpty());
    CHECK(Outline::codeComment(u"Cargo.toml"_s).isEmpty());
    // The extension in any letter case; a hidden file's name is not one.
    CHECK(Outline::supported(u"ui/Main.QML"_s));
    CHECK(!Outline::supported(u"ui/.qml"_s));
    CHECK(Outline::supported(u"ui/.hidden.qml"_s));
}

// Not in Kognit, which took lines 2, 3, 6, 9, 13 and 17 for definitions
// (QObject(), m_timer(), QString(), check(), first(), size()): a line that
// starts with an operator goes on from the line above, or is a block
// comment's.
TEST(cpp_lines_that_go_on_from_the_line_above)
{
    const QString text = uR"(Foo::Foo(QObject *parent)
    : QObject(parent)
    , m_timer(new QTimer(this))
{
    qDebug() << u"start"_s
             << QString()
             << describe(m_timer);
    if (ready
        && check(m_timer)
        || fallback()) {
    }
    const int size = ready
        ? first(m_timer)
        : second(m_timer);
}
/*
 * Returns the size (in bytes)
 */
)"_s;
    CHECK_EQ(rows(u"foo.cpp"_s, text), (Rows{{1, 0, u"Foo::Foo()"_s}}));
}

// Not in Kognit, which took lines 3, 6 and 8 for definitions: a call with
// nothing in front, whose last argument is a lambda, ends in `{` as a
// definition does. Its arguments tell it apart.
TEST(cpp_calls_that_end_in_a_lambda)
{
    const QString text = uR"(void Map::sort()
{
    std::stable_sort(defs.begin() + first, defs.end(), [](const Def &a, const Def &b) {
        return a.line < b.line;
    });
    QObject::connect(timer, &QTimer::timeout, this, [this] {
    });
    QTimer::singleShot(0, this, [this]() {
    });
}
)"_s;
    CHECK_EQ(rows(u"map.cpp"_s, text), (Rows{{1, 0, u"Map::sort()"_s}}));
}

// Not in Kognit, which took lines 3 and 5 for definitions: a call on what a
// call gave is not a trailing return type.
TEST(cpp_a_call_chain_is_not_a_trailing_return_type)
{
    const QString text = uR"(void Session::run()
{
    QThreadPool::globalInstance()->start([=]() {
    });
    Registry::instance().add(u"x"_s, [] {
    });
}
auto Session::size() const -> qsizetype {
}
auto make() -> decltype(build(1)) {
}
)"_s;
    CHECK_EQ(rows(u"session.cpp"_s, text),
             (Rows{
                 {1, 0, u"Session::run()"_s},
                 {8, 0, u"Session::size()"_s},
                 {10, 0, u"make()"_s},
             }));
}

// Real definitions stay found: a constructor with its initializers below, a
// destructor, `const override`, a trailing return type, and a definition
// with its return type on the line above. Not in Kognit: the destructor
// written in its class (line 14), which Kognit left out as it has nothing in
// front; and the initializer on line 2, which Kognit took for QObject().
TEST(cpp_definitions_still_found)
{
    const QString text = uR"(Foo::Foo(QObject *parent)
    : QObject(parent)
{
}
Foo::~Foo()
{
}
void X::y() const override {
}
auto f() -> int {
}
class Item
{
    ~Item() {
    }
    explicit Item(int size)
    {
    }
};
void
Tree::grow(const QString &name, int (*pick)(int), ...)
{
}
)"_s;
    CHECK_EQ(rows(u"item.cpp"_s, text),
             (Rows{
                 {1, 0, u"Foo::Foo()"_s},
                 {5, 0, u"Foo::~Foo()"_s},
                 {8, 0, u"X::y()"_s},
                 {10, 0, u"f()"_s},
                 {12, 0, u"class Item"_s},
                 {14, 1, u"~Item()"_s},
                 {16, 1, u"Item()"_s},
                 {21, 0, u"Tree::grow()"_s},
             }));
}

// Not in Kognit, which listed only line 12 here: a method whose line ends
// with qualifiers, its brace on the next line, as Qt and KDE write one.
// Lines 1 and 3 are PlasmaLLM's (agentsession.cpp, agentinspector.cpp).
TEST(cpp_methods_ending_with_qualifiers)
{
    const QString text = uR"(QString AgentSession::effectiveCwd() const
{
int AgentInspector::Read::indexOf(const QString &id) const
{
    void paint(QPainter *painter) override
    {
    bool event(QEvent *e) const override
    QSize size()const
    void swap(Tree &other) noexcept
    int count() const noexcept
    void done() final
int Backend::count() const {
    bool isConst
    if (ready) const
    run(x) const
}
)"_s;
    CHECK_EQ(rows(u"session.cpp"_s, text),
             (Rows{
                 {1, 0, u"AgentSession::effectiveCwd()"_s},
                 {3, 0, u"AgentInspector::Read::indexOf()"_s},
                 {5, 1, u"paint()"_s},
                 {7, 1, u"event()"_s},
                 {8, 1, u"size()"_s},
                 {9, 1, u"swap()"_s},
                 {10, 1, u"count()"_s},
                 {11, 1, u"done()"_s},
                 {12, 0, u"Backend::count()"_s},
             }));
}

// Not in Kognit, which listed none of these: a pointer or reference return
// type written against the name. All but the last two lines are
// PlasmaLLM's (agentinspector.cpp, phonehost.h, pixelsprites.cpp twice,
// agentsession.cpp); `**` works too, and a lone `*` or `&` names nothing.
TEST(cpp_pointer_and_reference_return_types)
{
    const QString text = uR"(QQuickWindow *AgentInspector::mainWindow() const
{
    AgentSession *session() const
const PixelSprites::Section *PixelSprites::poseOf(const QString &pose) const
const QStringList &PixelSprites::frameOf(const QString &key, const Grid &grid, const Moment &moment) const
PhoneHost *AgentSession::phoneHost() const
static char **split(const char *text) {
    int * (x) {
)"_s;
    CHECK_EQ(rows(u"inspector.cpp"_s, text),
             (Rows{
                 {1, 0, u"AgentInspector::mainWindow()"_s},
                 {3, 1, u"session()"_s},
                 {4, 0, u"PixelSprites::poseOf()"_s},
                 {5, 0, u"PixelSprites::frameOf()"_s},
                 {6, 0, u"AgentSession::phoneHost()"_s},
                 {7, 0, u"split()"_s},
             }));
}

// Not in Kognit, which listed none of these (found while building
// blast_radius): a comment after the `)`, parameters wrapped onto the lines
// below (a comment line among them too), and a body on the same line. What
// only looks like them stays out: wrapped calls and declarations, a call
// ending in a lambda, and a `//` or `'` inside a default value.
TEST(cpp_comments_wrapped_parameters_and_bodies_on_the_line)
{
    const QString text = uR"(void Server::a(int x) // why
{
}
void Server::b(int x, /* the first */
               int y) const
{
}
int Server::c() const { return 0; }
QString Server::d(
    const QString &path, // where
    // a comment line
    int tries = 3)
{
}
class Item
{
    int count() const { return m_count; }
    Item(int a) : m_a(a) {}
    void load(const QString &path,
              int tries = 3);
    auto size() const -> int { return 1; }
};
void Server::e(const QString &s = u"//"_s, char c = '(') /* done */
{
    QObject::connect(m_peer, &Peer::closed,
                     this, &Server::stop);
    QTimer::singleShot(0, this, [this]() { run(); });
    describe(a,
             b);
    emit changed(a,
                 b);
}
)"_s;
    CHECK_EQ(rows(u"server.cpp"_s, text),
             (Rows{
                 {1, 0, u"Server::a()"_s},
                 {4, 0, u"Server::b()"_s},
                 {8, 0, u"Server::c()"_s},
                 {9, 0, u"Server::d()"_s},
                 {15, 0, u"class Item"_s},
                 {17, 1, u"count()"_s},
                 {18, 1, u"Item()"_s},
                 {21, 1, u"size()"_s},
                 {23, 0, u"Server::e()"_s},
             }));
}

// Not in Kognit, which listed only lines 1, 17 and 20 here: GDScript's
// top-level constants and variables, `static var` listed as `var` (as
// `static func` is as `func`). From a Godot project's src/core/user_prefs.gd, shortened;
// the function's own `var` (line 21, from line 66 there) is left out.
TEST(gdscript_constants_and_variables_at_the_top_level)
{
    const QString text = u"class_name UserPrefs\n"
                         u"extends RefCounted\n"
                         u"\n"
                         u"const LIGHT := &\"light\"\n"
                         u"const DARK := &\"dark\"\n"
                         u"const MODES := [LIGHT, DARK]\n"
                         u"## Seconds a refresh waits while idle.\n"
                         u"const DELAYS := {&\"slow\": 3.0, &\"normal\": 2.0, &\"fast\": 1.0}\n"
                         u"const FIRST_DELAY := 1.5\n"
                         u"\n"
                         u"const CHOICES := [[LIGHT, &\"normal\"], [DARK, &\"slow\"], [DARK, &\"normal\"],\n"
                         u"\t[DARK, &\"fast\"]]\n"
                         u"\n"
                         u"static var _chosen: StringName = LIGHT\n"
                         u"static var _compact := false\n"
                         u"\n"
                         u"static func compact_chosen() -> bool:\n"
                         u"\treturn _compact\n"
                         u"\n"
                         u"static func choose_compact(on: bool) -> void:\n"
                         u"\tvar w := word.strip_edges().to_lower().replace(\"_\", \"-\")\n"
                         u"\t_compact = on\n"_s;
    CHECK_EQ(rows(u"user_prefs.gd"_s, text),
             (Rows{
                 {1, 0, u"class_name UserPrefs"_s},
                 {4, 0, u"const LIGHT"_s},
                 {5, 0, u"const DARK"_s},
                 {6, 0, u"const MODES"_s},
                 {8, 0, u"const DELAYS"_s},
                 {9, 0, u"const FIRST_DELAY"_s},
                 {11, 0, u"const CHOICES"_s},
                 {14, 0, u"var _chosen"_s},
                 {15, 0, u"var _compact"_s},
                 {17, 0, u"func compact_chosen"_s},
                 {20, 0, u"func choose_compact"_s},
             }));
}

// Not in Kognit, which listed lines 1, 4, 6 and 18 here (the signal and the
// enum were listed already): variables behind annotations, and one with a
// getter. From a Godot project's src/render/cell_grid.gd, with line 13 from main.gd and
// line 16 from mixer.gd; the `var` in `_draw` (line 19) is left out.
TEST(gdscript_exported_and_onready_variables)
{
    const QString text = u"class_name CellGrid\n"
                         u"extends Control\n"
                         u"\n"
                         u"signal cell_clicked(cell: Vector2i)\n"
                         u"\n"
                         u"enum BorderStyle {\n"
                         u"\tLINE,   ## procedural single-line box drawing -- always connects\n"
                         u"\tSOLID,  ## filled blocks, heavier and bolder\n"
                         u"}\n"
                         u"\n"
                         u"@export var cell_size: int = 18\n"
                         u"@export var font: Font\n"
                         u"@onready var grid: CellGrid = $Grid\n"
                         u"var render_theme: RenderTheme:\n"
                         u"\tget: return RenderTheme.active()\n"
                         u"var muted := false\n"
                         u"\n"
                         u"func _draw() -> void:\n"
                         u"\tvar map := state.map\n"
                         u"\tif map != _last_map:\n"
                         u"\t\t_last_map = map\n"_s;
    CHECK_EQ(rows(u"cell_grid.gd"_s, text),
             (Rows{
                 {1, 0, u"class_name CellGrid"_s},
                 {4, 0, u"signal cell_clicked"_s},
                 {6, 0, u"enum BorderStyle"_s},
                 {11, 0, u"var cell_size"_s},
                 {12, 0, u"var font"_s},
                 {13, 0, u"var grid"_s},
                 {14, 0, u"var render_theme"_s},
                 {16, 0, u"var muted"_s},
                 {18, 0, u"func _draw"_s},
             }));
    // Annotations the project doesn't use: with arguments, and on a line of their
    // own (which stand for nothing). Prose in a string isn't a variable.
    const QString more = u"@tool\n"
                         u"@export_group(\"Look\")\n"
                         u"@export_range(0, 100, 1, \"or_greater\") var volume: int = 50\n"
                         u"@export_enum(\"Slow\", \"Fast\") var pace: String\n"
                         u"@export @onready var both = $Both\n"
                         u"var x setget set_x\n"
                         u"var names are short here\n"
                         u"const 3D := 1\n"_s;
    CHECK_EQ(rows(u"more.gd"_s, more),
             (Rows{
                 {3, 0, u"var volume"_s},
                 {4, 0, u"var pace"_s},
                 {5, 0, u"var both"_s},
                 {6, 0, u"var x"_s},
             }));
}

// Not in Kognit, which listed only lines 7 and 21 here, and the second
// file's line 2: `fun interface` is an interface, its method goes under it,
// and the companion object is a row of its own. From DroidACP's
// ui/Common.kt (line 18 left out) and core/chat/AgentController.kt.
TEST(kotlin_fun_interfaces)
{
    const QString text = u"/** Turns base64 image data from the agent into something Compose can draw. */\n"
                         u"fun interface ImageDecoder {\n"
                         u"    /**\n"
                         u"     * [base64] as a bitmap at most [maxEdge] pixels on its long side, shrunk by halves as it's\n"
                         u"     * read (a 50 MP photo at full size would be 200 MB), or null if it can't be read.\n"
                         u"     */\n"
                         u"    fun decode(base64: String, maxEdge: Int): ImageBitmap?\n"
                         u"\n"
                         u"    companion object {\n"
                         u"        /** In the chat, at most 320 dp high: enough for a tablet's column. */\n"
                         u"        const val IN_CHAT = 1536\n"
                         u"\n"
                         u"        /** Full screen, to zoom into. */\n"
                         u"        const val FULL_SCREEN = 4096\n"
                         u"    }\n"
                         u"}\n"
                         u"\n"
                         u"val LocalImageDecoder = compositionLocalOf { ImageDecoder { _, _ -> null } }\n"
                         u"\n"
                         u"/** An image the user picked to send with the next message. */\n"
                         u"data class PickedImage(val data: String)\n"_s;
    CHECK_EQ(rows(u"Common.kt"_s, text),
             (Rows{
                 {2, 0, u"interface ImageDecoder"_s},
                 {7, 1, u"fun decode"_s},
                 {9, 1, u"object Companion"_s},
                 {18, 0, u"val LocalImageDecoder"_s},
                 {21, 0, u"class PickedImage"_s},
             }));
    CHECK_EQ(rows(u"AgentController.kt"_s, u"fun interface TransportFactory {\n    fun create(profile: Profile, listener: TransportListener): Transport\n}\n"_s),
             (Rows{
                 {1, 0, u"interface TransportFactory"_s},
                 {2, 1, u"fun create"_s},
             }));
}

// Not in Kognit, which listed lines 1, 3, 9 and 11 here, with 3 and 9 as
// `fun List` and `fun Map`: a receiver's `?` and type arguments are
// dropped, so the map can take the owner from the label, and type
// parameters may hold their own.
// Line 5 is from DroidACP's core/rpc/JsonExt.kt.
TEST(kotlin_receivers_with_a_question_mark_or_type_arguments)
{
    const QString text = u"fun JsonObject.has(key: String): Boolean = this[key] != null && this[key] !is JsonNull\n"
                         u"\n"
                         u"fun <T> List<T>.second(): T = this[1]\n"
                         u"\n"
                         u"fun JsonElement?.pretty(): String? = when (this) {\n"
                         u"    null, is JsonNull -> null\n"
                         u"    else -> prettyJson.encodeToString(JsonElement.serializer(), this)\n"
                         u"}\n"
                         u"fun <K, V> Map<K, List<V>>?.flat(): List<V> = this?.values?.flatten().orEmpty()\n"
                         u"fun <T : Comparable<T>> List<T>.lowest(): T? = minOrNull()\n"
                         u"inline fun <reified T : Any> Bundle.read(key: String): T? = get(key) as? T\n"_s;
    CHECK_EQ(rows(u"JsonExt.kt"_s, text),
             (Rows{
                 {1, 0, u"fun JsonObject.has"_s},
                 {3, 0, u"fun List.second"_s},
                 {5, 0, u"fun JsonElement.pretty"_s},
                 {9, 0, u"fun Map.flat"_s},
                 {10, 0, u"fun List.lowest"_s},
                 {11, 0, u"fun Bundle.read"_s},
             }));
}

// Not in Kognit, which put `phaseOf` (line 15) under `Section` here and left
// the companion object out. Cut down from DroidACP's
// core/people/PixelPeople.kt.
TEST(kotlin_companion_objects)
{
    const QString text = u"class PixelPeople private constructor(val people: List<Person>) {\n"
                         u"    private class Blink(val closedMs: Long, val everyMs: Long, val eyes: Set<String>)\n"
                         u"\n"
                         u"    private class Section(val kind: String, val name: String, val args: List<String>) {\n"
                         u"        val lines = mutableListOf<List<String>>()\n"
                         u"\n"
                         u"        fun word(key: String): String? = lines.firstOrNull { it.first() == key }?.getOrNull(1)\n"
                         u"    }\n"
                         u"\n"
                         u"    companion object {\n"
                         u"        const val SIZE = 32\n"
                         u"        const val IDLE_POSE = \"sleep\"\n"
                         u"\n"
                         u"        /** fnv1a32 of [id]'s UTF-8, unsigned: a person's [moment] phase, the same in every app. */\n"
                         u"        fun phaseOf(id: String): Long {\n"
                         u"            var h = 0x811c9dc5L\n"
                         u"            return h\n"
                         u"        }\n"
                         u"    }\n"
                         u"}\n"_s;
    CHECK_EQ(rows(u"PixelPeople.kt"_s, text),
             (Rows{
                 {1, 0, u"class PixelPeople"_s},
                 {2, 1, u"class Blink"_s},
                 {4, 1, u"class Section"_s},
                 {7, 2, u"fun word"_s},
                 {10, 1, u"object Companion"_s},
                 {15, 2, u"fun phaseOf"_s},
             }));
    // A named one, one with a supertype, one written on one line, and
    // `companion` that isn't one.
    const QString more = u"class A {\n"
                         u"    private companion object Factory : Maker<A> {\n"
                         u"    }\n"
                         u"}\n"
                         u"class B {\n"
                         u"    companion object : Maker<B> {\n"
                         u"    }\n"
                         u"}\n"
                         u"class C {\n"
                         u"    companion object { const val MAX = 5 }\n"
                         u"    companion objects are written like this\n"
                         u"}\n"_s;
    CHECK_EQ(rows(u"more.kt"_s, more),
             (Rows{
                 {1, 0, u"class A"_s},
                 {2, 1, u"object Factory"_s},
                 {5, 0, u"class B"_s},
                 {6, 1, u"object Companion"_s},
                 {9, 0, u"class C"_s},
                 {10, 1, u"object Companion"_s},
             }));
}

// Not in Kognit, which listed only line 5 here: `val` and `var` at the top
// level, behind modifiers and annotations, and a function behind an
// annotation. Lines from DroidACP's core/agent/ShellTool.kt,
// core/people/Activity.kt and ui/Composer.kt, TabDesk's helper/AdbLink.kt,
// customize/AgentPage.kt and icons/IconStyles.kt, and a build.gradle.kts.
TEST(kotlin_values_at_the_top_level_and_annotations)
{
    const QString text = u"private const val DEFAULT_TIMEOUT_MS = 120_000L\n"
                         u"internal const val ADB_CONNECT = \"_adb-tls-connect._tcp\"\n"
                         u"private var allowedQuery = \"\"\n"
                         u"private val Amber = Color(0xFFE0A030)\n"
                         u"object IconStyles {\n"
                         u"    @Volatile private var roleCache: Map<String, String>? = null\n"
                         u"    val all = listOf(\"plain\")\n"
                         u"    @Synchronized fun tile(size: Int): Path {\n"
                         u"        val path = Path()\n"
                         u"        return path\n"
                         u"    }\n"
                         u"}\n"
                         u"val ChatState.activity: String\n"
                         u"    get() = \"stopped\"\n"
                         u"val releaseKey = Properties().apply {\n"
                         u"}\n"
                         u"@Suppress(\"UNCHECKED_CAST\") val cache by lazy { HashMap<String, Any>() }\n"
                         u"@file:JvmName(\"Shell\")\n"
                         u"val (first, second) = pair\n"
                         u"val is the word for a value\n"
                         u"lateinit var started: Instant\n"_s;
    CHECK_EQ(rows(u"ShellTool.kt"_s, text),
             (Rows{
                 {1, 0, u"val DEFAULT_TIMEOUT_MS"_s},
                 {2, 0, u"val ADB_CONNECT"_s},
                 {3, 0, u"var allowedQuery"_s},
                 {4, 0, u"val Amber"_s},
                 {5, 0, u"object IconStyles"_s},
                 {8, 1, u"fun tile"_s},
                 {13, 0, u"val ChatState.activity"_s},
                 {15, 0, u"val releaseKey"_s},
                 {17, 0, u"val cache"_s},
                 {21, 0, u"var started"_s},
             }));
}

// Not in Kognit, which listed every line here but 7 and 9 (line 8 as
// `class AgentSession`): a `class`, `struct` or `enum` line ending in `;`
// declares a type defined elsewhere, as does `friend class`. A one-line
// definition still counts. Lines 1 and 2 are from PlasmaLLM's
// src/screenshots.h, 3 to 5 from libc's and Clang's headers.
TEST(cpp_forward_declarations_are_not_definitions)
{
    const QString text = uR"(class QObject;
class QQuickItem; // drawn by Screenshots::grab
struct termios;
enum class Group;
enum TokenKind : unsigned short;
class Session : public QObject
{
    friend class AgentSession;
};
struct Size { int w; int h; };
enum Kind { A, B };
)"_s;
    CHECK_EQ(rows(u"screenshots.h"_s, text),
             (Rows{
                 {6, 0, u"class Session"_s},
                 {10, 0, u"struct Size"_s},
                 {11, 0, u"enum Kind"_s},
             }));
    // C#'s file-scoped namespace and positional record end in `;` too, and
    // define one.
    CHECK_EQ(rows(u"Shop.cs"_s, u"namespace Shop;\npublic record Point(int X, int Y);\n"_s),
             (Rows{
                 {1, 0, u"namespace Shop"_s},
                 {2, 0, u"record Point"_s},
             }));
}

// Not in Kognit, which also listed lines 4 and 9 here: the lines inside a
// raw string are text. Lines 1 to 6 are cut down from this file, whose
// C++ in raw strings made `X::y` a function with 89 uses; lines 8 to 10
// are shaped like PlasmaLLM's src/phonetablet.cpp. A `'` between digits, a
// raw string in a comment and `R\"(` in a plain string open none.
TEST(cpp_raw_strings_are_text)
{
    const QString text = uR"text(TEST(cpp_definitions_still_found)
{
    const QString text = uR"(Foo::Foo(QObject *parent)
void X::y() const override {
}
)"_s;
}
const char ToolList[] = R"json([
struct NotAStruct {
])json";
void Tool::after()
{
    const int big = 1'000'000; // R"( in a comment
    const QString s = u"R\"("_s;
}
void Tool::last()
{
}
)text"_s;
    CHECK_EQ(rows(u"tests.cpp"_s, text),
             (Rows{
                 {11, 0, u"Tool::after()"_s},
                 {16, 0, u"Tool::last()"_s},
             }));
    // A raw string that never ends was misread: its lines are code after
    // all, as Kognit reads them.
    CHECK_EQ(rows(u"unclosed.cpp"_s, uR"text(const char *bad = R"(never closed
void Tool::after()
{
}
)text"_s), (Rows{{2, 0, u"Tool::after()"_s}}));
}

// Not in Kognit, which also listed lines 6 and 17 here, with `moveTo` at
// depth 2: the lines inside a `"""` or `'''` string are text, and they
// don't count when finding how far a level is indented (here the
// docstring's two spaces made it two, not four).
TEST(python_triple_quoted_strings_are_text)
{
    const QString text = uR"py(class Pen:
    """Draws a path.

  Indented by two, as some docstrings are:

  def draw(pen):
      pen.moveTo((0, 0))
    """

    def moveTo(self, pt):
        s = '''one line'''
        t = "a \"\"\" b"
        return pt

def help():
    r'''Raw, with \''' inside.
class NotAClass:
    '''
    pass
)py"_s;
    CHECK_EQ(rows(u"pen.py"_s, text),
             (Rows{
                 {1, 0, u"class Pen"_s},
                 {10, 1, u"def moveTo"_s},
                 {15, 0, u"def help"_s},
             }));
}

// Not in Kognit, which also listed lines 2, 6 and 13 here: the lines inside
// a template literal are text, but those inside its `${…}` are code. A
// regular expression, a comment or a template on one line holding a
// backquote opens none.
TEST(javascript_template_literals_are_text)
{
    const QString text = uR"js(const page = `
function notCode() {
  ${items.map(item => {
    return `<li>${item}</li>`;
  }).join("")}
class NotAClass {
`;
function real() {
  const re = /[`"']/g;
  return x / 2 / y;
}
const css = `a { color: red; }
function alsoNotCode() {}`;
class Real {
  method() {
    return `one line ${a + `nested`}`;
  }
}
// a lone ` in a comment
/* and ` here */
function last() {}
)js"_s;
    CHECK_EQ(rows(u"page.js"_s, text),
             (Rows{
                 {8, 0, u"function real"_s},
                 {14, 0, u"class Real"_s},
                 {15, 1, u"method()"_s},
                 {21, 0, u"function last"_s},
             }));
    // A template literal that never ends was misread.
    CHECK_EQ(rows(u"unclosed.js"_s, uR"js(function before() {}
const bad = `never closed
function after() {}
class AlsoAfter {}
)js"_s),
             (Rows{
                 {1, 0, u"function before"_s},
                 {3, 0, u"function after"_s},
                 {4, 0, u"class AlsoAfter"_s},
             }));
}

// Not in Kognit, which listed only line 1 here: names in backquotes, as
// tests are often named (also after a receiver), and `typealias`. Not a
// backquoted name that nothing calls (line 8), nor prose (line 12).
TEST(kotlin_backquoted_names_and_type_aliases)
{
    const QString text = uR"(class AgentControllerTest {
    @Test
    fun `a cancelled prompt ends the turn`() = runTest {
    }

    @Test fun `is`() {}
    fun JsonObject.`has key`(key: String) = key in this
    fun `not called` = 1
}
typealias Handler = (String) -> Unit
private typealias Table<T> = Map<String, T>
typealias is a word in prose
)"_s;
    CHECK_EQ(rows(u"AgentControllerTest.kt"_s, text),
             (Rows{
                 {1, 0, u"class AgentControllerTest"_s},
                 {3, 1, u"fun `a cancelled prompt ends the turn`"_s},
                 {6, 1, u"fun `is`"_s},
                 {7, 1, u"fun JsonObject.`has key`"_s},
                 {10, 0, u"typealias Handler"_s},
                 {11, 0, u"typealias Table"_s},
             }));
}

// Not in Kognit, which listed lines 1, 5, 7, 12, 19 and 24 here: `var` and
// `const` in an inner class, at the class's own level, with annotations and
// `static` (line 22 too, after a method). Not a function's own variables
// (lines 20 and 25), and a comment at the left edge doesn't end the class.
// Lines 5 to 7 are from a Godot project's src/ui/start_screen.gd, 12 to 19 cut down
// from tools/probes/live_check.gd. (Line 10 is a top-level variable, as in
// gdscript_constants_and_variables_at_the_top_level.)
TEST(gdscript_variables_of_an_inner_class)
{
    const QString text = u"class_name StartScreen\n"
                         u"extends Control\n"
                         u"\n"
                         u"## The menu is drawn by a child above the backdrop.\n"
                         u"class Front extends Control:\n"
                         u"\tvar start: StartScreen\n"
                         u"\tfunc _draw() -> void:\n"
                         u"\t\tstart._paint(self)\n"
                         u"\n"
                         u"var _front: Front\n"
                         u"\n"
                         u"class KeyStrip extends Control:\n"
                         u"\tconst SIZE := 18\n"
                         u"\tconst GAP := 6.0\n"
                         u"\t@export var font: Font\n"
                         u"# A comment at the left edge doesn't end the class.\n"
                         u"\tstatic var items: Array = []\n"
                         u"\n"
                         u"\tfunc set_items(list: Array) -> void:\n"
                         u"\t\tvar copy := list.duplicate()\n"
                         u"\t\titems = copy\n"
                         u"\tvar after_a_function := 0\n"
                         u"\n"
                         u"func _enter_tree() -> void:\n"
                         u"\tvar local := 1\n"_s;
    CHECK_EQ(rows(u"start_screen.gd"_s, text),
             (Rows{
                 {1, 0, u"class_name StartScreen"_s},
                 {5, 0, u"class Front"_s},
                 {6, 1, u"var start"_s},
                 {7, 1, u"func _draw"_s},
                 {10, 0, u"var _front"_s},
                 {12, 0, u"class KeyStrip"_s},
                 {13, 1, u"const SIZE"_s},
                 {14, 1, u"const GAP"_s},
                 {15, 1, u"var font"_s},
                 {17, 1, u"var items"_s},
                 {19, 1, u"func set_items"_s},
                 {22, 1, u"var after_a_function"_s},
                 {24, 0, u"func _enter_tree"_s},
             }));
}
