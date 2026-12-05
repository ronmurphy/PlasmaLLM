// Finding the name on a line, reading a server's answer, and the tool's
// text, with no server: every case directly.

#include "answers.h"
#include "check.h"

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QUrl>

using namespace Qt::StringLiterals;
using namespace Lsp::Answers;

namespace
{

QJsonObject range(int line, int character)
{
    const QJsonObject at{{u"line"_s, line}, {u"character"_s, character}};
    return QJsonObject{{u"start"_s, at}, {u"end"_s, at}};
}

QJsonObject location(const QString &path, int line, int character)
{
    return QJsonObject{{u"uri"_s, QUrl::fromLocalFile(path).toString()}, {u"range"_s, range(line, character)}};
}

void write(const QString &path, const QString &text)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    CHECK(file.open(QIODevice::WriteOnly));
    file.write(text.toUtf8());
}

}

TEST(a_name_is_found_as_a_word_of_its_own)
{
    CHECK_EQ(columnOf(u"    reload(); load();"_s, u"load"_s), 15);
    CHECK_EQ(columnOf(u"load"_s, u"load"_s), 1);
    CHECK_EQ(columnOf(u"unload_all"_s, u"load"_s), 0);
    CHECK_EQ(columnOf(u"    loaded();"_s, u"load"_s), 0);
    CHECK_EQ(columnOf(u"anything"_s, u"  "_s), 0);
}

TEST(a_qualified_name_points_at_its_last_part)
{
    CHECK_EQ(columnOf(u"void Server::kill()"_s, u"Server::kill"_s), 14);
    // Not there whole: its last part alone.
    CHECK_EQ(columnOf(u"    kill();"_s, u"Server::kill"_s), 5);
    CHECK_EQ(columnOf(u"    self.kill();"_s, u"self.kill"_s), 10);
    CHECK_EQ(columnOf(u"    server->kill();"_s, u"server->kill"_s), 13);
}

TEST(names_that_end_in_no_letter_are_found)
{
    CHECK_EQ(columnOf(u"Server::~Server()"_s, u"~Server"_s), 9);
    CHECK_EQ(columnOf(u"bool operator==(const Place &)"_s, u"operator=="_s), 6);
}

TEST(columns_are_counted_in_utf16)
{
    // The emoji is two UTF-16 units, as the protocol counts.
    CHECK_EQ(columnOf(u"/* 😀 é */ alpha"_s, u"alpha"_s), 12);
}

TEST(lines_lose_their_line_breaks_crlf_too)
{
    CHECK_EQ(splitLines(u"a\r\nb\nc"_s), (QStringList{u"a"_s, u"b"_s, u"c"_s}));
}

TEST(places_come_as_a_location_a_list_or_links)
{
    QList<Place> places;
    QString why;
    CHECK(placesOf(QJsonValue(QJsonValue::Null), &places, &why));
    CHECK(places.isEmpty());

    CHECK(placesOf(location(u"/p/a.rs"_s, 0, 3), &places, &why));
    CHECK_EQ(places.size(), 1);
    CHECK_EQ(places.first().path, u"/p/a.rs"_s);
    CHECK_EQ(places.first().line, 1);
    CHECK_EQ(places.first().column, 4);

    // The same place twice is one.
    CHECK(placesOf(QJsonArray{location(u"/p/a.rs"_s, 0, 3), location(u"/p/a.rs"_s, 0, 3), location(u"/p/b.rs"_s, 4, 0)}, &places, &why));
    CHECK_EQ(places.size(), 2);

    // A link's selection range is the name; its whole range isn't.
    const QJsonObject link{
        {u"targetUri"_s, QUrl::fromLocalFile(u"/p/c.rs"_s).toString()},
        {u"targetRange"_s, range(9, 0)},
        {u"targetSelectionRange"_s, range(10, 7)},
    };
    CHECK(placesOf(QJsonArray{link}, &places, &why));
    CHECK_EQ(places.first().line, 11);
    CHECK_EQ(places.first().column, 8);
}

TEST(an_answer_that_isnt_places_says_why)
{
    QList<Place> places;
    QString why;
    CHECK(!placesOf(QJsonValue(u"nonsense"_s), &places, &why));
    CHECK(!why.isEmpty());
    CHECK(!placesOf(QJsonArray{42}, &places, &why));
    CHECK(!placesOf(QJsonObject{{u"uri"_s, u"https://example.org/a.rs"_s}, {u"range"_s, range(0, 0)}}, &places, &why));
    CHECK(why.contains(u"isn't a file"_s));
}

TEST(a_definition_shows_where_with_its_line_of_code)
{
    QTemporaryDir root;
    write(root.filePath(u"src/lib.rs"_s), u"// lib\r\nfn alpha() {}\r\n"_s);
    const QList<Place> places{{root.filePath(u"src/lib.rs"_s), 2, 4}, {u"/usr/include/stdio.h"_s, 10, 5}};
    CHECK_EQ(definitionText(places, root.path(), u"rust-analyzer"_s),
             u"src/lib.rs:2:4: fn alpha() {}\n/usr/include/stdio.h:10:5 (outside the project)"_s);
    CHECK_EQ(definitionText({}, root.path(), u"clangd"_s), u"clangd found no definition there. It reads only its own language's code, so ask code_map, which matches names across languages."_s);
}

TEST(a_long_line_of_code_is_cut)
{
    QTemporaryDir root;
    write(root.filePath(u"a.rs"_s), QString(u"fn x() { "_s + QString(300, u'y') + u" }"_s));
    const QString text = definitionText({{root.filePath(u"a.rs"_s), 1, 4}}, root.path(), u"r"_s);
    CHECK(text.endsWith(u'…'));
    CHECK_EQ(text.size(), QString(u"a.rs:1:4: "_s).size() + MaxCodeChars + 1);
}

TEST(references_are_sorted_and_counted)
{
    QTemporaryDir root;
    write(root.filePath(u"b.rs"_s), u"beta();\nbeta();\n"_s);
    write(root.filePath(u"a.rs"_s), u"fn beta() {}\n"_s);
    const QList<Place> places{
        {root.filePath(u"b.rs"_s), 2, 1},
        {u"/usr/lib/x.rs"_s, 1, 1},
        {root.filePath(u"b.rs"_s), 1, 1},
        {root.filePath(u"a.rs"_s), 1, 4},
    };
    CHECK_EQ(referencesText(places, root.path(), u"rust-analyzer"_s),
             u"4 references in 3 files, the definition included:\n"
             u"a.rs:1:4: fn beta() {}\n"
             u"b.rs:1:1: beta();\n"
             u"b.rs:2:1: beta();\n"
             u"/usr/lib/x.rs:1:1 (outside the project)"_s);
    CHECK_EQ(referencesText({{root.filePath(u"a.rs"_s), 1, 4}}, root.path(), u"r"_s).section(u'\n', 0, 0),
             u"1 reference in 1 file, the definition included:"_s);
    CHECK_EQ(referencesText({}, root.path(), u"clangd"_s), u"clangd found no references there. It reads only its own language's code, so ask code_map, which matches names across languages."_s);
}

TEST(implementations_are_listed_as_references_are)
{
    QTemporaryDir root;
    write(root.filePath(u"b.h"_s), u"class B : public A {};\n"_s);
    write(root.filePath(u"a.h"_s), u"class C : public A {};\n"_s);
    const QList<Place> places{{root.filePath(u"b.h"_s), 1, 7}, {root.filePath(u"a.h"_s), 1, 7}};
    CHECK_EQ(implementationsText(places, root.path(), u"clangd"_s),
             u"2 implementations in 2 files:\n"
             u"a.h:1:7: class C : public A {};\n"
             u"b.h:1:7: class B : public A {};"_s);
    CHECK_EQ(implementationsText({places.first()}, root.path(), u"clangd"_s).section(u'\n', 0, 0), u"1 implementation in 1 file:"_s);
    CHECK_EQ(implementationsText({}, root.path(), u"clangd"_s),
             u"clangd found nothing implementing it there: it answers for a class, an interface or trait, or a virtual or trait method. It "
             u"reads only its own language's code, so ask code_map, which matches names across languages."_s);
}

TEST(references_are_cut_at_100_with_the_count_per_file)
{
    QTemporaryDir root;
    QList<Place> places;
    for (int file = 0; file < 3; ++file) {
        const QString path = root.filePath(u"f%1.rs"_s.arg(file));
        write(path, QString(u"use();\n"_s.repeated(50)));
        for (int line = 1; line <= 50; ++line) {
            places.append({path, line, 1});
        }
    }
    const QStringList lines = referencesText(places, root.path(), u"r"_s).split(u'\n');
    CHECK_EQ(lines.at(0), u"150 references in 3 files, the definition included:"_s);
    CHECK_EQ(lines.at(1), u"  f0.rs: 50"_s);
    CHECK_EQ(lines.at(3), u"  f2.rs: 50"_s);
    CHECK_EQ(lines.at(4), u"The first 100:"_s);
    CHECK_EQ(lines.at(5), u"f0.rs:1:1: use();"_s);
    CHECK_EQ(lines.at(104), u"f1.rs:50:1: use();"_s);
    CHECK_EQ(lines.last(), u"(and 50 more)"_s);
    CHECK_EQ(lines.size(), 1 + 3 + 1 + 100 + 1);
}
