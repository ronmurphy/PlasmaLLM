// blast_radius checked by a language server (docs/blast-radius.md, slice
// 2): each finding a running server can check is asked of it. A finding it
// confirms says the server's name in place of "by name"; one it shows to be
// wrong is left out; the rest stay as they were.
//
// Apart from blast.h (Qt Core only), since it needs src/lsp (Qt Network).

#pragma once

#include "blast.h"

#include <functional>

namespace Lsp
{
class Manager;
}

namespace Blast
{

// At most this many questions for one check, and this long in all: what
// isn't asked, or answered in time, stays "by name".
constexpr int MaxQuestions = 20;
constexpr int MaxServerMs = 30000;

struct ServerCheck {
    // Whether a server that isn't running may be started for the check.
    // Not at a turn's end: rust-analyzer takes minutes and a lot of memory
    // to read a big project.
    bool startServers = false;
    int maxQuestions = MaxQuestions;
    int maxMs = MaxServerMs;
};

// Checks `report`'s findings with the servers of `manager` (the project's,
// whose folder the findings' paths are from), and gives `done` the report
// as they left it:
// - A name removed but still used: a definition is asked for at the use.
//   None found confirms it. One found outside the project (`Option::take`
//   for a removed `take`), or on a line that still names it, shows the use
//   is of something else, and it's left out.
// - A call that no longer fits: a definition is asked for at the call.
//   Leading to the changed function confirms it; leading only outside the
//   project, it's another function's call, and it's left out.
// - Imports and C++ declarations stay as they are: the files and the lines
//   tell already.
// An answer that's unclear (an error, a server still reading the project
// and finding nothing, a place whose line no longer names it) changes
// nothing. The servers are told of the changed files first.
//
// `done` is called exactly once, from the event loop, never before this
// returns. On the window's thread, as the manager, which is used only
// while this runs: its answers may come after it has gone, as errors.
void confirm(Report report, Lsp::Manager *manager, std::function<void(Report)> done, const ServerCheck &options = ServerCheck());

}
