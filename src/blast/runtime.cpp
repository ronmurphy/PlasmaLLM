// blast_radius's run-time checks: see runtime.h and docs/blast-radius.md.

#include "runtime.h"

#include <QRegularExpression>
#include <QSet>

#include <algorithm>

using namespace Qt::StringLiterals;

namespace Blast::Runtime
{

namespace
{

bool isWordChar(QChar c)
{
    return c.isLetterOrNumber() || c == u'_';
}

QString extensionOf(const QString &rel)
{
    const qsizetype slash = rel.lastIndexOf(u'/');
    const qsizetype dot = rel.lastIndexOf(u'.');
    return dot > slash + 1 ? rel.mid(dot + 1).toLower() : QString();
}

// The 1-based line of the character at `at`, from where each line starts.
int lineAt(const QList<qsizetype> &starts, qsizetype at)
{
    const auto after = std::upper_bound(starts.cbegin(), starts.cend(), at);
    return int(after - starts.cbegin());
}

QList<qsizetype> lineStarts(const QString &text)
{
    QList<qsizetype> starts{0};
    for (qsizetype i = 0; i < text.size(); ++i) {
        if (text.at(i) == u'\n') {
            starts.append(i + 1);
        }
    }
    return starts;
}

// ---- QML's text, read for its objects --------------------------------------

// `text` with its comments and what's inside its strings blanked out, line
// breaks kept: what's left of braces and words is code's.
QString qmlCode(const QString &text)
{
    QString code = text;
    enum class In { Code, LineComment, BlockComment, String } in = In::Code;
    QChar quote;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        const QChar next = i + 1 < text.size() ? text.at(i + 1) : QChar();
        switch (in) {
        case In::Code:
            if (c == u'/' && next == u'/') {
                in = In::LineComment;
                code[i] = u' ';
            } else if (c == u'/' && next == u'*') {
                in = In::BlockComment;
                code[i] = u' ';
            } else if (c == u'"' || c == u'\'' || c == u'`') {
                in = In::String;
                quote = c;
            }
            break;
        case In::LineComment:
            if (c == u'\n') {
                in = In::Code;
            } else {
                code[i] = u' ';
            }
            break;
        case In::BlockComment:
            if (c == u'*' && next == u'/') {
                code[i] = u' ';
                code[i + 1] = u' ';
                ++i;
                in = In::Code;
            } else if (c != u'\n') {
                code[i] = u' ';
            }
            break;
        case In::String:
            if (c == u'\\' && i + 1 < text.size()) {
                code[i] = u' ';
                if (next != u'\n') {
                    code[i + 1] = u' ';
                }
                ++i;
            } else if (c == quote) {
                in = In::Code;
            } else if (c != u'\n') {
                code[i] = u' ';
            }
            break;
        }
    }
    return code;
}

// A `{ … }` in QML: an object (`AgentSession {`), with its type's name, or
// a block of JavaScript (`onClicked: {`, `if (x) {`), with none.
struct QmlBlock {
    QString type;
    qsizetype start = 0; // the `{`
    qsizetype end = 0; // the `}`
};

// The blocks of `code` (qmlCode's), by where they start: one inside
// another starts after it.
QList<QmlBlock> qmlBlocks(const QString &code)
{
    QList<QmlBlock> blocks;
    QList<qsizetype> open;
    for (qsizetype i = 0; i < code.size(); ++i) {
        if (code.at(i) == u'{') {
            // The word before it, if it's a type's: `PlasmaComponents.Label`
            // is a Label.
            qsizetype w = i;
            while (w > 0 && code.at(w - 1).isSpace()) {
                --w;
            }
            const qsizetype wordEnd = w;
            while (w > 0 && (isWordChar(code.at(w - 1)) || code.at(w - 1) == u'.')) {
                --w;
            }
            QString word = code.mid(w, wordEnd - w);
            word = word.sliced(word.lastIndexOf(u'.') + 1);
            QmlBlock block;
            block.type = !word.isEmpty() && word.at(0).isUpper() ? word : QString();
            block.start = i;
            block.end = code.size();
            blocks.append(block);
            open.append(blocks.size() - 1);
        } else if (code.at(i) == u'}' && !open.isEmpty()) {
            blocks[open.takeLast()].end = i;
        }
    }
    return blocks;
}

// The innermost block around `at`, or -1.
qsizetype blockAround(const QList<QmlBlock> &blocks, qsizetype at)
{
    qsizetype found = -1;
    for (qsizetype b = 0; b < blocks.size() && blocks.at(b).start < at; ++b) {
        if (at < blocks.at(b).end) {
            found = b;
        }
    }
    return found;
}

// The names `code` gives objects of the type `owner`: `id: session` in an
// `AgentSession { … }`, and `property AgentSession session`.
QSet<QString> objectsOf(const QString &code, const QList<QmlBlock> &blocks, const QString &owner)
{
    QSet<QString> names;
    static const QRegularExpression idLine(uR"re(\bid\s*:\s*([A-Za-z_]\w*))re"_s);
    for (auto match = idLine.globalMatch(code); match.hasNext();) {
        const QRegularExpressionMatch found = match.next();
        const qsizetype in = blockAround(blocks, found.capturedStart());
        if (in >= 0 && blocks.at(in).type == owner) {
            names.insert(found.captured(1));
        }
    }
    const QRegularExpression typed(u"\\bproperty\\s+(?:[\\w.]+\\.)?%1\\s+([A-Za-z_]\\w*)"_s.arg(QRegularExpression::escape(owner)));
    for (auto match = typed.globalMatch(code); match.hasNext();) {
        names.insert(match.next().captured(1));
    }
    return names;
}

// The object a `Connections { target: … }` block is for, or empty: the
// last name of a path (`session` for `pane.session`).
QString targetOf(const QString &code, const QmlBlock &block)
{
    static const QRegularExpression target(uR"re(\btarget\s*:\s*([A-Za-z_][\w.]*)\s*(?:$|[;\n}]))re"_s);
    const QRegularExpressionMatch found = target.match(code.mid(block.start, block.end - block.start));
    if (!found.hasMatch()) {
        return {};
    }
    const QString path = found.captured(1);
    return path.sliced(path.lastIndexOf(u'.') + 1);
}

} // namespace

// ---- Godot -------------------------------------------------------------------

bool godotHandsOn(const CodeMap::Written &place, const QString &name, bool function)
{
    const QString escaped = QRegularExpression::escape(name);
    if (place.named) {
        // Godot's ways of calling or connecting by name.
        static const QString byName =
            u"connect|disconnect|is_connected|call|call_deferred|callv|call_thread_safe|has_method|Callable|funcref|"
            u"rpc|rpc_id|rpc_unreliable|rpc_unreliable_id|call_group|call_group_flags|emit_signal|has_signal|"
            u"interpolate_callback|interpolate_method|tween_callback|tween_method"_s;
        const QRegularExpression inString(u"\\b(?:%1)\\s*\\([^#]*?&?[\"']%2[\"']"_s.arg(byName, escaped));
        return inString.match(place.code).hasMatch();
    }
    if (!function || place.call) {
        return false;
    }
    // The function itself, an argument (`timeout.connect(_on_timeout)`,
    // `sort_custom(self.by_size)`) or bound (`_on_hit.bind(2)`).
    const QRegularExpression handed(u"(?:[(,]\\s*(?:self\\s*\\.\\s*)?%1\\s*[,)])|(?:(?:^|[^\\w.])%1\\s*\\.\\s*(?:bind|bindv|unbind|call|call_deferred|callv)\\s*\\()"_s.arg(escaped));
    return handed.match(place.code).hasMatch();
}

SceneConnections sceneConnections(const CodeMap &map)
{
    SceneConnections found;
    static const QRegularExpression attribute(uR"re(\b(signal|method)="([^"]*)")re"_s);
    for (const QString &rel : map.files()) {
        const QString ext = extensionOf(rel);
        if (ext != u"tscn"_s && ext != u"tres"_s) {
            continue;
        }
        const QString text = map.text(rel);
        if (!text.contains(u"[connection"_s)) {
            continue;
        }
        const QStringList lines = text.split(u'\n');
        for (qsizetype at = 0; at < lines.size(); ++at) {
            if (!lines.at(at).startsWith(u"[connection"_s)) {
                continue;
            }
            for (auto match = attribute.globalMatch(lines.at(at)); match.hasNext();) {
                const QRegularExpressionMatch m = match.next();
                QHash<QString, QList<Place>> &into = m.captured(1) == u"method"_s ? found.methods : found.signalNames;
                into[m.captured(2)].append({rel, int(at) + 1});
            }
        }
    }
    return found;
}

// ---- Qt ----------------------------------------------------------------------

QList<QtMember> qtMembersOf(const QString &text)
{
    QList<QtMember> members;
    if (!text.contains(u"Q_PROPERTY"_s) && !text.contains(u"signals"_s) && !text.contains(u"Q_SIGNAL"_s)) {
        return members;
    }
    // `class PLASMALLM_EXPORT AgentSession : public QObject`, not `class X;`.
    static const QRegularExpression classLine(uR"re(^\s*(?:class|struct)\s+(?:[A-Z][A-Z0-9_]*\s+)?([A-Za-z_]\w*)(?:\s+final)?\s*(?::[^;{]*)?(?:\{.*)?$)re"_s);
    // The name before READ or MEMBER: `Q_PROPERTY(QString command READ …)`.
    static const QRegularExpression property(uR"re(\bQ_PROPERTY\s*\([^)]*?\b([A-Za-z_]\w*)\s+(?:READ|MEMBER)\b)re"_s);
    static const QRegularExpression signalsLine(uR"re(^\s*(?:signals|Q_SIGNALS)\s*:)re"_s);
    static const QRegularExpression sectionLine(uR"re(^\s*(?:(?:public|private|protected)\b[^:;(]*|slots|Q_SLOTS)\s*:(?!:)|^\s*\}\s*;)re"_s);
    static const QRegularExpression voidLine(uR"re(^\s*void\s+([A-Za-z_]\w*)\s*\()re"_s);
    static const QRegularExpression oneSignal(uR"re(\bQ_SIGNAL\s+void\s+([A-Za-z_]\w*)\s*\()re"_s);
    QString owner;
    bool inSignals = false;
    const QStringList lines = text.split(u'\n');
    for (qsizetype at = 0; at < lines.size(); ++at) {
        const QString &line = lines.at(at);
        if (line.trimmed().startsWith(u"//"_s)) {
            continue;
        }
        if (const QRegularExpressionMatch m = classLine.match(line); m.hasMatch()) {
            owner = m.captured(1);
            inSignals = false;
            continue;
        }
        if (signalsLine.match(line).hasMatch()) {
            inSignals = true;
            continue;
        }
        if (sectionLine.match(line).hasMatch()) {
            inSignals = false;
            continue;
        }
        if (owner.isEmpty()) {
            continue;
        }
        if (const QRegularExpressionMatch m = property.match(line); m.hasMatch()) {
            members.append({m.captured(1), owner, int(at) + 1, false});
        } else if (const QRegularExpressionMatch m = oneSignal.match(line); m.hasMatch()) {
            members.append({m.captured(1), owner, int(at) + 1, true});
        } else if (inSignals) {
            if (const QRegularExpressionMatch m = voidLine.match(line); m.hasMatch()) {
                members.append({m.captured(1), owner, int(at) + 1, true});
            }
        }
    }
    return members;
}

QString handlerOf(const QString &signal)
{
    return signal.isEmpty() ? QString() : QString(u"on"_s + signal.at(0).toUpper() + signal.sliced(1));
}

QList<Place> qmlUses(const CodeMap &map, const QtMember &member)
{
    QList<Place> found;
    const QString needle = member.signal ? handlerOf(member.name) : member.name;
    const QString escaped = QRegularExpression::escape(needle);
    // A signal's handler, in its object or a Connections for one.
    const QRegularExpression handler(u"(?:^|[^\\w.])(%1)\\s*:|\\bfunction\\s+(%1)\\s*\\("_s.arg(escaped));
    // A property set in its object: `running: true` in `AgentSession {`.
    const QRegularExpression binding(u"(?:^|[^\\w.])(%1)\\s*:(?!:)"_s.arg(escaped));
    // The QML's own of that name, declared in such an object: then that's
    // what the file means.
    const QRegularExpression declared(u"\\b(?:property\\s+[\\w.<>]+|signal|function)\\s+(%1)\\b"_s.arg(QRegularExpression::escape(member.name)));
    for (const QString &rel : map.files()) {
        if (extensionOf(rel) != u"qml"_s) {
            continue;
        }
        const QString text = map.text(rel);
        if (!text.contains(needle) || !text.contains(member.owner)) {
            continue; // a file that never names the class has no object of it
        }
        const QString code = qmlCode(text);
        const QList<QmlBlock> blocks = qmlBlocks(code);
        const QSet<QString> objects = objectsOf(code, blocks, member.owner);
        bool own = false;
        for (auto match = declared.globalMatch(code); match.hasNext() && !own;) {
            const qsizetype in = blockAround(blocks, match.next().capturedStart(1));
            own = in >= 0 && blocks.at(in).type == member.owner;
        }
        if (own) {
            continue;
        }
        const QList<qsizetype> starts = lineStarts(code);
        QSet<int> lines;
        const auto addAt = [&](qsizetype at) {
            const int line = lineAt(starts, at);
            if (!lines.contains(line)) {
                lines.insert(line);
                found.append({rel, line});
            }
        };
        if (member.signal) {
            for (auto match = handler.globalMatch(code); match.hasNext();) {
                const QRegularExpressionMatch m = match.next();
                const bool function = m.capturedStart(2) >= 0;
                const qsizetype at = function ? m.capturedStart(2) : m.capturedStart(1);
                const qsizetype in = blockAround(blocks, at);
                if (in < 0) {
                    continue;
                }
                const QmlBlock &block = blocks.at(in);
                const bool own = !function && block.type == member.owner;
                const bool connected = block.type == u"Connections"_s && objects.contains(targetOf(code, block));
                if (own || connected) {
                    addAt(at);
                }
            }
            continue;
        }
        // Read through an object of the class: `session.running`, not
        // `session.running(…)`, a method's call.
        if (!objects.isEmpty()) {
            QStringList names(objects.cbegin(), objects.cend());
            for (QString &name : names) {
                name = QRegularExpression::escape(name);
            }
            const QRegularExpression read(u"\\b(?:%1)\\s*\\.\\s*(%2)\\b(?!\\s*\\()"_s.arg(names.join(u'|'), escaped));
            for (auto match = read.globalMatch(code); match.hasNext();) {
                addAt(match.next().capturedStart(1));
            }
        }
        for (auto match = binding.globalMatch(code); match.hasNext();) {
            const QRegularExpressionMatch m = match.next();
            const qsizetype in = blockAround(blocks, m.capturedStart(1));
            if (in >= 0 && blocks.at(in).type == member.owner) {
                addAt(m.capturedStart(1));
            }
        }
    }
    std::sort(found.begin(), found.end(), [](const Place &a, const Place &b) {
        return a.rel != b.rel ? a.rel < b.rel : a.line < b.line;
    });
    return found;
}

}
