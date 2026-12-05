// blast_radius's run-time checks (docs/blast-radius.md, the run-time
// slice): names a program looks up only as it runs, so no compiler sees
// them go. For blast.cpp, not the app.
//
// - Godot: a function or signal named in a string for Godot to call
//   (`connect("hit", self, "_on_hit")`, `call_deferred("reset")`), a
//   function handed on as a Callable (`timeout.connect(_on_timeout)`), and a
//   scene's `[connection … method="_on_hit"]`.
// - Qt: a C++ class's Q_PROPERTY read from QML through an object of that
//   class (`session.running`), and its signal's handler in QML
//   (`onTurnFinished:`).
//
// The paths Godot loads (`preload("res://enemy.gd")`) are the code map's
// (Imports::scanGodotPaths), checked as imports are.

#pragma once

#include "codemap.h"

#include <QHash>
#include <QList>
#include <QString>

namespace Blast::Runtime
{

// A place found by reading a file's text.
struct Place {
    QString rel;
    int line = 0;
};

// ---- Godot -------------------------------------------------------------------

// Whether `place`, a place in a GDScript file where the removed function or
// signal `name` is written, hands it to Godot: inside a string given to
// `connect`, `call`, `emit_signal` and the like, or for a function, the
// function itself given as an argument (`connect(_on_hit)`) or bound
// (`_on_hit.bind(2)`).
bool godotHandsOn(const CodeMap::Written &place, const QString &name, bool function);

// The `[connection]`s of the project's scenes (`.tscn`, `.tres`): the
// functions they call (`method="_on_hit"`) and the signals they connect
// (`signal="hit"`), by name.
struct SceneConnections {
    QHash<QString, QList<Place>> methods;
    QHash<QString, QList<Place>> signalNames;
};
SceneConnections sceneConnections(const CodeMap &map);

// ---- Qt ----------------------------------------------------------------------

// A C++ class's Q_PROPERTY, or one of its signals.
struct QtMember {
    QString name;
    QString owner; // the class
    int line = 0;
    bool signal = false;
};

// The Q_PROPERTYs and signals (under `signals:`, or `Q_SIGNAL`) a C or C++
// file's text declares.
QList<QtMember> qtMembersOf(const QString &text);

// QML's handler for a signal: `onTurnFinished` for `turnFinished`.
QString handlerOf(const QString &signal);

// Where the project's QML uses `member`: for a signal, its handler
// (`onTurnFinished:`, `function onTurnFinished(`); for a property, a read
// through an object of its class (`session.running`, where the file has
// `property AgentSession session` or `AgentSession { id: session … }`), or
// a binding in such an object (`running: true`). Not in a file that
// declares its own of that name in such an object.
QList<Place> qmlUses(const CodeMap &map, const QtMember &member);

}
