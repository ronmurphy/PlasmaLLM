// Runs the testrun tests (src/codemap/tests/check.h), with an event loop
// for the runs: all of them, or those whose name
// contains the argument. Exits with 1 when any check failed.

#include "check.h"

#include <QCoreApplication>

#include <cstdio>

void Check::fail(const char *file, int line, const QString &what)
{
    ++failures();
    std::fprintf(stderr, "  failed at %s:%d: %s\n", file, line, qPrintable(what));
}

int main(int argc, char **argv)
{
    QCoreApplication app(argc, argv);
    const QString only = argc > 1 ? QString::fromLocal8Bit(argv[1]) : QString();
    int run = 0;
    int failed = 0;
    for (const Check::Test &test : Check::all()) {
        if (!only.isEmpty() && !QString::fromLatin1(test.name).contains(only)) {
            continue;
        }
        const int before = Check::failures();
        test.run();
        ++run;
        const bool ok = Check::failures() == before;
        failed += ok ? 0 : 1;
        std::printf("%s %s\n", ok ? "ok  " : "FAIL", test.name);
        std::fflush(stdout);
    }
    if (failed) {
        std::printf("%d of %d tests failed.\n", failed, run);
        return 1;
    }
    std::printf("All %d tests passed.\n", run);
    return 0;
}
