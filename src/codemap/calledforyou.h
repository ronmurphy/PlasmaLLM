// The names a language, framework or test runner calls for you: a test
// runner's setUp, Django's get_queryset, Unity's Update, Godot's _ready, a
// web component's connectedCallback. Nothing in the project calls them by name, so without
// these lists the code map would call them unused.
//
// Ported from Kognit's called_for_you.rs (docs/code-map.md). Each list says
// which documentation it was read from, and applies only where it can (a
// Django list only in a file that imports Django), so a project's own
// `update` elsewhere is still checked.

#pragma once

#include <QString>

namespace CalledForYou
{

// Where a definition stands, as much as the lists need to know.
struct Spot {
    // The file's path in the project, with '/' between folders.
    QString rel;
    // The file's whole text.
    QString text;
    // "def", "class", "function", "func"… as the outline lists it.
    QString keyword;
    QString name;
    // Whether it is inside a class or other body (a method).
    bool inClass = false;
};

// Why the definition at `spot` is reached without being named, if one of
// the lists says it is ("a pytest hook, called by pytest"); else an empty
// string.
QString reason(const Spot &spot);

}
