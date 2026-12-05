// How long blast_radius's two maps and its check take on a real project,
// and the memory the second map adds (docs/blast-radius.md, slice 1):
//
//   blast_time <folder>
//   blast_time <folder before> <folder after>
//   blast_time --since <commit> <folder>
//
// The second form also prints the report, for trying the check on real
// history (two copies of a project, at two commits); the third prints the
// report since a git commit (slice 4), and how long it took. Not a test: it
// only reads the folders (git too), and prints.

#include "blast.h"

#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>

#include <cstdio>

using namespace Qt::StringLiterals;

namespace
{

// This process's resident memory, in MB, from /proc (Linux only; 0 elsewhere).
double residentMb()
{
    QFile status(u"/proc/self/status"_s);
    if (!status.open(QIODevice::ReadOnly)) {
        return 0;
    }
    for (const QByteArray &line : status.readAll().split('\n')) {
        if (line.startsWith("VmRSS:")) {
            return line.mid(6).trimmed().split(' ').first().toDouble() / 1024.0;
        }
    }
    return 0;
}

}

int main(int argc, char **argv)
{
    if (argc == 4 && qstrcmp(argv[1], "--since") == 0) {
        const QString folder = QFileInfo(QString::fromLocal8Bit(argv[3])).absoluteFilePath();
        QElapsedTimer clock;
        clock.start();
        const CodeMap now = CodeMap::build(folder);
        const qint64 nowMs = clock.restart();
        const Blast::AtCommit at = Blast::mapAtCommit(folder, QString::fromLocal8Bit(argv[2]), now);
        const qint64 atMs = clock.restart();
        const Blast::Report report = Blast::checkSince(folder, QString::fromLocal8Bit(argv[2]), now);
        const qint64 sinceMs = clock.elapsed();
        std::printf("%s\n(%lld files changed; the map now took %lld ms, the commit's %lld ms, the whole check since it %lld ms)\n", qPrintable(report.text()),
                    static_cast<long long>(report.changed.size()), static_cast<long long>(nowMs), static_cast<long long>(atMs),
                    static_cast<long long>(sinceMs));
        return report.error.isEmpty() ? 0 : 1;
    }
    if (argc == 3) {
        // Written out in full, as the app's folders are: the files' paths
        // are then the same in both.
        const CodeMap before = CodeMap::build(QFileInfo(QString::fromLocal8Bit(argv[1])).absoluteFilePath());
        const CodeMap after = CodeMap::build(QFileInfo(QString::fromLocal8Bit(argv[2])).absoluteFilePath());
        QElapsedTimer clock;
        clock.start();
        const Blast::Report report = Blast::check(before, after);
        std::printf("%s\n(%lld files changed; the check took %lld ms)\n", qPrintable(report.text()), static_cast<long long>(report.changed.size()),
                    static_cast<long long>(clock.elapsed()));
        return 0;
    }
    if (argc != 2) {
        std::fprintf(stderr, "usage: blast_time <folder> [<folder after>], or blast_time --since <commit> <folder>\n");
        return 2;
    }
    const QString folder = QString::fromLocal8Bit(argv[1]);
    const double startMb = residentMb();
    QElapsedTimer clock;

    clock.start();
    const std::shared_ptr<const CodeMap> before = CodeMap::shared(folder);
    const qint64 firstMs = clock.elapsed();
    const double oneMapMb = residentMb();

    clock.restart();
    const std::shared_ptr<const CodeMap> again = CodeMap::shared(folder);
    const qint64 fingerprintMs = clock.elapsed();

    clock.restart();
    const CodeMap after = CodeMap::build(folder);
    const qint64 buildMs = clock.elapsed();
    const double twoMapsMb = residentMb();

    clock.restart();
    const Blast::Report report = Blast::check(*before, after);
    const qint64 checkMs = clock.elapsed();

    std::printf("%s: %lld files, %lld definitions\n", qPrintable(folder), static_cast<long long>(after.files().size()),
                static_cast<long long>(after.definitions().size()));
    std::printf("first map (fingerprint and build): %lld ms\n", static_cast<long long>(firstMs));
    std::printf("kept map (fingerprint only):       %lld ms%s\n", static_cast<long long>(fingerprintMs), again == before ? "" : " (rebuilt!)");
    std::printf("second full build:                 %lld ms\n", static_cast<long long>(buildMs));
    std::printf("check, nothing changed:            %lld ms (%lld changed)\n", static_cast<long long>(checkMs),
                static_cast<long long>(report.changed.size()));
    std::printf("memory: %.0f MB at the start, %.0f MB with one map, %.0f MB with two\n", startMb, oneMapMb, twoMapsMb);
    return 0;
}
