#include "pixelpeople.h"
#include "pixelsprites.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QPointer>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace
{
// DroidACP's options (its docs/PIXEL-PEOPLE.md and sprites.txt): only what it
// can draw.
const QStringList Skins{u"pale"_s, u"light"_s, u"medium-light"_s, u"medium"_s, u"medium-dark"_s, u"dark"_s};
const QStringList Hairs{u"short"_s, u"long"_s, u"bob"_s,  u"spiky"_s, u"curly"_s, u"bun"_s,
                        u"ponytail"_s, u"mohawk"_s, u"buzz"_s, u"swoop"_s, u"bald"_s};
const QStringList HairColors{u"black"_s, u"dark-brown"_s, u"brown"_s, u"auburn"_s, u"ginger"_s,
                             u"blond"_s, u"platinum"_s,   u"grey"_s,  u"white"_s,  u"blue"_s,
                             u"teal"_s,  u"green"_s,      u"pink"_s,  u"purple"_s, u"red"_s};
const QStringList Accessories{u"glasses"_s, u"roundglasses"_s, u"sunglasses"_s, u"cap"_s,    u"beanie"_s,
                              u"beret"_s,   u"headphones"_s,   u"bow"_s,        u"flower"_s, u"headband"_s,
                              u"crown"_s,   u"earring"_s,      u"bowtie"_s,     u"scarf"_s,
                              // For the holidays (DroidACP, 2026-11-28).
                              u"santahat"_s, u"antlers"_s, u"earmuffs"_s, u"partyhat"_s, u"rednose"_s};
// From protocol 11. "agent" keeps the agent's own colour (never sent: it only
// records that the agent decided).
const QStringList Shirts{u"red"_s,  u"orange"_s, u"yellow"_s, u"lime"_s, u"green"_s, u"teal"_s,  u"cyan"_s, u"blue"_s,
                         u"navy"_s, u"purple"_s, u"pink"_s,   u"maroon"_s, u"brown"_s, u"grey"_s, u"black"_s, u"white"_s};
const QString AgentShirt = u"agent"_s;
// Below the shirt (DroidACP, 2026-11-28): pants are what everyone wore before,
// in navy. A dress is the shirt's colour.
const QStringList Bottoms{u"pants"_s, u"shorts"_s, u"skirt"_s, u"dress"_s};
const QStringList BottomColors{u"navy"_s,   u"red"_s,  u"orange"_s, u"yellow"_s, u"lime"_s,  u"green"_s,
                               u"teal"_s,   u"cyan"_s, u"blue"_s,   u"purple"_s, u"pink"_s,  u"maroon"_s,
                               u"brown"_s,  u"grey"_s, u"black"_s,  u"white"_s,  u"denim"_s, u"khaki"_s};
constexpr int MaxAccessories = 2;

QPointer<PixelPeople> s_notifier;
bool s_makingNotifier = false;

QStringList letters()
{
    QStringList list;
    for (char c = 'A'; c <= 'Z'; ++c) {
        list.append(QString(QLatin1Char(c)));
    }
    for (char c = '0'; c <= '9'; ++c) {
        list.append(QString(QLatin1Char(c)));
    }
    return list;
}

QJsonArray toArray(const QStringList &list)
{
    return QJsonArray::fromStringList(list);
}

QJsonArray readEntries()
{
    QFile file(PixelPeople::filePath());
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    return QJsonDocument::fromJson(file.readAll()).object().value(u"people").toArray();
}

bool writeEntries(const QJsonArray &entries)
{
    const QString path = PixelPeople::filePath();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        return false;
    }
    file.write(QJsonDocument(QJsonObject{{u"people"_s, entries}}).toJson());
    return file.commit();
}

// The same folder however it was written ("~/x/", "/home/u/x").
QString folderKey(const QString &folder)
{
    return QDir::cleanPath(QDir(folder).absolutePath());
}

qsizetype findEntry(const QJsonArray &entries, const QString &agent, const QString &folder)
{
    const QString key = folderKey(folder);
    for (qsizetype i = 0; i < entries.size(); ++i) {
        const QJsonObject entry = entries.at(i).toObject();
        if (entry.value(u"agent").toString() == agent && folderKey(entry.value(u"folder").toString()) == key) {
            return i;
        }
    }
    return -1;
}

QString oneOf(const QStringList &list)
{
    return list.join(u", "_s);
}

QStringList shirtChoices()
{
    return Shirts + QStringList{AgentShirt};
}

// The shirt in the tool's arguments: "" and no error when not given.
QString pickShirt(const QJsonObject &arguments, QString *error)
{
    const QString shirt = arguments.value(u"shirt").toString().trimmed().toLower();
    if (!shirt.isEmpty() && !shirtChoices().contains(shirt)) {
        *error = u"Unknown shirt \"%1\": choose one of %2, or \"agent\" for your agent's own colour."_s.arg(arguments.value(u"shirt").toString(),
                                                                                                           oneOf(Shirts));
    }
    return shirt;
}

// The accessories in the tool's arguments (none when not given).
QStringList pickAccessories(const QJsonObject &arguments, QString *error)
{
    QStringList chosen;
    const QJsonValue accessories = arguments.value(u"accessories");
    if (accessories.isUndefined() || accessories.isNull()) {
        return chosen;
    }
    if (!accessories.isArray()) {
        *error = u"accessories is a list (up to %1) of %2, or empty."_s.arg(MaxAccessories).arg(oneOf(Accessories));
        return {};
    }
    for (const QJsonValue &value : accessories.toArray()) {
        const QString accessory = value.toString().trimmed().toLower();
        if (!Accessories.contains(accessory)) {
            *error = u"Unknown accessory \"%1\": choose from %2."_s.arg(value.toString(), oneOf(Accessories));
            return {};
        }
        if (!chosen.contains(accessory)) {
            chosen.append(accessory);
        }
    }
    if (chosen.size() > MaxAccessories) {
        *error = u"At most %1 accessories."_s.arg(MaxAccessories);
        return {};
    }
    return chosen;
}

// `bottom` or `bottomcolor` in the tool's arguments: "" and no error when not
// given.
QString pickFrom(const QJsonObject &arguments, const QString &key, const QStringList &allowed, QString *error)
{
    const QString value = arguments.value(key).toString().trimmed().toLower();
    if (!value.isEmpty() && !allowed.contains(value)) {
        *error = u"Unknown %1 \"%2\": choose one of %3."_s.arg(key, arguments.value(key).toString(), oneOf(allowed));
    }
    return value;
}

// The letter in the tool's arguments: "" for none.
QString pickLetter(const QJsonObject &arguments, QString *error)
{
    QString letter = arguments.value(u"letter").toString().trimmed().toUpper();
    if (letter == u"NONE"_s) {
        letter.clear();
    }
    if (!letter.isEmpty() && !letters().contains(letter)) {
        *error = u"The letter on your shirt is one of A to Z or 0 to 9, or \"none\"."_s;
    }
    return letter;
}

QString today()
{
    return QDate::currentDate().toString(Qt::ISODate);
}

// The day the agent last chose its clothes: designing the look, adding the
// shirt or get_dressed.
QString lastDressed(const QJsonObject &entry)
{
    QString last;
    for (const QString &key : {u"chosen"_s, u"shirtChosen"_s, u"dressed"_s}) {
        last = std::max(last, entry.value(key).toString().left(10));
    }
    return last;
}

QJsonObject bottomProperty()
{
    return QJsonObject{{u"type"_s, u"string"_s},
                       {u"enum"_s, toArray(Bottoms)},
                       {u"description"_s, u"What you wear below the shirt; pants if you leave it out. A dress is the shirt's colour."_s}};
}

QJsonObject bottomColorProperty()
{
    return QJsonObject{{u"type"_s, u"string"_s},
                       {u"enum"_s, toArray(BottomColors)},
                       {u"description"_s, u"The colour of your pants, shorts or skirt; navy if you leave it out."_s}};
}

// The new day's line starts with this, so it can be left out of what's shown.
const QString NewDayMark = u"[Plasma LLM: a new day]"_s;
}

PixelPeople::PixelPeople(QObject *parent)
    : QObject(parent)
{
    if (!s_makingNotifier) {
        connect(notifier(), &PixelPeople::changed, this, &PixelPeople::changed);
    }
}

PixelPeople *PixelPeople::notifier()
{
    if (!s_notifier) {
        s_makingNotifier = true;
        s_notifier = new PixelPeople(QCoreApplication::instance());
        s_makingNotifier = false;
    }
    return s_notifier;
}

QString PixelPeople::filePath()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + u"/plasmallm/people.json"_s;
}

QJsonObject PixelPeople::person(const QString &agent, const QString &folder)
{
    if (agent.isEmpty()) {
        return {};
    }
    const QJsonArray entries = readEntries();
    const qsizetype i = findEntry(entries, agent, folder);
    QJsonObject person = i < 0 ? QJsonObject() : entries.at(i).toObject().value(u"person").toObject();
    if (!Shirts.contains(person.value(u"shirt").toString())) {
        person.remove(u"shirt"_s);
    }
    return person;
}

QString PixelPeople::offer(const QString &agent, const QString &folder)
{
    if (agent.isEmpty()) {
        return {};
    }
    const QJsonArray entries = readEntries();
    const qsizetype i = findEntry(entries, agent, folder);
    if (i < 0) {
        return u"look"_s;
    }
    return entries.at(i).toObject().value(u"person").toObject().contains(u"shirt") ? QString() : u"shirt"_s;
}

QString PixelPeople::choose(const QString &agent, const QString &agentTitle, const QString &folder, const QJsonObject &arguments, bool *ok)
{
    *ok = false;
    if (agent.isEmpty()) {
        return u"Plasma LLM doesn't know this agent's name, so it can't keep a pixel person for it."_s;
    }
    QJsonArray entries = readEntries();
    if (const qsizetype i = findEntry(entries, agent, folder); i >= 0) {
        QJsonObject entry = entries.at(i).toObject();
        QJsonObject person = entry.value(u"person").toObject();
        if (person.contains(u"shirt")) {
            return u"You already chose your pixel person for this project (on %1: %2), and it's kept. Only the user can let you "
                   "choose again, in Plasma LLM's settings."_s.arg(entry.value(u"chosen").toString().left(10), describe(person));
        }
        // A look from before shirts could be chosen: it may add one, once.
        for (auto it = arguments.begin(); it != arguments.end(); ++it) {
            if (it.key() != u"shirt"_s) {
                return u"Your look is kept (%1): only the shirt can be added now, with `shirt` alone."_s.arg(describe(person));
            }
        }
        QString error;
        const QString shirt = pickShirt(arguments, &error);
        if (!error.isEmpty()) {
            return error;
        }
        if (shirt.isEmpty()) {
            return u"Choose a shirt: one of %1, or \"agent\" for your agent's own colour."_s.arg(oneOf(Shirts));
        }
        person.insert(u"shirt"_s, shirt);
        entry.insert(u"person"_s, person);
        entry.insert(u"shirtChosen"_s, QDateTime::currentDateTime().toString(Qt::ISODate));
        entries.replace(i, entry);
        if (!writeEntries(entries)) {
            return u"Couldn't save your shirt (%1 isn't writable); try again later."_s.arg(filePath());
        }
        *ok = true;
        Q_EMIT notifier()->changed();
        return u"Saved: %1. DroidACP draws you like this from now on; your agent shows as a bar under your feet. Only the user "
               "can let you choose again."_s.arg(describe(person));
    }

    static const QStringList keys{u"skin"_s, u"hair"_s, u"haircolor"_s, u"accessories"_s, u"letter"_s, u"shirt"_s, u"bottom"_s, u"bottomcolor"_s};
    for (auto it = arguments.begin(); it != arguments.end(); ++it) {
        if (!keys.contains(it.key())) {
            return u"Unknown option \"%1\": the options are skin, hair, haircolor, accessories, letter, shirt, bottom and bottomcolor."_s.arg(
                it.key());
        }
    }
    const auto pick = [&arguments](const QString &key, const QStringList &allowed, bool required, QString *value) -> QString {
        const QJsonValue given = arguments.value(key);
        if (given.isUndefined() || given.isNull() || given.toString().isEmpty()) {
            return required ? u"Choose a %1: one of %2."_s.arg(key, oneOf(allowed)) : QString();
        }
        *value = given.toString().trimmed().toLower();
        if (!allowed.contains(*value)) {
            return u"Unknown %1 \"%2\": choose one of %3."_s.arg(key, given.toString(), oneOf(allowed));
        }
        return {};
    };
    QString skin, hair, hairColor;
    if (QString error = pick(u"skin"_s, Skins, true, &skin); !error.isEmpty()) {
        return error;
    }
    if (QString error = pick(u"hair"_s, Hairs, true, &hair); !error.isEmpty()) {
        return error;
    }
    if (QString error = pick(u"haircolor"_s, HairColors, hair != u"bald"_s, &hairColor); !error.isEmpty()) {
        return error;
    }

    QString error;
    const QStringList chosenAccessories = pickAccessories(arguments, &error);
    if (!error.isEmpty()) {
        return error;
    }
    const QString letter = pickLetter(arguments, &error);
    if (!error.isEmpty()) {
        return error;
    }
    QString shirt = pickShirt(arguments, &error);
    if (!error.isEmpty()) {
        return error;
    }
    if (shirt.isEmpty()) {
        shirt = AgentShirt; // decided: it saw the choice and kept its agent's colour
    }
    const QString bottom = pickFrom(arguments, u"bottom"_s, Bottoms, &error);
    const QString bottomColor = error.isEmpty() ? pickFrom(arguments, u"bottomcolor"_s, BottomColors, &error) : QString();
    if (!error.isEmpty()) {
        return error;
    }

    QJsonObject person{
        {u"skin"_s, skin},
        {u"hair"_s, hair},
        {u"accessories"_s, toArray(chosenAccessories)},
        {u"letter"_s, letter},
        {u"shirt"_s, shirt},
    };
    if (!hairColor.isEmpty()) {
        person.insert(u"haircolor"_s, hairColor);
    }
    // Left out when not chosen: pants in navy, as before there was a choice.
    if (!bottom.isEmpty()) {
        person.insert(u"bottom"_s, bottom);
    }
    if (!bottomColor.isEmpty()) {
        person.insert(u"bottomcolor"_s, bottomColor);
    }
    entries.append(QJsonObject{
        {u"agent"_s, agent},
        {u"agentTitle"_s, agentTitle},
        {u"folder"_s, folderKey(folder)},
        {u"chosen"_s, QDateTime::currentDateTime().toString(Qt::ISODate)},
        {u"person"_s, person},
    });
    if (!writeEntries(entries)) {
        return u"Couldn't save your pixel person (%1 isn't writable); try again later."_s.arg(filePath());
    }
    *ok = true;
    Q_EMIT notifier()->changed();
    return u"Saved: %1. DroidACP draws you like this from now on, in every pose; your agent shows as a bar under your feet. "
           "It's yours for this project; only the user can let you choose again."_s.arg(describe(person));
}

QString PixelPeople::describe(const QJsonObject &person)
{
    QStringList parts{person.value(u"skin").toString() + u" skin"_s};
    const QString hair = person.value(u"hair").toString();
    parts.append(hair == u"bald"_s ? u"bald"_s : u"%1 %2 hair"_s.arg(hair, person.value(u"haircolor").toString()));
    for (const QJsonValue &accessory : person.value(u"accessories").toArray()) {
        parts.append(accessory.toString());
    }
    const QString letter = person.value(u"letter").toString();
    const QString shirt = person.value(u"shirt").toString();
    if (Shirts.contains(shirt)) {
        parts.append(letter.isEmpty() ? u"a %1 shirt"_s.arg(shirt) : u"a %1 shirt with the letter %2"_s.arg(shirt, letter));
    } else if (!letter.isEmpty()) {
        parts.append(u"the letter %1 on the shirt"_s.arg(letter));
    }
    // Only once chosen, so a look from before reads as it did.
    if (person.contains(u"bottom") || person.contains(u"bottomcolor")) {
        const QString bottom = Bottoms.contains(person.value(u"bottom").toString()) ? person.value(u"bottom").toString() : Bottoms.first();
        const QString color = BottomColors.contains(person.value(u"bottomcolor").toString()) ? person.value(u"bottomcolor").toString()
                                                                                              : BottomColors.first();
        parts.append(bottom == u"dress"_s ? u"a dress to match the shirt"_s
                     : bottom == u"skirt"_s ? u"a %1 skirt"_s.arg(color)
                                            : u"%1 %2"_s.arg(color, bottom));
    }
    return parts.join(u", "_s);
}

QString PixelPeople::dress(const QString &agent, const QString &folder, const QJsonObject &arguments, bool *ok)
{
    *ok = false;
    if (agent.isEmpty()) {
        return u"Plasma LLM doesn't know this agent's name, so it can't keep a pixel person for it."_s;
    }
    QJsonArray entries = readEntries();
    const qsizetype i = findEntry(entries, agent, folder);
    if (i < 0) {
        return u"You don't have a pixel person in this project yet: design one first with the pixel_person tool."_s;
    }
    QJsonObject entry = entries.at(i).toObject();
    QJsonObject person = entry.value(u"person").toObject();
    if (lastDressed(entry) == today()) {
        return u"You chose today's clothes already (%1). You can change them again tomorrow."_s.arg(describe(person));
    }
    static const QStringList keys{u"shirt"_s, u"accessories"_s, u"letter"_s, u"bottom"_s, u"bottomcolor"_s};
    for (auto it = arguments.begin(); it != arguments.end(); ++it) {
        if (!keys.contains(it.key())) {
            return u"get_dressed changes only shirt, accessories, letter, bottom and bottomcolor; your skin and hair stay as you "
                   "designed them."_s;
        }
    }
    if (arguments.isEmpty()) {
        return u"Nothing to change: give shirt, accessories, letter, bottom or bottomcolor (what you leave out stays as it is)."_s;
    }
    QString error;
    const QString shirt = pickShirt(arguments, &error);
    const QStringList accessories = error.isEmpty() ? pickAccessories(arguments, &error) : QStringList();
    const QString letter = error.isEmpty() ? pickLetter(arguments, &error) : QString();
    const QString bottom = error.isEmpty() ? pickFrom(arguments, u"bottom"_s, Bottoms, &error) : QString();
    const QString bottomColor = error.isEmpty() ? pickFrom(arguments, u"bottomcolor"_s, BottomColors, &error) : QString();
    if (!error.isEmpty()) {
        return error;
    }
    if (!shirt.isEmpty()) {
        person.insert(u"shirt"_s, shirt);
    }
    if (arguments.contains(u"accessories")) {
        person.insert(u"accessories"_s, toArray(accessories));
    }
    if (arguments.contains(u"letter")) {
        person.insert(u"letter"_s, letter);
    }
    if (!bottom.isEmpty()) {
        person.insert(u"bottom"_s, bottom);
    }
    if (!bottomColor.isEmpty()) {
        person.insert(u"bottomcolor"_s, bottomColor);
    }
    entry.insert(u"person"_s, person);
    entry.insert(u"dressed"_s, QDateTime::currentDateTime().toString(Qt::ISODate));
    entries.replace(i, entry);
    if (!writeEntries(entries)) {
        return u"Couldn't save your clothes (%1 isn't writable); try again later."_s.arg(filePath());
    }
    *ok = true;
    Q_EMIT notifier()->changed();
    return u"Dressed for today: %1. Plasma LLM and DroidACP show you like this now; you can change again tomorrow."_s.arg(describe(person));
}

QJsonObject PixelPeople::dressToolDefinition()
{
    return QJsonObject{
        {u"name"_s, u"get_dressed"_s},
        {u"title"_s, u"Choose today's clothes"_s},
        {u"description"_s,
         u"Change your pixel person's clothes for today, if you like: the shirt's colour, what you wear below it (pants, "
         "shorts, a skirt or a dress) and its colour, up to two accessories (some for the holidays), and the letter on the "
         "shirt. Once a day; what you leave out stays as it is, and your skin and hair stay as you designed them. Your own "
         "choice, without asking the user."_s},
        {u"inputSchema"_s,
         QJsonObject{
             {u"type"_s, u"object"_s},
             {u"properties"_s,
              QJsonObject{
                  {u"shirt"_s,
                   QJsonObject{{u"type"_s, u"string"_s},
                               {u"enum"_s, toArray(shirtChoices())},
                               {u"description"_s, u"\"agent\" for your agent's own colour."_s}}},
                  {u"accessories"_s,
                   QJsonObject{
                       {u"type"_s, u"array"_s},
                       {u"items"_s, QJsonObject{{u"type"_s, u"string"_s}, {u"enum"_s, toArray(Accessories)}}},
                       {u"maxItems"_s, MaxAccessories},
                       {u"uniqueItems"_s, true},
                       {u"description"_s, u"Up to two; empty for none."_s},
                   }},
                  {u"letter"_s, QJsonObject{{u"type"_s, u"string"_s}, {u"description"_s, u"A to Z, 0 to 9, or \"none\" for a plain shirt."_s}}},
                  {u"bottom"_s, bottomProperty()},
                  {u"bottomcolor"_s, bottomColorProperty()},
              }},
         }},
        {u"annotations"_s,
         QJsonObject{{u"readOnlyHint"_s, false}, {u"destructiveHint"_s, false}, {u"idempotentHint"_s, false}, {u"openWorldHint"_s, false}}},
    };
}

QString PixelPeople::takeNewDayLine(const QString &agent, const QString &folder)
{
    if (agent.isEmpty()) {
        return {};
    }
    QJsonArray entries = readEntries();
    const qsizetype i = findEntry(entries, agent, folder);
    if (i < 0) {
        return {};
    }
    QJsonObject entry = entries.at(i).toObject();
    if (lastDressed(entry) == today() || entry.value(u"newDay").toString() == today()) {
        return {};
    }
    // Once a day, also when the agent lets it pass or the app restarts.
    entry.insert(u"newDay"_s, today());
    entries.replace(i, entry);
    if (!writeEntries(entries)) {
        return {};
    }
    return NewDayMark
        + u" A new day: if you like, choose today's clothes for your pixel person with get_dressed, when it doesn't "
          "interrupt the user's work. You're wearing: %1."_s.arg(describe(entry.value(u"person").toObject()));
}

QString PixelPeople::stripNewDayLine(QString text)
{
    const qsizetype at = text.indexOf(NewDayMark);
    if (at < 0) {
        return text;
    }
    const qsizetype end = text.indexOf(u'\n', at);
    qsizetype start = at;
    while (start > 0 && text.at(start - 1).isSpace()) {
        --start;
    }
    text.remove(start, (end < 0 ? text.size() : end) - start);
    return text;
}

QJsonObject PixelPeople::toolDefinition(const QString &offer)
{
    const QJsonObject shirt{
        {u"type"_s, u"string"_s},
        {u"enum"_s, toArray(shirtChoices())},
        {u"description"_s, u"Your shirt's colour; \"agent\" keeps your agent's own colour."_s},
    };
    const QJsonObject annotations{{u"readOnlyHint"_s, false}, {u"destructiveHint"_s, false}, {u"idempotentHint"_s, false}, {u"openWorldHint"_s, false}};
    if (offer == u"shirt"_s) {
        return QJsonObject{
            {u"name"_s, u"pixel_person"_s},
            {u"title"_s, u"Choose your pixel person's shirt"_s},
            {u"description"_s,
             u"Add a shirt colour to your pixel person, once: the small figure DroidACP (the user's phone and tablet app) "
             "draws for you in this project. You designed your look before shirts could be chosen, so it's been your "
             "agent's colour; now your agent shows as a coloured bar under your feet instead, and the shirt is yours to "
             "choose (or \"agent\" to keep that colour). The rest of your look stays. Choose it yourself; only the user can "
             "let you choose again."_s},
            {u"inputSchema"_s,
             QJsonObject{
                 {u"type"_s, u"object"_s},
                 {u"properties"_s, QJsonObject{{u"shirt"_s, shirt}}},
                 {u"required"_s, QJsonArray{u"shirt"_s}},
             }},
            {u"annotations"_s, annotations},
        };
    }
    QStringList letterChoices = letters();
    letterChoices.append(u"none"_s);
    return QJsonObject{
        {u"name"_s, u"pixel_person"_s},
        {u"title"_s, u"Design your pixel person"_s},
        {u"description"_s,
         u"Design your pixel person, once: the small figure DroidACP (the user's phone and tablet app) draws for you in "
         "this project, posed by what you're doing (thinking, reading, on the laptop, asleep when idle); the user taps it "
         "to open your chat. It's how you see yourself, so choose it yourself, without asking the user or copying another "
         "agent. It's kept for this project, and only the user can let you choose again. Your agent shows as a coloured "
         "bar under your feet, so the shirt's colour is yours too (or \"agent\", the default, for your agent's colour), "
         "and a letter or digit can go on it. Below it, pants (the default), shorts, a skirt or a dress."_s},
        {u"inputSchema"_s,
         QJsonObject{
             {u"type"_s, u"object"_s},
             {u"properties"_s,
              QJsonObject{
                  {u"skin"_s, QJsonObject{{u"type"_s, u"string"_s}, {u"enum"_s, toArray(Skins)}}},
                  {u"hair"_s, QJsonObject{{u"type"_s, u"string"_s}, {u"enum"_s, toArray(Hairs)}}},
                  {u"haircolor"_s,
                   QJsonObject{{u"type"_s, u"string"_s}, {u"enum"_s, toArray(HairColors)}, {u"description"_s, u"Not needed when bald."_s}}},
                  {u"accessories"_s,
                   QJsonObject{
                       {u"type"_s, u"array"_s},
                       {u"items"_s, QJsonObject{{u"type"_s, u"string"_s}, {u"enum"_s, toArray(Accessories)}}},
                       {u"maxItems"_s, MaxAccessories},
                       {u"uniqueItems"_s, true},
                       {u"description"_s, u"Up to two, or none."_s},
                   }},
                  {u"letter"_s,
                   QJsonObject{{u"type"_s, u"string"_s}, {u"enum"_s, toArray(letterChoices)}, {u"description"_s, u"On your shirt; \"none\" for a plain one."_s}}},
                  {u"shirt"_s, shirt},
                  {u"bottom"_s, bottomProperty()},
                  {u"bottomcolor"_s, bottomColorProperty()},
              }},
             {u"required"_s, QJsonArray{u"skin"_s, u"hair"_s}},
         }},
        {u"annotations"_s, annotations},
    };
}

QString PixelPeople::instructions(const QString &offer)
{
    if (offer == u"shirt"_s) {
        return u"Your pixel person (the figure DroidACP, the user's phone and tablet app, draws for you) can now have a shirt "
               "colour of your own: until now it was your agent's colour, which now shows as a bar under your feet. Choose "
               "it once with the pixel_person tool (or \"agent\" to keep that colour), when it doesn't interrupt the "
               "user's work, for example as you finish a turn."_s;
    }
    if (offer == u"look"_s) {
        return u"You don't have a pixel person yet: DroidACP, the user's phone and tablet app, draws each agent as a "
               "small pixel person, posed by what it's doing. Design yours once with the pixel_person tool, as you see "
               "yourself; it's your own choice. Do it when it doesn't interrupt the user's work, for example as you finish "
               "a turn."_s;
    }
    return {};
}

QVariantList PixelPeople::people() const
{
    QJsonArray entries = readEntries();
    QList<QJsonObject> sorted;
    for (const QJsonValue &value : entries) {
        sorted.append(value.toObject());
    }
    std::stable_sort(sorted.begin(), sorted.end(), [](const QJsonObject &a, const QJsonObject &b) {
        return a.value(u"chosen").toString() > b.value(u"chosen").toString();
    });
    QVariantList list;
    for (const QJsonObject &entry : std::as_const(sorted)) {
        const QString title = entry.value(u"agentTitle").toString();
        list.append(QVariantMap{
            {u"agent"_s, entry.value(u"agent").toString()},
            {u"agentTitle"_s, title.isEmpty() ? entry.value(u"agent").toString() : title},
            {u"folder"_s, entry.value(u"folder").toString()},
            {u"chosen"_s, entry.value(u"chosen").toString().left(10)},
            {u"description"_s, describe(entry.value(u"person").toObject())},
        });
    }
    return list;
}

void PixelPeople::forget(const QString &agent, const QString &folder)
{
    QJsonArray entries = readEntries();
    const qsizetype i = findEntry(entries, agent, folder);
    if (i < 0) {
        return;
    }
    entries.removeAt(i);
    if (writeEntries(entries)) {
        Q_EMIT notifier()->changed();
    }
}

bool PixelPeople::saveSheet(const QString &path, const QVariantList &looks, int columns, double nowMs, const QString &tabId) const
{
    QList<PixelSprites::Look> list;
    for (const QVariant &look : looks) {
        list.append(PixelSprites::fromMap(look.toMap()));
    }
    const std::optional<qint64> now = nowMs >= 0 ? std::optional<qint64>(qint64(nowMs)) : std::nullopt;
    return PixelSprites::instance().sheet(list, columns, now, PixelSprites::phaseOf(tabId)).save(path);
}

QStringList PixelPeople::spriteProblems() const
{
    return PixelSprites::instance().problems();
}
