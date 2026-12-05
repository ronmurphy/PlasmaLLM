#include "pixelsprites.h"

#include <QDateTime>
#include <QFile>
#include <QJsonArray>
#include <QPainter>
#include <QQuickWindow>
#include <QRegularExpression>

#include <limits>
#include <utility>

using namespace Qt::StringLiterals;

namespace
{
const QStringList Kinds{u"palette"_s, u"option"_s, u"agent"_s, u"face"_s, u"hair"_s, u"accessory"_s, u"bottom"_s, u"part"_s, u"pose"_s, u"sign"_s, u"glyph"_s};

// Agent names (as ACP adapters report them) to their colours; the first that matches wins.
const QList<std::pair<QString, QString>> AgentNames{
    {u"claude"_s, u"claude"_s},   {u"gemini"_s, u"gemini"_s},     {u"codex"_s, u"codex"_s},     {u"openai"_s, u"codex"_s},
    {u"copilot"_s, u"copilot"_s}, {u"qwen"_s, u"qwen"_s},         {u"mistral"_s, u"mistral"_s}, {u"vibe"_s, u"mistral"_s},
    {u"deepseek"_s, u"deepseek"_s}, {u"opencode"_s, u"opencode"_s}, {u"goose"_s, u"goose"_s},   {u"ollama"_s, u"local"_s},
    {u"llama"_s, u"local"_s},     {u"lmstudio"_s, u"local"_s},
};

const QStringList NaturalHair{u"black"_s, u"dark-brown"_s, u"brown"_s, u"auburn"_s, u"ginger"_s, u"blond"_s, u"platinum"_s, u"grey"_s};

// DroidACP's Activity.kt: the pose for each activity, and its words.
const QHash<QString, QString> &poseTable()
{
    static const QHash<QString, QString> table{
        {u"idle"_s, u"sleep"_s},    {u"waiting"_s, u"sleep"_s},   {u"starting"_s, u"think"_s}, {u"signin"_s, u"ask"_s},
        {u"stopped"_s, u"empty"_s}, {u"error"_s, u"oops"_s},      {u"thinking"_s, u"think"_s}, {u"replying"_s, u"talk"_s},
        {u"permission"_s, u"ask"_s}, {u"stopping"_s, u"stop"_s},  {u"tablet"_s, u"tablet"_s}, {u"subagent"_s, u"helper"_s},
        {u"note"_s, u"plane"_s},    {u"art"_s, u"paint"_s},       {u"read"_s, u"book"_s},       {u"edit"_s, u"write"_s},     {u"delete"_s, u"write"_s},
        {u"move"_s, u"write"_s},    {u"search"_s, u"search"_s},   {u"execute"_s, u"laptop"_s}, {u"fetch"_s, u"fetch"_s},
        {u"think"_s, u"think"_s},   {u"tool"_s, u"laptop"_s},     {u"working"_s, u"laptop"_s},
    };
    return table;
}

QRgb shade(QRgb c, double f)
{
    return qRgb(int(qRed(c) * f), int(qGreen(c) * f), int(qBlue(c) * f));
}

QRgb mix(QRgb a, QRgb b, double t)
{
    return qRgb(int(qRed(a) * (1 - t) + qRed(b) * t), int(qGreen(a) * (1 - t) + qGreen(b) * t), int(qBlue(a) * (1 - t) + qBlue(b) * t));
}

double luminance(QRgb c)
{
    return 0.3 * qRed(c) + 0.59 * qGreen(c) + 0.11 * qBlue(c);
}

double averageLuminance(const QList<QRgb> &colors)
{
    double sum = 0;
    for (QRgb c : colors) {
        sum += luminance(c);
    }
    return colors.isEmpty() ? 0 : sum / colors.size();
}

QRgb hex(const QString &text)
{
    return qRgb((text.toUInt(nullptr, 16) >> 16) & 0xFF, (text.toUInt(nullptr, 16) >> 8) & 0xFF, text.toUInt(nullptr, 16) & 0xFF);
}

// Division and remainder rounded down, as DroidACP's Math.floorDiv and
// floorMod (b > 0 here).
qint64 floorDiv(qint64 a, qint64 b)
{
    return a / b - ((a % b != 0) && (a < 0));
}

qint64 floorMod(qint64 a, qint64 b)
{
    return ((a % b) + b) % b;
}

constexpr int DefaultFps = 4;
constexpr int MaxFps = 30;
}

const PixelSprites::Line *PixelSprites::Section::find(const QString &key) const
{
    for (const Line &line : lines) {
        if (line.words.value(0) == key) {
            return &line;
        }
    }
    return nullptr;
}

const PixelSprites &PixelSprites::instance()
{
    static const PixelSprites sprites;
    return sprites;
}

PixelSprites::PixelSprites()
{
    QFile file(u":/plasmallm/people/sprites.txt"_s);
    if (file.open(QIODevice::ReadOnly)) {
        parse(QString::fromUtf8(file.readAll()));
    }
}

void PixelSprites::parse(const QString &text)
{
    static const QRegularExpression space(u"\\s+"_s);
    QList<Section> sections;
    Grid *grid = nullptr;
    for (const QString &raw : text.split(u'\n')) {
        if (grid) {
            if (raw.trimmed().isEmpty()) {
                grid = nullptr;
            } else {
                grid->rows.append(raw.trimmed());
            }
            continue;
        }
        const QString s = raw.trimmed();
        if (s.isEmpty() || s.startsWith(u'#')) {
            continue;
        }
        const QStringList w = s.split(space);
        if (Kinds.contains(w[0])) {
            sections.append(Section{w[0], w.value(1), w.mid(2), {}, {}, {}});
            if (w[0] == u"glyph"_s) {
                sections.last().grids.append(Grid{u"glyph"_s, 0, 0, {}});
                grid = &sections.last().grids.last();
            }
        } else if (sections.isEmpty()) {
            continue; // text outside a section
        } else if (w[0] == u"grid"_s && w.size() >= 4) {
            Section &section = sections.last();
            section.grids.append(Grid{w[1], w[2].toInt(), w[3].toInt(), {}});
            section.lines.append(Line{w, int(section.grids.size() - 1)});
            grid = &section.grids.last();
        } else if (w[0] == u"frame"_s) {
            sections.last().frames.append(Grid{u"frame"_s, 0, 0, {}});
            grid = &sections.last().frames.last();
        } else {
            sections.last().lines.append(Line{w, -1});
        }
    }
    for (const Section &sec : std::as_const(sections)) {
        if (!sec.frames.isEmpty()) {
            if (sec.kind == u"part"_s || sec.kind == u"sign"_s) {
                if (std::optional<Frames> frames = framesOf(sec)) {
                    m_animations.insert(sec.kind + u' ' + sec.name, *frames);
                }
            } else {
                m_problems.append(u"%1 %2: only a part or a sign has frames"_s.arg(sec.kind, sec.name));
            }
        }
        if (sec.kind == u"palette"_s) {
            for (const Line &line : sec.lines) {
                m_palette.insert(line.words.value(0).at(0), hex(line.words.value(1)));
            }
        } else if (sec.kind == u"option"_s) {
            for (const Line &line : sec.lines) {
                if (!m_options[sec.name].contains(line.words.value(0))) {
                    m_optionOrder[sec.name].append(line.words.value(0));
                }
                m_options[sec.name].insert(line.words.value(0), hex(line.words.value(1)));
                if (line.words.size() >= 3) {
                    m_shades[sec.name].insert(line.words.value(0), hex(line.words.value(2)));
                }
            }
        } else if (sec.kind == u"agent"_s) {
            QList<QRgb> colors;
            for (const QString &c : sec.args) {
                colors.append(hex(c));
            }
            m_agentColors.insert(sec.name, colors);
        } else if (sec.kind == u"face"_s) {
            m_face = sec;
        } else if (sec.kind == u"hair"_s) {
            if (!m_hairs.contains(sec.name)) {
                m_hairOrder.append(sec.name);
            }
            m_hairs.insert(sec.name, sec);
        } else if (sec.kind == u"accessory"_s) {
            m_accessories.insert(sec.name, sec);
        } else if (sec.kind == u"bottom"_s) {
            if (!m_bottoms.contains(sec.name)) {
                m_bottomOrder.append(sec.name);
            }
            m_bottoms.insert(sec.name, sec);
        } else if (sec.kind == u"part"_s && !sec.grids.isEmpty()) {
            m_parts.insert(sec.name, sec.grids.first());
        } else if (sec.kind == u"pose"_s) {
            if (!m_poses.contains(sec.name)) {
                m_poseOrder.append(sec.name);
            }
            m_poses.insert(sec.name, sec);
        } else if (sec.kind == u"sign"_s && !sec.grids.isEmpty()) {
            m_signs.insert(sec.name, sec.grids.first());
        } else if (sec.kind == u"glyph"_s && !sec.name.isEmpty() && !sec.grids.isEmpty()) {
            m_glyphs.insert(sec.name.at(0), sec.grids.first().rows);
        }
    }
    m_blink = blinkOf(m_face);
}

std::optional<PixelSprites::Frames> PixelSprites::framesOf(const Section &sec)
{
    // Frame n is frame n-1 with the cells its block changes: a letter paints,
    // "." clears, "_" keeps. Every block is the grid's height by its widest
    // row (shorter grid rows count as "."-padded); one of another size makes
    // the whole section still, since the frames after it build on it.
    if (sec.grids.isEmpty() || sec.grids.first().rows.isEmpty()) {
        return std::nullopt;
    }
    const QStringList &base = sec.grids.first().rows;
    qsizetype width = 0;
    for (const QString &row : base) {
        width = qMax(width, row.size());
    }
    QStringList previous;
    for (const QString &row : base) {
        previous.append(row.leftJustified(width, u'.'));
    }
    Frames frames;
    frames.all.append(base);
    for (qsizetype i = 0; i < sec.frames.size(); ++i) {
        const QStringList &rows = sec.frames.at(i).rows;
        bool fits = rows.size() == base.size();
        for (const QString &row : rows) {
            fits = fits && row.size() == width;
        }
        if (!fits) {
            m_problems.append(u"%1 %2: frame %3 isn't %4 x %5, so it stays still"_s.arg(sec.kind, sec.name).arg(i + 1).arg(width).arg(base.size()));
            return std::nullopt;
        }
        for (qsizetype j = 0; j < rows.size(); ++j) {
            for (qsizetype k = 0; k < width; ++k) {
                if (rows[j][k] != u'_') {
                    previous[j][k] = rows[j][k];
                }
            }
        }
        frames.all.append(previous);
    }
    if (const Line *fps = sec.find(u"fps"_s); fps && fps->words.size() > 1) {
        bool ok = false;
        const int n = fps->words[1].toInt(&ok);
        if (ok && n >= 1 && n <= MaxFps) {
            frames.fps = n;
        } else {
            m_problems.append(u"%1 %2: fps %3 isn't 1 to %4, so it's %5"_s.arg(sec.kind, sec.name, fps->words[1]).arg(MaxFps).arg(DefaultFps));
        }
    }
    return frames;
}

std::optional<PixelSprites::Blink> PixelSprites::blinkOf(const Section &face)
{
    const Line *line = face.find(u"blink"_s);
    if (!line) {
        return std::nullopt;
    }
    bool closedOk = false;
    bool everyOk = false;
    Blink blink{line->words.value(1).toLongLong(&closedOk), line->words.value(2).toLongLong(&everyOk), line->words.mid(3)};
    bool hasClosed = false;
    for (const Line &l : face.lines) {
        hasClosed = hasClosed || (l.words.value(0) == u"eyes"_s && l.words.value(1) == u"closed"_s);
    }
    if (!closedOk || !everyOk || blink.closedMs <= 0 || blink.everyMs <= blink.closedMs || blink.eyes.isEmpty() || !hasClosed) {
        m_problems.append(u"face: \"%1\" isn't blink <closed ms> <every ms> <eyes...> with eyes closed, so no one blinks"_s.arg(line->words.join(u' ')));
        return std::nullopt;
    }
    return blink;
}

qint64 PixelSprites::phaseOf(const QString &id)
{
    // fnv1a32 of the UTF-8, unsigned.
    quint32 h = 0x811c9dc5u;
    for (const char c : id.toUtf8()) {
        h = (h ^ quint8(c)) * 0x01000193u;
    }
    return qint64(h);
}

const PixelSprites::Section *PixelSprites::poseOf(const QString &pose) const
{
    auto it = m_poses.constFind(pose);
    if (it == m_poses.cend()) {
        it = m_poses.constFind(u"sleep"_s);
    }
    if (it == m_poses.cend()) {
        it = m_poses.cbegin();
    }
    return it == m_poses.cend() ? nullptr : &it.value();
}

QStringList PixelSprites::movingIn(const Section &pose) const
{
    // The animated parts and signs the pose draws, as Moment keys.
    QStringList keys;
    for (const Line &line : pose.lines) {
        const QString &what = line.words.value(0);
        const QString key = what == u"use"_s ? u"part "_s + line.words.value(1)
                          : what == u"effect"_s ? u"sign "_s + line.words.value(1)
                                                : QString();
        if (!key.isEmpty() && m_animations.contains(key) && !keys.contains(key)) {
            keys.append(key);
        }
    }
    return keys;
}

bool PixelSprites::blinks(const Section &pose) const
{
    const Line *head = pose.find(u"head"_s);
    const Line *eyes = pose.find(u"eyes"_s);
    const QString shown = eyes && eyes->words.size() > 1 ? eyes->words[1] : u"open"_s;
    return m_blink && head && head->words.value(1) != u"none"_s && head->words.size() >= 3 && m_blink->eyes.contains(shown);
}

PixelSprites::Moment PixelSprites::moment(const QString &pose, qint64 nowMs, qint64 phase) const
{
    const Section *p = poseOf(pose);
    if (!p) {
        return {};
    }
    const qint64 t = nowMs + phase;
    Moment moment;
    for (const QString &key : movingIn(*p)) {
        const auto f = m_animations.constFind(key);
        moment.frames.insert(key, int(floorMod(floorDiv(t * f->fps, 1000), f->all.size())));
    }
    moment.blinking = m_blink && blinks(*p) && floorMod(t, m_blink->everyMs) < m_blink->closedMs;
    return moment;
}

std::optional<qint64> PixelSprites::nextChange(const QString &pose, qint64 nowMs, qint64 phase) const
{
    const Section *p = poseOf(pose);
    if (!p) {
        return std::nullopt;
    }
    const qint64 t = nowMs + phase;
    qint64 next = std::numeric_limits<qint64>::max();
    for (const QString &key : movingIn(*p)) {
        const qint64 fps = m_animations.constFind(key)->fps;
        const qint64 k = floorDiv(t * fps, 1000) + 1;
        next = qMin(next, floorDiv(k * 1000 + fps - 1, fps));
    }
    if (m_blink && blinks(*p)) {
        const qint64 r = floorMod(t, m_blink->everyMs);
        next = qMin(next, t - r + (r < m_blink->closedMs ? m_blink->closedMs : m_blink->everyMs));
    }
    if (next == std::numeric_limits<qint64>::max()) {
        return std::nullopt;
    }
    return next - phase;
}

const QStringList &PixelSprites::frameOf(const QString &key, const Grid &grid, const Moment &moment) const
{
    // Its own rows (frame 0) unless the moment says another frame.
    const auto i = moment.frames.constFind(key);
    const auto frames = m_animations.constFind(key);
    if (i == moment.frames.cend() || frames == m_animations.cend() || *i < 0 || *i >= frames->all.size()) {
        return grid.rows;
    }
    return frames->all.at(*i);
}

QImage PixelSprites::render(const QString &pose, const Look &look, const Moment &moment) const
{
    if (m_poses.isEmpty()) {
        QImage image(Size, Size, QImage::Format_ARGB32);
        image.fill(Qt::transparent);
        return image;
    }
    return renderSection(*poseOf(pose), look, moment);
}

QImage PixelSprites::head(const Look &look) const
{
    // A pose of only the head, placed so the widest things worn there
    // (antlers, earmuffs: 4 pixels out) and the tallest (a crown, a beanie:
    // 4 up) fit the box, with a bow tie or scarf's top under the chin.
    static const Section only = [] {
        Section s;
        s.kind = u"pose"_s;
        s.name = u"head"_s;
        s.lines = {Line{{u"head"_s, u"4"_s, u"5"_s}}, Line{{u"eyes"_s, u"open"_s}}, Line{{u"@head"_s}}};
        return s;
    }();
    return renderSection(only, look, {}).copy(0, 0, HeadWidth, HeadHeight);
}

QImage PixelSprites::renderSection(const Section &p, const Look &look, const Moment &moment) const
{
    QImage image(Size, Size, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    if (m_optionOrder.value(u"skin"_s).isEmpty() || m_optionOrder.value(u"haircolor"_s).isEmpty()) {
        return image;
    }
    const auto option = [this](const QString &kind, const QString &id) {
        const QHash<QString, QRgb> &values = m_options[kind];
        return values.contains(id) ? values[id] : values[m_optionOrder[kind].first()];
    };
    const QRgb skin = option(u"skin"_s, look.skin);
    const QRgb hairColor = option(u"haircolor"_s, look.hairColor);
    QList<QRgb> shirt;
    if (!look.shirt.isEmpty() && m_options[u"shirt"_s].contains(look.shirt)) {
        shirt.append(m_options[u"shirt"_s][look.shirt]);
    } else {
        shirt = m_agentColors.value(look.agent, m_agentColors.value(u"unknown"_s));
    }
    if (shirt.isEmpty()) {
        shirt.append(qRgb(0xE8, 0xE8, 0xE8));
    }
    QHash<QChar, QRgb> colors = m_palette;
    colors.insert(u'S', skin);
    colors.insert(u's', shade(skin, 0.85));
    colors.insert(u'r', mix(skin, qRgb(0xE0, 0x70, 0x7A), 0.35));
    colors.insert(u'H', hairColor);
    colors.insert(u'h', shade(hairColor, 0.75));
    colors.insert(u'L', averageLuminance(shirt) > 150 ? m_palette.value(u'k') : m_palette.value(u'W'));

    // Pants, shorts, a skirt or a dress: its grids stand in for the parts
    // they're named after, in its colour (J j), or the shirt's for a dress.
    const auto bottomIt = m_bottoms.constFind(look.bottom);
    const Section *bottom = bottomIt != m_bottoms.cend() ? &bottomIt.value()
                          : m_bottomOrder.isEmpty()      ? nullptr
                                                         : &m_bottoms.constFind(m_bottomOrder.first()).value();
    const Line *bottomColorLine = bottom ? bottom->find(u"color"_s) : nullptr;
    const bool inShirt = bottomColorLine && bottomColorLine->words.value(1) == u"shirt"_s;
    const QHash<QString, QRgb> bottomColors = m_options.value(u"bottomcolor"_s);
    const QString bottomKey = bottomColors.contains(look.bottomColor) ? look.bottomColor : m_optionOrder.value(u"bottomcolor"_s).value(0);
    const QRgb legs = bottomKey.isEmpty() ? m_palette.value(u'P') : bottomColors.value(bottomKey);
    const QRgb legsShade = bottomKey.isEmpty()                                       ? m_palette.value(u'p')
                         : m_shades.value(u"bottomcolor"_s).contains(bottomKey) ? m_shades.value(u"bottomcolor"_s).value(bottomKey)
                                                                                    : shade(legs, 0.8);

    const auto stamp = [&](const QStringList &rows, int ox, int oy, const QHash<QChar, QRgb> &extra = {}) {
        for (int j = 0; j < rows.size(); ++j) {
            const QString &row = rows[j];
            for (int i = 0; i < row.size(); ++i) {
                const QChar ch = row[i];
                if (ch == u'.') {
                    continue;
                }
                const int x = ox + i;
                const int y = oy + j;
                if (x < 0 || x >= Size || y < 0 || y >= Size) {
                    continue;
                }
                QRgb c;
                if (extra.contains(ch)) {
                    c = extra[ch];
                } else if (ch == u'T') {
                    c = shirt[y % shirt.size()];
                } else if (ch == u't') {
                    c = shade(shirt[y % shirt.size()], 0.8);
                } else if (ch == u'J') {
                    c = inShirt ? shirt[y % shirt.size()] : legs;
                } else if (ch == u'j') {
                    c = inShirt ? shade(shirt[y % shirt.size()], 0.8) : legsShade;
                } else if (colors.contains(ch)) {
                    c = colors[ch];
                } else {
                    continue;
                }
                image.setPixel(x, y, 0xFF000000 | c);
            }
        }
    };

    const Line *headLine = p.find(u"head"_s);
    const bool hasHead = headLine && headLine->words.value(1) != u"none"_s && headLine->words.size() >= 3;
    const int hx = hasHead ? headLine->words[1].toInt() : 0;
    const int hy = hasHead ? headLine->words[2].toInt() : 0;
    const Line *eyesLine = p.find(u"eyes"_s);
    const QString eyes = moment.blinking && blinks(p)                ? u"closed"_s
                       : eyesLine && eyesLine->words.size() > 1 ? eyesLine->words[1]
                                                                    : u"open"_s;
    const Section &hair = m_hairs.contains(look.hair) ? m_hairs[look.hair] : m_hairs.value(m_hairOrder.value(0));

    if (hasHead) {
        for (const Grid &g : hair.grids) {
            if (g.label == u"back"_s) {
                stamp(g.rows, hx + g.x, hy + g.y);
            }
        }
    }
    for (const Line &line : p.lines) {
        const QStringList &w = line.words;
        const QString &what = w.value(0);
        if (what == u"use"_s && w.size() >= 4) {
            // The person's bottom's grid of that name, if it has one (it
            // doesn't move), else the part, at the moment's frame.
            const Grid *part = nullptr;
            if (bottom) {
                for (const Grid &g : bottom->grids) {
                    if (g.label == w[1]) {
                        part = &g;
                        break;
                    }
                }
            }
            if (part) {
                stamp(part->rows, w[2].toInt() + part->x, w[3].toInt() + part->y);
            } else if (const auto it = m_parts.constFind(w[1]); it != m_parts.cend()) {
                stamp(frameOf(u"part "_s + w[1], *it, moment), w[2].toInt() + it->x, w[3].toInt() + it->y);
            }
        } else if (what == u"grid"_s && line.grid >= 0) {
            const Grid &g = p.grids[line.grid];
            stamp(g.rows, g.x, g.y);
        } else if (what == u"@head"_s && hasHead) {
            for (const Grid &g : m_face.grids) {
                stamp(g.rows, hx + g.x, hy + g.y);
            }
            for (const Line &faceLine : m_face.lines) {
                if (faceLine.words.value(0) == u"eyes"_s && faceLine.words.value(1) == eyes) {
                    for (const QString &xy : faceLine.words.mid(2)) {
                        const int x = hx + xy.section(u',', 0, 0).toInt();
                        const int y = hy + xy.section(u',', 1, 1).toInt();
                        if (x >= 0 && x < Size && y >= 0 && y < Size) {
                            image.setPixel(x, y, 0xFF000000 | colors.value(u'E'));
                        }
                    }
                }
            }
            for (const Grid &g : hair.grids) {
                if (g.label == u"front"_s) {
                    stamp(g.rows, hx + g.x, hy + g.y);
                }
            }
            QStringList drawn;
            for (const QString &name : look.accessories) {
                if (drawn.contains(name) || drawn.size() >= MaxAccessories) {
                    continue;
                }
                drawn.append(name);
                if (!m_accessories.contains(name)) {
                    continue;
                }
                const Section &acc = m_accessories[name];
                QHash<QChar, QRgb> extra;
                for (const Line &l : acc.lines) {
                    if (l.words.value(0) == u"A"_s || l.words.value(0) == u"a"_s) {
                        extra.insert(l.words[0].at(0), hex(l.words.value(1)));
                    }
                }
                for (const Grid &g : acc.grids) {
                    stamp(g.rows, hx + g.x, hy + g.y, extra);
                }
            }
        } else if (what == u"letter"_s && w.size() >= 3 && !look.letter.isNull()) {
            const QChar letter = look.letter.toUpper();
            if (m_glyphs.contains(letter)) {
                QStringList rows = m_glyphs[letter];
                for (QString &row : rows) {
                    row.replace(u'#', u'L');
                }
                stamp(rows, w[1].toInt(), w[2].toInt());
            }
        } else if (what == u"effect"_s && w.size() >= 4 && m_signs.contains(w[1])) {
            stamp(frameOf(u"sign "_s + w[1], m_signs.constFind(w[1]).value(), moment), w[2].toInt(), w[3].toInt());
        }
    }
    return image;
}

QImage PixelSprites::bar(const QString &agent) const
{
    QList<QRgb> colors = m_agentColors.value(agent, m_agentColors.value(u"unknown"_s));
    if (colors.isEmpty()) {
        colors.append(qRgb(0xE8, 0xE8, 0xE8));
    }
    const QRgb outline = m_palette.value(averageLuminance(colors) < 60 ? u'G' : u'k');
    const int inner = BarWidth - 2;
    QImage image(BarWidth, BarHeight, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    for (int y = 0; y < BarHeight; ++y) {
        for (int x = 0; x < BarWidth; ++x) {
            const bool edgeX = x == 0 || x == BarWidth - 1;
            const bool edgeY = y == 0 || y == BarHeight - 1;
            if (edgeX && edgeY) {
                continue;
            }
            QRgb c = outline;
            if (!edgeX && !edgeY) {
                const QRgb base = colors[(x - 1) * colors.size() / inner];
                c = y == BarHeight - 2 ? shade(base, 0.8) : base;
            }
            image.setPixel(x, y, 0xFF000000 | c);
        }
    }
    return image;
}

QImage PixelSprites::figure(const QString &pose, const Look &look, const Moment &moment) const
{
    QImage image(Size, Size + BarHeight, QImage::Format_ARGB32);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.drawImage(0, 0, render(pose, look, moment));
    painter.drawImage((Size - BarWidth) / 2, Size, bar(look.agent));
    return image;
}

QImage PixelSprites::sheet(const QList<Look> &looks, int columns, std::optional<qint64> nowMs, qint64 phase) const
{
    // Like preview.py: each look's poses in a row, a cell being the person,
    // its bar and a pixel's gap below, on a dark background.
    const int cellHeight = Size + BarHeight + 2;
    const int count = int(m_poseOrder.size() * looks.size());
    columns = qMax(1, columns);
    const int rows = (count + columns - 1) / columns;
    QImage image(columns * Size, qMax(1, rows) * cellHeight, QImage::Format_ARGB32);
    image.fill(qRgba(14, 17, 22, 255));
    QPainter painter(&image);
    int n = 0;
    for (const Look &look : looks) {
        for (const QString &pose : m_poseOrder) {
            const int ox = (n % columns) * Size;
            const int oy = (n / columns) * cellHeight;
            painter.drawImage(ox, oy, render(pose, look, nowMs ? moment(pose, *nowMs, phase) : Moment()));
            painter.drawImage(ox + (Size - BarWidth) / 2, oy + Size, bar(look.agent));
            ++n;
        }
    }
    return image;
}

QString PixelSprites::agentFor(const QString &agentName) const
{
    const QString n = agentName.toLower();
    for (const auto &[key, id] : AgentNames) {
        if (n.contains(key)) {
            return m_agentColors.contains(id) ? id : u"unknown"_s;
        }
    }
    return u"unknown"_s;
}

PixelSprites::Look PixelSprites::defaultLook(const QString &seed, const QString &agent, QChar letter) const
{
    // Java's String.hashCode, as DroidACP's Kotlin has it (32-bit, wrapping).
    quint32 h = 17;
    for (const QChar c : seed) {
        h = h * 31 + c.unicode();
    }
    const int n = int(h & 0x7FFFFFFF);
    const QStringList skins = m_optionOrder.value(u"skin"_s);
    QStringList styles = m_hairOrder;
    styles.removeAll(u"bald"_s);
    QStringList colors;
    for (const QString &c : NaturalHair) {
        if (m_options.value(u"haircolor"_s).contains(c)) {
            colors.append(c);
        }
    }
    Look look;
    if (!skins.isEmpty()) {
        look.skin = skins[n % skins.size()];
    }
    if (!styles.isEmpty()) {
        look.hair = styles[(n / 7) % styles.size()];
    }
    if (!colors.isEmpty()) {
        look.hairColor = colors[(n / 53) % colors.size()];
    }
    if (!letter.isNull() && m_glyphs.contains(letter.toUpper())) {
        look.letter = letter.toUpper();
    }
    look.agent = agent;
    return look;
}

PixelSprites::Look PixelSprites::chosen(const Look &base, const QJsonObject &person) const
{
    Look look = base;
    const QString skin = person.value(u"skin").toString();
    if (m_options.value(u"skin"_s).contains(skin)) {
        look.skin = skin;
    }
    const QString hair = person.value(u"hair").toString();
    if (m_hairs.contains(hair)) {
        look.hair = hair;
    }
    const QString hairColor = person.value(u"haircolor").toString();
    if (m_options.value(u"haircolor"_s).contains(hairColor)) {
        look.hairColor = hairColor;
    }
    look.accessories.clear();
    for (const QJsonValue &value : person.value(u"accessories").toArray()) {
        const QString name = value.toString();
        if (m_accessories.contains(name) && !look.accessories.contains(name) && look.accessories.size() < MaxAccessories) {
            look.accessories.append(name);
        }
    }
    const QString letter = person.value(u"letter").toString().toUpper();
    look.letter = letter.size() == 1 && m_glyphs.contains(letter.at(0)) ? letter.at(0) : QChar();
    const QString shirt = person.value(u"shirt").toString();
    look.shirt = m_options.value(u"shirt"_s).contains(shirt) ? shirt : QString();
    const QString bottom = person.value(u"bottom").toString();
    if (m_bottoms.contains(bottom)) {
        look.bottom = bottom;
    }
    const QString bottomColor = person.value(u"bottomcolor").toString();
    if (m_options.value(u"bottomcolor"_s).contains(bottomColor)) {
        look.bottomColor = bottomColor;
    }
    return look;
}

QVariantMap PixelSprites::toMap(const Look &look)
{
    return QVariantMap{
        {u"skin"_s, look.skin},
        {u"hair"_s, look.hair},
        {u"haircolor"_s, look.hairColor},
        {u"accessories"_s, look.accessories},
        {u"letter"_s, look.letter.isNull() ? QString() : QString(look.letter)},
        {u"shirt"_s, look.shirt},
        {u"agent"_s, look.agent},
        {u"bottom"_s, look.bottom},
        {u"bottomcolor"_s, look.bottomColor},
    };
}

PixelSprites::Look PixelSprites::fromMap(const QVariantMap &map)
{
    Look look;
    look.skin = map.value(u"skin"_s, look.skin).toString();
    look.hair = map.value(u"hair"_s, look.hair).toString();
    look.hairColor = map.value(u"haircolor"_s, look.hairColor).toString();
    look.accessories = map.value(u"accessories"_s).toStringList();
    const QString letter = map.value(u"letter"_s).toString();
    look.letter = letter.isEmpty() ? QChar() : letter.at(0);
    look.shirt = map.value(u"shirt"_s).toString();
    look.agent = map.value(u"agent"_s, look.agent).toString();
    look.bottom = map.value(u"bottom"_s, look.bottom).toString();
    look.bottomColor = map.value(u"bottomcolor"_s, look.bottomColor).toString();
    return look;
}

QString PixelSprites::poseFor(const QString &activity)
{
    return poseTable().value(activity, u"laptop"_s);
}

QString PixelSprites::describe(const QString &activity)
{
    static const QHash<QString, QString> words{
        {u"idle"_s, u"idle"_s},
        {u"waiting"_s, u"waiting for a timer it set"_s},
        {u"starting"_s, u"starting"_s},
        {u"signin"_s, u"needs signing in"_s},
        {u"stopped"_s, u"not running"_s},
        {u"error"_s, u"something went wrong"_s},
        {u"thinking"_s, u"thinking"_s},
        {u"replying"_s, u"writing its reply"_s},
        {u"permission"_s, u"waiting for your OK"_s},
        {u"stopping"_s, u"stopping"_s},
        {u"tablet"_s, u"using the tablet"_s},
        {u"subagent"_s, u"working with a helper"_s},
        {u"note"_s, u"sending a note"_s},
        {u"art"_s, u"making art"_s},
        {u"read"_s, u"reading files"_s},
        {u"edit"_s, u"editing files"_s},
        {u"delete"_s, u"deleting files"_s},
        {u"move"_s, u"moving files"_s},
        {u"search"_s, u"searching"_s},
        {u"execute"_s, u"running a command"_s},
        {u"fetch"_s, u"looking on the web"_s},
        {u"think"_s, u"thinking"_s},
        {u"tool"_s, u"using a tool"_s},
        {u"working"_s, u"working"_s},
    };
    return words.value(activity, u"working"_s);
}

QString PixelSprites::agentLabel(const QString &agentName)
{
    static const QStringList known{u"claude"_s, u"gemini"_s, u"codex"_s, u"copilot"_s, u"qwen"_s,
                                   u"mistral"_s, u"deepseek"_s, u"opencode"_s, u"goose"_s};
    const QString n = agentName.toLower();
    for (const QString &name : known) {
        if (n.contains(name)) {
            return name.at(0).toUpper() + name.mid(1);
        }
    }
    return agentName.section(u'/', -1);
}

// ---------------------------------------------------------------- the QML item

PixelPersonItem::PixelPersonItem(QQuickItem *parent)
    : QQuickPaintedItem(parent)
{
    setImplicitSize(PixelSprites::Size * 2, (PixelSprites::Size + PixelSprites::BarHeight) * 2);
    setAntialiasing(false);
    setSmooth(false);
    m_timer.setSingleShot(true);
    m_timer.setTimerType(Qt::PreciseTimer);
    connect(&m_timer, &QTimer::timeout, this, [this] {
        tick();
    });
    redraw();
}

void PixelPersonItem::setPersonId(const QString &id)
{
    if (id == m_personId) {
        return;
    }
    m_personId = id;
    m_phase = PixelSprites::phaseOf(id);
    tick();
    Q_EMIT personIdChanged();
}

void PixelPersonItem::setAnimated(bool animated)
{
    if (animated == m_animated) {
        return;
    }
    m_animated = animated;
    tick();
    Q_EMIT animatedChanged();
}

QString PixelPersonItem::momentText() const
{
    QStringList parts;
    for (auto it = m_moment.frames.cbegin(); it != m_moment.frames.cend(); ++it) {
        parts.append(u"%1 %2"_s.arg(it.key()).arg(it.value()));
    }
    parts.sort();
    if (m_moment.blinking) {
        parts.append(u"blinking"_s);
    }
    return parts.isEmpty() ? u"still"_s : parts.join(u", "_s);
}

bool PixelPersonItem::shown() const
{
    const QQuickWindow *w = window();
    return isVisible() && w && w->isVisible() && w->visibility() != QWindow::Minimized;
}

void PixelPersonItem::itemChange(ItemChange change, const ItemChangeData &value)
{
    QQuickPaintedItem::itemChange(change, value);
    if (change == ItemSceneChange) {
        disconnect(m_windowShown);
        if (value.window) {
            m_windowShown = connect(value.window, &QWindow::visibilityChanged, this, [this] {
                tick();
            });
        }
        tick();
    } else if (change == ItemVisibleHasChanged) {
        tick();
    }
}

void PixelPersonItem::tick(bool repaint)
{
    const bool wasMoving = m_timer.isActive();
    const PixelSprites &sprites = PixelSprites::instance();
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    // Hidden, the person keeps its picture until shown again (a new pose
    // starts still); without animation, it's still.
    const bool run = m_animated && shown();
    const PixelSprites::Moment moment = run                     ? sprites.moment(pose(), now, m_phase)
                                      : !m_animated || repaint ? PixelSprites::Moment()
                                                               : m_moment;
    const bool changed = !(moment == m_moment);
    m_moment = moment;
    if (changed || repaint) {
        redraw();
    }
    if (changed) {
        Q_EMIT momentChanged();
    }
    const std::optional<qint64> next = run ? sprites.nextChange(pose(), now, m_phase) : std::nullopt;
    if (next) {
        // A second at most, in case the clock jumps.
        m_timer.start(int(qBound(qint64(1), *next - now, qint64(1000))));
    } else {
        m_timer.stop();
    }
    if (m_timer.isActive() != wasMoving) {
        Q_EMIT movingChanged();
    }
}

void PixelPersonItem::setLook(const QVariantMap &look)
{
    if (look == m_look) {
        return;
    }
    m_look = look;
    redraw();
    Q_EMIT lookChanged();
}

void PixelPersonItem::setActivity(const QString &activity)
{
    if (activity == m_activity) {
        return;
    }
    const QString before = pose();
    m_activity = activity;
    if (pose() != before) {
        tick(true);
    }
    Q_EMIT activityChanged();
}

void PixelPersonItem::setHeadOnly(bool headOnly)
{
    if (m_headOnly == headOnly) {
        return;
    }
    m_headOnly = headOnly;
    Q_EMIT headOnlyChanged();
    redraw();
}

void PixelPersonItem::redraw()
{
    m_figure = m_headOnly ? PixelSprites::instance().head(PixelSprites::fromMap(m_look))
                          : PixelSprites::instance().figure(pose(), PixelSprites::fromMap(m_look), m_moment);
    update();
}

void PixelPersonItem::paint(QPainter *painter)
{
    if (m_figure.isNull()) {
        return;
    }
    // In device pixels, so each sprite pixel is a whole number of them, as
    // big as fits; centred, standing on the bottom.
    const qreal dpr = window() ? window()->effectiveDevicePixelRatio() : 1.0;
    const int deviceWidth = int(width() * dpr);
    const int deviceHeight = int(height() * dpr);
    const int scale = qMax(1, qMin(deviceWidth / m_figure.width(), deviceHeight / m_figure.height()));
    const QImage big = m_figure.scaled(m_figure.size() * scale, Qt::IgnoreAspectRatio, Qt::FastTransformation);
    painter->save();
    painter->resetTransform();
    painter->setRenderHint(QPainter::SmoothPixmapTransform, false);
    painter->drawImage((deviceWidth - big.width()) / 2, deviceHeight - big.height(), big);
    painter->restore();
}
