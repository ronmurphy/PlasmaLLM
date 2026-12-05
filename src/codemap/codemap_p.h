// The code map's text helpers, for its tests (tests/codemap_test.cpp).

#pragma once

#include <QString>
#include <QStringView>

namespace CodeMapText
{

// Whether a file is a minified library (`.min.`, or a line of 5000+).
bool isMinified(const QString &rel, const QString &text);
// Whether a line starts with an annotation a framework may call code by.
bool callsByAnnotation(QStringView line);
// `area_map` as `AreaMap`.
QString pascalCase(const QString &snake);
// The type a Rust `impl` header is for.
QString implType(QStringView header);
// A line without its comment, `marker` starting one.
QString withoutComment(QStringView line, const QString &marker);

}
