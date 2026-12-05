#pragma once

class AgentSession;

// Qt's and QML's warnings and errors (binding loops, TypeErrors,
// console.warn and console.error) copied into the agent sessions' logs as
// the "qml" source, so an agent working on the app sees them with read_log
// after a restart. Installed by the window (plasmallm-preview). What goes
// to stderr stays as it was.
namespace QtMessages
{
// `session` gets the messages from now on, after those so far. Installs the
// handler the first time.
void follow(AgentSession *session);
void unfollow(AgentSession *session);
}
