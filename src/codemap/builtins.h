// Methods a language's own types have (GDScript's Array.size, Python's
// dict.get, JavaScript's Map.has…). A project method with one of those names
// is mostly not the one called: `items.size()` is the Array's. The map says
// so in its answers and leaves such a name out of its "most used".
//
// Not in Kognit (docs/code-map.md).

#pragma once

#include <QString>

namespace Builtins
{

// The language's own methods named `name`, for a definition in the file
// `rel` (its extension says the language), as a short list for a sentence,
// e.g. "Array.size, Dictionary.size and String.size"; empty when the
// language has none of that name.
QString sharedWith(const QString &rel, const QString &name);

}
