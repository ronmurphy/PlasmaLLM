#pragma once

#include <QString>
#include <QStringList>

// How a shell command starts ("git commit", "python3 tests/run_all.py",
// "make"), for an "Always allow" that covers every later command starting the
// same way, not only the same command as written.
//
// A start is offered only where it is a fair promise: never for programs that
// delete, run other commands or reach out (rm, sudo, xargs, curl, git push…),
// never across command substitution or output written to a file, and every
// part of a chained command needs its own. A script written into the command
// (python3 -c, bash -c, a multi-line command) is a one-off: it would never
// come again, so it gets no "Always allow" at all.
namespace CommandStart
{

enum class Kind {
    Starts, // allowed by its starts (`starts`, one per part, without duplicates)
    Exact, // only "this command, as written"
    OneOff, // no "Always allow"
};

struct Result {
    Kind kind = Kind::Exact;
    QStringList starts;
};

// `folder`: where the command runs. A `cd` inside it needs no rule of its
// own; one that leaves it (or can't be told) allows the command only as written.
Result analyse(const QString &command, const QString &folder = {});

}
