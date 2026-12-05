// Tests of builtins.h (docs/code-map.md). The Godot cases are from a large Godot project,
// where the map was first tried: its Ledger's `size`, PixelSprites' `has` and
// the uses those were given that were really Array's and Dictionary's.

#include "builtins.h"

#include "check.h"

using namespace Qt::StringLiterals;

TEST(godot_names_its_built_in_types_methods)
{
    // A Godot project's src/core/ledger.gd:103 `func size` was given 1751 calls, nearly
    // all Array's and Dictionary's; the ten Packed arrays are named once.
    CHECK_EQ(Builtins::sharedWith(u"src/core/ledger.gd"_s, u"size"_s), u"Array.size, Dictionary.size and the Packed arrays' size"_s);
    CHECK_EQ(Builtins::sharedWith(u"src/render/pixel_sprites.gd"_s, u"has"_s), u"Array.has, Dictionary.has and the Packed arrays' has"_s);
    CHECK_EQ(Builtins::sharedWith(u"src/core/app_state.gd"_s, u"get"_s), u"Array.get, Dictionary.get and the Packed arrays' get"_s);
    // Past four, the first three and how many more (Godot's String has
    // `length`, no `size`).
    CHECK_EQ(Builtins::sharedWith(u"a.gd"_s, u"length"_s), u"String.length, StringName.length, Vector2.length and 6 more"_s);
    // One Packed array alone is named as itself.
    CHECK_EQ(Builtins::sharedWith(u"a.gd"_s, u"decode_u8"_s), u"PackedByteArray.decode_u8"_s);
    CHECK_EQ(Builtins::sharedWith(u"a.gd"_s, u"connect"_s), u"Signal.connect"_s);
    // The project's own names, and Object's methods, which are left out.
    CHECK_EQ(Builtins::sharedWith(u"src/core/area_map.gd"_s, u"get_tile"_s), QString());
    CHECK_EQ(Builtins::sharedWith(u"src/core/app_state.gd"_s, u"add_entry"_s), QString());
    CHECK_EQ(Builtins::sharedWith(u"src/core/entry.gd"_s, u"make"_s), QString());
    CHECK_EQ(Builtins::sharedWith(u"a.gd"_s, u"get_class"_s), QString());
}

TEST(other_languages_name_their_containers_and_strings_methods)
{
    // Python: a Godot project's tools/godot_api.py calls dict.get.
    CHECK_EQ(Builtins::sharedWith(u"tools/godot_api.py"_s, u"get"_s), u"dict.get"_s);
    CHECK_EQ(Builtins::sharedWith(u"tools/godot_api.py"_s, u"count"_s), u"list.count and str.count"_s);
    CHECK_EQ(Builtins::sharedWith(u"tools/godot_api.py"_s, u"summarise"_s), QString());
    // JavaScript: a Godot project's tools/web_audio_meter/audiohook.js:36 `get` was given
    // the GDScript and Python calls; in JavaScript it is Map's.
    CHECK_EQ(Builtins::sharedWith(u"tools/web_audio_meter/audiohook.js"_s, u"get"_s), u"Map.get"_s);
    CHECK_EQ(Builtins::sharedWith(u"src/view.ts"_s, u"has"_s), u"Map.has and Set.has"_s);
    CHECK_EQ(Builtins::sharedWith(u"src/view.ts"_s, u"push"_s), u"Array.push"_s);
    CHECK_EQ(Builtins::sharedWith(u"src/view.ts"_s, u"toString"_s), QString());
    // C++, with its own way of naming a method.
    CHECK_EQ(Builtins::sharedWith(u"src/codemap/codemap.cpp"_s, u"isEmpty"_s), u"QString::isEmpty, QList::isEmpty, QHash::isEmpty and QMap::isEmpty"_s);
    CHECK_EQ(Builtins::sharedWith(u"src/codemap/codemap.h"_s, u"size"_s), u"std::vector::size, std::string::size, std::map::size and 5 more"_s);
    CHECK_EQ(Builtins::sharedWith(u"src/codemap/codemap.cpp"_s, u"definitions"_s), QString());
    // Kotlin and Java, and C#.
    CHECK_EQ(Builtins::sharedWith(u"app/Tabs.kt"_s, u"size"_s), u"List.size, Map.size and Set.size"_s);
    CHECK_EQ(Builtins::sharedWith(u"Assets/Bag.cs"_s, u"Add"_s), u"List.Add and Dictionary.Add"_s);
    // A file of no language here, and a dot in a folder's name only.
    CHECK_EQ(Builtins::sharedWith(u"README.md"_s, u"size"_s), QString());
    CHECK_EQ(Builtins::sharedWith(u"v1.2/Makefile"_s, u"size"_s), QString());
}
