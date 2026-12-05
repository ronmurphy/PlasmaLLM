#pragma once

#include <QString>

// What the running Plasma LLM is and what a restart would change: the
// agent's app_status tool, for the window run from a build (scripts/run.sh).
namespace AppStatus
{
// Notes the start time and the source's commit; called when the first agent
// session is made, about when the app starts. Once.
void noteStart();
// The CMake build folder the app runs from, and its source folder; empty
// when it doesn't run from one (e.g. an installed copy).
QString buildDir();
QString sourceDir();
// app_status's answer.
QString describe(int companionProtocol);
// The build number (TASKLIST item 54, cmake/BuildNumber.cmake): "b111
// c1cfde0", "b111+ c1cfde0" when built from uncommitted changes, "dev"
// without git.
QString buildNumber();
// "0.2.111": project()'s major.minor and the commit count, so each commit
// raises it; project()'s own version without git (cmake/BuildNumber.cmake).
QString version();
// "0.2.111, build b111 c1cfde0".
QString versionText();
}
