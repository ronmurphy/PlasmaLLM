// Plasma LLM: registers the terminal's types in the io.github.plasmallm.terminal
// QML module (upstream does it by hand in its QMLTermWidget plugin).
#pragma once

#include <QtQml/qqmlregistration.h>

#include "TerminalDisplay.h"
#include "ksession.h"

struct TerminalDisplayForeign {
    Q_GADGET
    QML_FOREIGN(Konsole::TerminalDisplay)
    QML_NAMED_ELEMENT(QMLTermWidget)
};

struct KSessionForeign {
    Q_GADGET
    QML_FOREIGN(KSession)
    QML_NAMED_ELEMENT(QMLTermSession)
};
