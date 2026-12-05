// Runs src/lsp's tests (the code map's check.h): all of them, or those whose
// name contains the argument. Exits with 1 when any check failed.
//
// Unlike the code map's, these need Qt's event loop (processes, sockets),
// so there's a QCoreApplication, and tests wait with waitUntil() (wait.h).

#include "check.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEvent>
#include <QThread>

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
        // What the test let go of with deleteLater() (a server, a socket):
        // deleted now, as the app's event loop would, so neither the next
        // test nor the leak checker meets it.
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        ++run;
        const bool ok = Check::failures() == before;
        failed += ok ? 0 : 1;
        std::printf("%s %s\n", ok ? "ok  " : "FAIL", test.name);
        std::fflush(stdout);
    }
    // A server killed is deleted once it has ended (connection.cpp): a
    // moment for the last ones, so the leak checker doesn't count them.
    QElapsedTimer settling;
    settling.start();
    while (settling.elapsed() < 300) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QThread::msleep(5);
    }
    if (failed) {
        std::printf("%d of %d tests failed.\n", failed, run);
        return 1;
    }
    std::printf("All %d tests passed.\n", run);
    return 0;
}
