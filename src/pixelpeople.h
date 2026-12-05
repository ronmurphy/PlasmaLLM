#pragma once

#include <QJsonObject>
#include <QObject>
#include <QVariantList>
#include <QtQml/qqmlregistration.h>

// The agents' pixel people: the figure DroidACP draws for each tab's agent,
// posed by what it's doing (companion protocol 10 and 11, `person` in
// _plasmallm/state's `tabs`). Each agent designs its own once per project
// folder with the pixel_person tool; only the user lets it choose again
// (Settings → Phone access). The options are DroidACP's (its
// docs/PIXEL-PEOPLE.md). The shirt's colour is chosen too, from protocol 11
// (DroidACP shows the agent as a bar under the feet); before that it was the
// agent's, so a look from then may add a shirt once. Since 2026-11-27 the
// clothes (shirt, accessories, letter) may change once a day: get_dressed;
// since 2026-11-28 also what's below the shirt (`bottom`, `bottomcolor`:
// pants, shorts, a skirt or a dress, from DroidACP's sprites.txt).
//
// Kept in ~/.config/plasmallm/people.json. In QML, an instance lists the
// choices for Settings.
class PixelPeople : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    // [{agent, agentTitle, folder, chosen, description}], newest first.
    Q_PROPERTY(QVariantList people READ people NOTIFY changed)

public:
    explicit PixelPeople(QObject *parent = nullptr);

    static QString filePath();
    // What `agent` (its agentInfo name) chose for `folder`, as devices get it
    // ({} if nothing): `shirt` only when it chose a colour.
    static QJsonObject person(const QString &agent, const QString &folder);
    // What a new chat offers that agent: "look" (it hasn't chosen), "shirt"
    // (it chose before shirts could be chosen: it may add one, once) or "".
    static QString offer(const QString &agent, const QString &folder);
    // Checks the tool's arguments and saves them as the agent's person (or
    // adds the shirt to it). Returns what to tell the agent; `ok` says
    // whether it was saved.
    static QString choose(const QString &agent, const QString &agentTitle, const QString &folder, const QJsonObject &arguments, bool *ok);
    // The pixel_person tool for that offer, for the app's MCP server.
    static QJsonObject toolDefinition(const QString &offer);
    // The line in a new chat's instructions for that offer.
    static QString instructions(const QString &offer);
    // "medium skin, short blond hair, glasses, a teal shirt with the letter A".
    static QString describe(const QJsonObject &person);

    // Today's clothes (the get_dressed tool, setting "dailyClothes"): the
    // shirt, accessories, letter and bottom of an agent that has a look, once a day;
    // its skin and hair stay. Designing the look counts as that day's.
    // Returns what to tell the agent; `ok` says whether it was saved.
    static QString dress(const QString &agent, const QString &folder, const QJsonObject &arguments, bool *ok);
    static QJsonObject dressToolDefinition();
    // The line the day's first message from a person brings the agent, when it
    // has a look and hasn't dressed or had the line today; marks it had. ""
    // otherwise. The chat and devices never show it (stripNewDayLine).
    static QString takeNewDayLine(const QString &agent, const QString &folder);
    // `text` without that line, for replayed and listed chats.
    static QString stripNewDayLine(QString text);

    QVariantList people() const;
    // Lets the agent choose again (its next chat offers the tool).
    Q_INVOKABLE void forget(const QString &agent, const QString &folder);
    // Every pose of each look (AgentSession.pixelLook's maps) saved as one
    // picture, laid out as DroidACP's preview tool does: for tests, and to
    // look at the people. Still, or with `nowMs` (ms since 1970) as they are
    // at that moment for the person of `tabId` (preview.py's now= and tab=).
    Q_INVOKABLE bool saveSheet(const QString &path, const QVariantList &looks, int columns = 8, double nowMs = -1,
                               const QString &tabId = QString()) const;
    // What's wrong with sprites.txt's frames or blink (those stay still).
    Q_INVOKABLE QStringList spriteProblems() const;

    // One object for the whole app, which emits changed() after any choice
    // or forget, so every tab and phone access hear of it.
    static PixelPeople *notifier();

Q_SIGNALS:
    void changed();
};
