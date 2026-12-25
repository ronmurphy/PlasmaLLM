// A small check for the code map's tests, with no test framework:
//
//     TEST(markdown_headings_but_not_comments_in_code_blocks)
//     {
//         CHECK_EQ(rows(u"notes.md"_s, text), expected);
//         CHECK(Outline::supported(u"a.rs"_s));
//     }
//
// A failed check prints its file and line (and, for CHECK_EQ, both values,
// through QDebug: give your own structs an operator<<(QDebug, …) in the
// test file) and the test goes on. tests/main.cpp runs every TEST.
// CHECK_EQ copies both values first, so one inside a temporary (a list a
// function returned) is still there to compare.

#pragma once

#include <QDebug>
#include <QString>

#include <vector>

namespace Check
{

struct Test {
    const char *name;
    void (*run)();
};

inline std::vector<Test> &all()
{
    static std::vector<Test> tests;
    return tests;
}

inline int &failures()
{
    static int count = 0;
    return count;
}

struct Add {
    Add(const char *name, void (*run)())
    {
        all().push_back({name, run});
    }
};

template<typename T>
QString show(const T &value)
{
    QString text;
    QDebug(&text).nospace().noquote() << value;
    return text;
}

void fail(const char *file, int line, const QString &what);

}

#define TEST(name)                                                                                                                                             \
    static void test_##name();                                                                                                                                 \
    static const Check::Add add_##name(#name, test_##name);                                                                                                    \
    static void test_##name()

#define CHECK(condition)                                                                                                                                       \
    do {                                                                                                                                                       \
        if (!(condition)) {                                                                                                                                    \
            Check::fail(__FILE__, __LINE__, QStringLiteral(#condition));                                                                                       \
        }                                                                                                                                                      \
    } while (false)

#define CHECK_EQ(actual, expected)                                                                                                                             \
    do {                                                                                                                                                       \
        const auto actual_ = (actual);                                                                                                                         \
        const auto expected_ = (expected);                                                                                                                     \
        if (!(actual_ == expected_)) {                                                                                                                         \
            Check::fail(__FILE__, __LINE__,                                                                                                                    \
                        QStringLiteral(#actual) + QStringLiteral("\n      got:      ") + Check::show(actual_) + QStringLiteral("\n      expected: ")             \
                            + Check::show(expected_));                                                                                                         \
        }                                                                                                                                                      \
    } while (false)
