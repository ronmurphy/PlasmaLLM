#pragma once

#include <QChar>
#include <QHash>
#include <QImage>
#include <QJsonObject>
#include <QList>
#include <QQuickPaintedItem>
#include <QString>
#include <QStringList>
#include <QTimer>
#include <QVariantMap>
#include <QtQml/qqmlregistration.h>

#include <optional>

// The Pixel People, drawn here as DroidACP draws them: from a copy of its
// sprites.txt (src/people/sprites.txt; the format is described at its top), by
// a port of its reader (DroidACP's core/.../people/PixelPeople.kt, Activity.kt
// and Strip.kt). tests/people_test.py checks the drawing against DroidACP's own
// preview tool, so keep the two in step.
//
// Some parts and signs move (the thinking dots, the Zzz) and the eyes blink:
// the frame shown comes from the wall clock and the person's tab alone
// (moment()), as on DroidACP, so the phone and this window agree without
// talking. Still, every drawing is its first frame.
// What moves in a pose at one moment: the frame each animated part or sign
// shows (by "part <name>" or "sign <name>"), and whether the eyes are closed
// for a blink. Equal moments draw the same picture; the default one is still,
// as a person without animation looks.
struct PixelMoment {
    QHash<QString, int> frames;
    bool blinking = false;
    bool operator==(const PixelMoment &other) const
    {
        return blinking == other.blinking && frames == other.frames;
    }
};

class PixelSprites
{
public:
    // A person's look: the option ids of sprites.txt. `agent` isn't chosen:
    // it's whose colours the bar under the person has (and the shirt's, until
    // one is chosen).
    struct Look {
        QString skin = QStringLiteral("light");
        QString hair = QStringLiteral("short");
        QString hairColor = QStringLiteral("brown");
        QStringList accessories;
        QChar letter; // null for none
        QString shirt; // "" for the agent's colours
        QString agent = QStringLiteral("unknown");
        // Below the shirt: pants, shorts, a skirt or a dress (a `bottom`
        // section), in a `bottomcolor` (a dress is the shirt's colour).
        QString bottom = QStringLiteral("pants");
        QString bottomColor = QStringLiteral("navy");
    };

    static constexpr int Size = 32;
    static constexpr int BarWidth = 22;
    static constexpr int BarHeight = 4;
    static constexpr int MaxAccessories = 2;

    using Moment = PixelMoment;

    static const PixelSprites &instance();

    QStringList poses() const
    {
        return m_poseOrder;
    }
    // `pose` drawn for `look` at `moment`, Size x Size; an unknown pose is
    // drawn as "sleep", unknown options as their first.
    QImage render(const QString &pose, const Look &look, const Moment &moment = {}) const;
    // The bar under a person: the agent's colours side by side, outlined.
    QImage bar(const QString &agent) const;
    // The person standing on its bar: Size x (Size + BarHeight).
    QImage figure(const QString &pose, const Look &look, const Moment &moment = {}) const;
    // Only the head, eyes open, with its hair and what it wears there:
    // HeadWidth x HeadHeight, the same box for every look, so heads side by
    // side are drawn at one size (/msg's list of tabs).
    QImage head(const Look &look) const;
    static constexpr int HeadWidth = 20;
    static constexpr int HeadHeight = 18;
    // Every pose for each look, as DroidACP's preview tool lays them out
    // (tools/pixelpeople/preview.py at scale 1), so tests can compare the two:
    // still, or at the wall-clock time `nowMs` for a person at `phase`.
    QImage sheet(const QList<Look> &looks, int columns, std::optional<qint64> nowMs = {}, qint64 phase = 0) const;

    // A person's clock, ahead of the wall clock by fnv1a32 of its tab's id
    // (the tabId phone access sends, in UTF-8), as DroidACP has it.
    static qint64 phaseOf(const QString &id);
    // What `pose` shows at `nowMs` (ms since 1970) for a person at `phase`.
    Moment moment(const QString &pose, qint64 nowMs, qint64 phase) const;
    // When (on the wall clock) the pose's picture next changes: a frame's
    // edge, or a blink's start or end. None when nothing in it moves.
    std::optional<qint64> nextChange(const QString &pose, qint64 nowMs, qint64 phase) const;
    // What's wrong with sprites.txt's frames or blink (each then stays still).
    QStringList problems() const
    {
        return m_problems;
    }

    // Whose colours an agent wears, from its ACP agentInfo name (or title).
    QString agentFor(const QString &agentName) const;
    // A look for an agent that hasn't chosen: always the same for `seed` (its
    // project folder), as on DroidACP.
    Look defaultLook(const QString &seed, const QString &agent, QChar letter) const;
    // The look an agent chose (a tab's `person`: skin, hair, …), over `base`.
    Look chosen(const Look &base, const QJsonObject &person) const;

    static QVariantMap toMap(const Look &look);
    static Look fromMap(const QVariantMap &map);

    // An activity (companion protocol 9's words) as a pose, and in words for
    // a tooltip ("reading files").
    static QString poseFor(const QString &activity);
    static QString describe(const QString &activity);
    // "@agentclientprotocol/claude-agent-acp" → "Claude".
    static QString agentLabel(const QString &agentName);

private:
    PixelSprites();
    void parse(const QString &text);

    struct Grid {
        QString label;
        int x = 0;
        int y = 0;
        QStringList rows;
    };
    struct Line {
        QStringList words;
        int grid = -1; // a `grid` line: its index in the section's grids
    };
    struct Section {
        QString kind;
        QString name;
        QStringList args;
        QList<Line> lines;
        QList<Grid> grids;
        // Its `frame` blocks as written (only what changes), apart from the
        // grids, so a part or sign keeps its one grid.
        QList<Grid> frames;
        const Line *find(const QString &key) const;
    };
    // A part's or sign's frames, each whole (all[0] is its grid), `fps` a second.
    struct Frames {
        QList<QStringList> all;
        int fps = 4;
    };
    // The face's `blink`: these eyes close for closedMs once every everyMs.
    struct Blink {
        qint64 closedMs = 0;
        qint64 everyMs = 0;
        QStringList eyes;
    };

    const Section *poseOf(const QString &pose) const;
    QImage renderSection(const Section &pose, const Look &look, const Moment &moment) const;
    QStringList movingIn(const Section &pose) const;
    bool blinks(const Section &pose) const;
    const QStringList &frameOf(const QString &key, const Grid &grid, const Moment &moment) const;
    std::optional<Frames> framesOf(const Section &section);
    std::optional<Blink> blinkOf(const Section &face);

    QHash<QChar, QRgb> m_palette;
    QHash<QString, QHash<QString, QRgb>> m_options;
    // A colour's own shade, when its option line gives one (navy pants).
    QHash<QString, QHash<QString, QRgb>> m_shades;
    QHash<QString, QStringList> m_optionOrder;
    QHash<QString, QList<QRgb>> m_agentColors;
    Section m_face;
    QHash<QString, Section> m_hairs;
    QStringList m_hairOrder;
    QHash<QString, Section> m_accessories;
    QHash<QString, Section> m_bottoms;
    QStringList m_bottomOrder;
    QHash<QString, Grid> m_parts;
    QHash<QString, Section> m_poses;
    QStringList m_poseOrder;
    QHash<QString, Grid> m_signs;
    QHash<QChar, QStringList> m_glyphs;
    QHash<QString, Frames> m_animations; // by "part <name>" or "sign <name>"
    std::optional<Blink> m_blink;
    QStringList m_problems;
};

// A pixel person in QML: `look` (AgentSession.pixelLook's map) posed for
// `activity`, standing on its agent's bar. Drawn at a whole number of screen
// pixels per sprite pixel, without smoothing, as big as fits. With `animated`,
// its moving parts move, in step with DroidACP's for the same `personId`
// (the tab's tabId); a timer runs only while something moves and it's shown.
class PixelPersonItem : public QQuickPaintedItem
{
    Q_OBJECT
    QML_NAMED_ELEMENT(PixelPerson)
    Q_PROPERTY(QVariantMap look READ look WRITE setLook NOTIFY lookChanged)
    Q_PROPERTY(QString activity READ activity WRITE setActivity NOTIFY activityChanged)
    Q_PROPERTY(QString pose READ pose NOTIFY activityChanged)
    Q_PROPERTY(QString personId READ personId WRITE setPersonId NOTIFY personIdChanged)
    Q_PROPERTY(bool animated READ animated WRITE setAnimated NOTIFY animatedChanged)
    // Only the head (PixelSprites::head), still, without the pose or the bar.
    Q_PROPERTY(bool headOnly READ headOnly WRITE setHeadOnly NOTIFY headOnlyChanged)
    // Whether it's moving now: animated, shown, and in a pose that moves.
    Q_PROPERTY(bool moving READ moving NOTIFY movingChanged)
    // The moment drawn, as "sign dots 2, blinking": for tests.
    Q_PROPERTY(QString momentText READ momentText NOTIFY momentChanged)

public:
    explicit PixelPersonItem(QQuickItem *parent = nullptr);

    QVariantMap look() const
    {
        return m_look;
    }
    void setLook(const QVariantMap &look);
    QString activity() const
    {
        return m_activity;
    }
    void setActivity(const QString &activity);
    QString pose() const
    {
        return PixelSprites::poseFor(m_activity);
    }
    QString personId() const
    {
        return m_personId;
    }
    void setPersonId(const QString &id);
    bool animated() const
    {
        return m_animated;
    }
    void setAnimated(bool animated);
    bool headOnly() const
    {
        return m_headOnly;
    }
    void setHeadOnly(bool headOnly);
    bool moving() const
    {
        return m_timer.isActive();
    }
    QString momentText() const;

    void paint(QPainter *painter) override;

Q_SIGNALS:
    void lookChanged();
    void activityChanged();
    void personIdChanged();
    void animatedChanged();
    void headOnlyChanged();
    void movingChanged();
    void momentChanged();

protected:
    void itemChange(ItemChange change, const ItemChangeData &value) override;

private:
    QVariantMap m_look;
    QString m_activity = QStringLiteral("idle");
    QString m_personId;
    qint64 m_phase = PixelSprites::phaseOf(QString());
    bool m_animated = false;
    bool m_headOnly = false;
    PixelSprites::Moment m_moment;
    QImage m_figure;
    QTimer m_timer;
    QMetaObject::Connection m_windowShown;
    void redraw();
    // Works the moment out again from the clock (never by counting frames,
    // as clocks jump), redraws if it changed (or `repaint`: a new pose), and
    // sleeps until the next change.
    void tick(bool repaint = false);
    bool shown() const;
};
