.pragma library

// Tags agents use on purpose, and <scheme:…> autolinks, are kept.
const KEPT_TAG = /^<(\/?)(br|b|i|em|strong|u|s|del|sub|sup|kbd)\s*(\/?)>/i;
const AUTOLINK = /^<[A-Za-z][A-Za-z0-9+.\-]{1,31}:[^\s<>]*>/;

// Escapes the other "<"s of prose outside code spans. Qt's Markdown holds back
// all plain text after a raw HTML tag until every tag opened is closed, so
// text like `named "<date time>"` (or a bare <br>) would swallow the rest of
// the message. Kept tags are balanced: <br> becomes <br/>, and a paired tag is
// kept only when its closing tag follows.
function escapeRawHtml(text) {
    if (text.indexOf("<") < 0) {
        return text;
    }
    const lower = text.toLowerCase();
    const open = {}; // kept tags open now, by name
    const keepTag = (m, at) => {
        const name = m[2].toLowerCase();
        if (name === "br") {
            return m[1] ? "" : "<br/>"; // a stray </br> is dropped
        }
        if (m[1]) { // closing
            if (!open[name]) {
                return null;
            }
            open[name]--;
            return "</" + name + ">";
        }
        if (m[3] || lower.indexOf("</" + name, at + m[0].length) < 0) {
            return null; // <b/> means nothing; unclosed would swallow the rest
        }
        open[name] = (open[name] || 0) + 1;
        return "<" + name + ">";
    };
    let out = "";
    let i = 0;
    while (i < text.length) {
        const c = text[i];
        if (c === "\\" && i + 1 < text.length) {
            out += text.substr(i, 2); // already escaped
            i += 2;
        } else if (c === "`") {
            // A code span runs to the next run of exactly as many backticks.
            let n = 0;
            while (text[i + n] === "`") {
                n++;
            }
            const fence = "`".repeat(n);
            let end = -1;
            for (let j = i + n; ;) {
                const k = text.indexOf(fence, j);
                if (k < 0) {
                    break;
                }
                let m = 0;
                while (text[k + m] === "`") {
                    m++;
                }
                if (m === n) {
                    end = k;
                    break;
                }
                j = k + m;
            }
            const stop = end < 0 ? i + n : end + n;
            out += text.slice(i, stop);
            i = stop;
        } else if (c === "<") {
            const rest = text.slice(i, i + 2048);
            const tag = rest.match(KEPT_TAG);
            const kept = tag ? keepTag(tag, i) : null;
            const link = kept === null ? rest.match(AUTOLINK) : null;
            if (kept !== null) {
                out += kept;
                i += tag[0].length;
            } else if (link) {
                out += link[0];
                i += link[0].length;
            } else {
                out += "\\<";
                i++;
            }
        } else {
            out += c;
            i++;
        }
    }
    return out;
}

// Markdown for one Text item (the Journal tab's entries): raw HTML escaped
// in the prose as escapeRawHtml does, fenced code left as it is. `prose`, if
// given, changes each run of prose lines first.
function escapeOutsideCode(text, prose) {
    if (!text) {
        return "";
    }
    const out = [];
    let buffer = [];
    let fence = "";
    const flush = () => {
        if (buffer.length) {
            const joined = buffer.join("\n");
            out.push(escapeRawHtml(prose ? prose(joined) : joined));
            buffer = [];
        }
    };
    for (const line of text.split("\n")) {
        if (!fence) {
            const m = line.match(/^\s{0,3}(`{3,}|~{3,})/);
            if (m) {
                flush();
                fence = m[1];
                out.push(line);
            } else {
                buffer.push(line);
            }
        } else {
            const t = line.trim();
            if (t.length >= fence.length && t[0] === fence[0] && /^(`{3,}|~{3,})$/.test(t)) {
                fence = "";
            }
            out.push(line);
        }
    }
    flush();
    return out.join("\n");
}

// Qt's word wrap (TextEdit.Wrap) slows with the square of a word's length: a
// word of 20,000 characters with no spaces takes 1.5 s to lay out, one of
// 300 KB (a base64 blob, a data stream) minutes, and the window freezes
// meanwhile. Text with a word this long is wrapped anywhere instead, which
// takes milliseconds; shorter words cost the word wrap a few at most.
var longWordLength = 1000;
// A run starts at the text's start or after whitespace, so each is scanned
// once (a bare \S{n} would rescan from every character of a shorter one).
const LONG_WORD = new RegExp("(?:^|\\s)\\S{" + longWordLength + "}");

function hasLongWord(text) {
    return !!text && text.length >= longWordLength && LONG_WORD.test(text);
}

// Prose as parts to wrap: the paragraphs with a long word apart, to be
// wrapped anywhere, so the rest keeps its word wrap.
function longWordParts(text) {
    if (!hasLongWord(text)) {
        return [{ text: text, anywhere: false }];
    }
    const parts = [];
    for (const para of text.split(/\n[ \t]*\n/)) {
        const anywhere = hasLongWord(para);
        const last = parts[parts.length - 1];
        if (last && last.anywhere === anywhere) {
            last.text += "\n\n" + para;
        } else {
            parts.push({ text: para, anywhere: anywhere });
        }
    }
    return parts;
}

// Splits markdown into prose and fenced code segments so code blocks can be
// rendered with syntax highlighting and a copy button. An unclosed fence (while
// streaming) is treated as code up to the end of the text. Prose with a very
// long word is split further (longWordParts).
function splitMarkdown(text) {
    const out = [];
    if (!text) {
        return out;
    }
    const lines = text.split("\n");
    let buffer = [];
    let inCode = false;
    let fence = "";
    let lang = "";

    const flushProse = () => {
        // Leading/trailing blank lines would render as empty paragraphs.
        const joined = buffer.join("\n").replace(/^(\s*\n)+/, "").replace(/\s+$/, "");
        if (joined.length > 0) {
            for (const part of longWordParts(joined)) {
                out.push({ code: false, text: escapeRawHtml(part.text), lang: "", closed: true, anywhere: part.anywhere });
            }
        }
        buffer = [];
    };

    for (const line of lines) {
        if (!inCode) {
            const m = line.match(/^\s{0,3}(`{3,}|~{3,})\s*([^\s`]*)/);
            if (m) {
                flushProse();
                inCode = true;
                fence = m[1];
                lang = m[2] || "";
                continue;
            }
            buffer.push(line);
        } else {
            const t = line.trim();
            if (t.length >= fence.length && t[0] === fence[0] && /^(`{3,}|~{3,})$/.test(t)) {
                out.push({ code: true, text: buffer.join("\n"), lang: lang, closed: true });
                buffer = [];
                inCode = false;
                continue;
            }
            buffer.push(line);
        }
    }
    if (inCode) {
        out.push({ code: true, text: buffer.join("\n"), lang: lang, closed: false });
    } else {
        flushProse();
    }
    return out;
}

const SYNTAX_ALIASES = {
    "c": "C", "h": "C", "cpp": "C++", "c++": "C++", "cc": "C++", "cxx": "C++", "hpp": "C++",
    "cs": "C#", "csharp": "C#", "py": "Python", "python": "Python", "python3": "Python",
    "js": "JavaScript", "javascript": "JavaScript", "mjs": "JavaScript", "cjs": "JavaScript",
    "jsx": "JavaScript React (JSX)", "ts": "TypeScript", "typescript": "TypeScript",
    "tsx": "TypeScript React (TSX)", "sh": "Bash", "bash": "Bash", "shell": "Bash", "console": "Bash",
    "zsh": "Zsh", "fish": "Fish", "json": "JSON", "jsonc": "JSON", "yaml": "YAML", "yml": "YAML",
    "toml": "TOML", "ini": "INI Files", "rust": "Rust", "rs": "Rust", "go": "Go", "golang": "Go",
    "java": "Java", "kotlin": "Kotlin", "kt": "Kotlin", "swift": "Swift", "qml": "QML",
    "cmake": "CMake", "make": "Makefile", "makefile": "Makefile", "dockerfile": "Dockerfile",
    "html": "HTML", "xml": "XML", "svg": "XML", "css": "CSS", "scss": "SCSS", "sql": "SQL",
    "md": "Markdown", "markdown": "Markdown", "diff": "Diff", "patch": "Diff", "ruby": "Ruby",
    "rb": "Ruby", "php": "PHP", "lua": "Lua", "perl": "Perl", "pl": "Perl", "r": "R",
    "dart": "Dart", "scala": "Scala", "haskell": "Haskell", "hs": "Haskell", "zig": "Zig",
    "nix": "Nix", "vue": "Vue", "elixir": "Elixir", "ex": "Elixir", "erlang": "Erlang",
    "clojure": "Clojure", "ocaml": "Objective Caml", "powershell": "PowerShell", "ps1": "PowerShell",
    "graphql": "GraphQL", "proto": "Protobuf", "glsl": "GLSL", "latex": "LaTeX", "tex": "LaTeX",
};

// Diff lines longer than this are cut in the chat (an edit to a minified file
// can have one of tens of thousands of characters). Paragraphs written on one
// line reach about 850, and stay whole.
var diffLineLimit = 1000;

// A diff (DiffView's lines: {op, o, n, t, skipped}) as unified diff text,
// for the Viewer. gap(n) words a run of n unchanged lines left out, and
// tooLong the note for a diff the backend shortened.
function diffText(path, lines, truncated, gap, tooLong) {
    const out = ["--- " + path, "+++ " + path];
    for (const l of lines || []) {
        out.push(l.op === "~" ? "@@ " + gap(l.skipped) + " @@" : (l.op === " " ? " " : l.op) + l.t);
    }
    if (truncated) {
        out.push(tooLong);
    }
    return out.join("\n");
}

function syntaxName(lang) {
    if (!lang) {
        return "";
    }
    const key = lang.toLowerCase();
    return SYNTAX_ALIASES[key] || lang;
}

// Plasma LLM's own tools (mcp__plasmallm__<tool>), named however the agent
// shows them; "" for other tools.
function appToolName(title) {
    const m = /plasmallm(?:__|[:.\s]+)(screenshot|read_log|restart_app|note_send|notes_read|app_status|devices|pixel_person|get_dressed|ui_(?:start|stop|screen|get_item|tap|type|scroll|key|wait_for))\b/.exec(title || "");
    return m ? m[1] : "";
}

// The tablet's file tools (mcp__tablet__<tool>, phone access's shared
// folder); "" for other tools.
function tabletFileTool(title) {
    const m = /tablet(?:__|[:.\s]+)(list_files|get_file|put_file)\b/.exec(title || "");
    return m ? m[1] : "";
}

// Text for a one-line label. Qt's middle and left eliding leave text with a
// line break whole, so it runs past its label and over what's beside it (a
// multi-line command's card); the breaks show as "↵" instead.
function oneLine(text) {
    return (text || "").trim().replace(/\s*\r?\n\s*/g, " ↵ ");
}

// A tool call's title as shown on its card: Claude names MCP tools
// "mcp__<server>__<tool>" (its adapter from 0.119 "<server>: <tool>"), which
// reads better as "<tool> · <server>".
function toolTitle(title) {
    const t = title || "";
    if (t.startsWith("mcp__")) {
        const rest = t.slice(5);
        const separator = rest.indexOf("__");
        if (separator > 0) {
            return rest.slice(separator + 2).replace(/_/g, " ") + " · " + rest.slice(0, separator);
        }
    }
    const named = /^([A-Za-z0-9_.-]+): ([A-Za-z0-9_-]+)$/.exec(t);
    if (named) {
        return named[2].replace(/_/g, " ") + " · " + named[1];
    }
    return t;
}

function toolIcon(kind, title) {
    switch (appToolName(title)) {
    case "screenshot": return "camera-photo";
    case "read_log": return "text-x-log";
    case "restart_app": return "system-reboot";
    case "app_status": return "help-about";
    case "devices": return "smartphone";
    case "pixel_person": return "user-identity";
    case "get_dressed": return "user-identity";
    }
    if (appToolName(title).startsWith("ui_")) {
        return "window"; // the agent's test window
    }
    switch (tabletFileTool(title)) {
    case "list_files": return "folder";
    case "get_file": return "folder-download";
    case "put_file": return "document-send";
    }
    switch (kind) {
    case "read": return "document-preview";
    case "edit": return "document-edit";
    case "delete": return "edit-delete";
    case "move": return "document-save-as";
    case "search": return "edit-find";
    case "execute": return "utilities-terminal";
    case "think": return "help-hint";
    case "fetch": return "globe";
    case "switch_mode": return "games-config-options";
    default: return "tools-symbolic";
    }
}

function optionIcon(kind) {
    switch (kind) {
    case "allow_once": return "dialog-ok-apply";
    case "allow_always": return "dialog-ok-apply";
    case "reject_once": return "dialog-cancel";
    case "reject_always": return "dialog-cancel";
    default: return "";
    }
}

// The numbers in the app's usage warning (AgentSession::usageWarnings'
// words), for the chat's folded line: {chat: 92, plan: [{name: "week",
// percent: 85}]}, chat -1 when it's only the plan's; null when there are
// none (the wording changed).
function usageFacts(text) {
    const chat = /This chat's context is at about \S+ tokens, (\d+)% of the way to /.exec(text);
    const plan = [];
    const windows = /The Claude plan's (.+?) is at (\d+)%/g;
    for (let m = windows.exec(text); m !== null; m = windows.exec(text)) {
        plan.push({name: m[1], percent: Number(m[2])});
    }
    return chat || plan.length > 0 ? {chat: chat ? Number(chat[1]) : -1, plan: plan} : null;
}

// The facts in the code map's answer to a search (CodeMap::briefAboutName's
// words, after AgentSession::sendSearchAnswer's start), for the chat's folded
// line: {name, place: "mock_agent.py:96" (one definition) or places: 3,
// uses, files, named, unused}; null when the wording changed.
function searchFacts(text) {
    const name = /`([^`]+)` \(/.exec(text);
    if (!name) {
        return null;
    }
    const facts = {name: name[1], place: "", places: 0, uses: 0, files: 0, named: 0, unused: false};
    const one = /is defined at (\S+?):(\d+)/.exec(text);
    const several = /is defined (\d+) times/.exec(text);
    if (one) {
        facts.place = one[1].replace(/^.*\//, "") + ":" + one[2];
    } else if (several) {
        facts.places = Number(several[1]);
    }
    const used = /used (\d+) times? in (\d+) files?/.exec(text);
    const named = /never called but named in (\d+) files?/.exec(text);
    if (used) {
        facts.uses = Number(used[1]);
        facts.files = Number(used[2]);
    } else if (named) {
        facts.named = Number(named[1]);
    } else {
        facts.unused = /used nowhere else/.test(text);
    }
    return facts;
}

function formatTokens(n) {
    if (!n) {
        return "0";
    }
    if (n >= 1000000) {
        return (n / 1000000).toFixed(1) + "M";
    }
    if (n >= 1000) {
        return Math.round(n / 1000) + "k";
    }
    return String(n);
}

function lastLines(text, count) {
    if (!text) {
        return "";
    }
    const lines = text.replace(/\s+$/, "").split("\n");
    return lines.length <= count ? lines.join("\n") : lines.slice(lines.length - count).join("\n");
}

function lineCount(text) {
    if (!text) {
        return 0;
    }
    return text.replace(/\s+$/, "").split("\n").length;
}

// Removes ANSI colour/cursor escape sequences from terminal output.
function stripAnsi(text) {
    if (!text) {
        return "";
    }
    return text.replace(/\u001b\[[0-9;?]*[ -\/]*[@-~]/g, "").replace(/\u001b\][^\u0007]*(\u0007|\u001b\\)/g, "").replace(/\r(?!\n)/g, "\n");
}

// Returns the command in a tool call's raw input JSON, if any: `command`
// (Claude's Bash) or `CommandLine` (Antigravity's run_command).
function commandFromRawInput(rawInput) {
    if (!rawInput) {
        return "";
    }
    try {
        const obj = JSON.parse(rawInput);
        if (!obj) {
            return "";
        }
        return typeof obj.command === "string" ? obj.command : typeof obj.CommandLine === "string" ? obj.CommandLine : "";
    } catch (e) {
        return "";
    }
}

// "850 ms", "4.2 s", "1 min 05 s", "1 h 02 min".
function formatDuration(ms) {
    if (ms < 1000) {
        return Math.round(ms) + " ms";
    }
    const s = ms / 1000;
    if (s < 60) {
        return (s < 10 ? s.toFixed(1) : Math.round(s)) + " s";
    }
    const totalSeconds = Math.round(s);
    const minutes = Math.floor(totalSeconds / 60);
    if (minutes < 60) {
        return minutes + " min " + String(totalSeconds % 60).padStart(2, "0") + " s";
    }
    return Math.floor(minutes / 60) + " h " + String(minutes % 60).padStart(2, "0") + " min";
}

// Paths of image files a message mentions, e.g. `docs/shot.png` or
// ![x](assets/logo.svg). Unique, in order of appearance. Spaces in paths are
// not supported (they would make prose ambiguous).
function imagePathsIn(text) {
    if (!text) {
        return [];
    }
    // A path starts only where a run of path characters does (or at "~/",
    // "file://"), which the first group checks, consuming the character
    // before it (V4 has no lookbehind). Tried from every character, a run
    // as long as a base64 blob backtracked for minutes; the paths found are
    // the same.
    const re = /((?=file:\/\/|~\/)|^|[^\w@%+=.,\-\/])(?:file:\/\/)?((?:~\/|\/|\.{1,2}\/)?[\w@%+=.,\-\/]*[\w\-]\.(?:png|jpe?g|gif|webp|svg|bmp))(?![\w\/])/gi;
    const seen = {};
    const out = [];
    let m;
    while ((m = re.exec(text)) !== null) {
        const path = m[2];
        const at = m.index + m[1].length;
        if (/^https?:/i.test(text.slice(Math.max(0, at - 8), at + 8)) || seen[path]) {
            continue;
        }
        seen[path] = true;
        out.push(path);
    }
    return out;
}

// A chat's prompt cache (AgentSession.promptCache, TASKLIST item 60) at `now`
// (ms): {tone: "warm" | "cooling" | "cold", minutes (left, 0 when cold),
// lines (for a tooltip)}, or null when there's nothing to show (another
// agent, or no request yet). Compacted since: cold from the compaction on
// (its coldAt), as the next message sends only the summary. `compactAt`: the session's
// compactBeforeCold, for saying when it will be compacted. `i18n`: the
// caller's, as a .pragma library sees none of its own.
function cacheState(cache, now, compactAt, i18n) {
    // Locale.ShortFormat (QML's enums aren't visible in a .pragma library).
    const shortTime = ms => new Date(ms).toLocaleTimeString(Qt.locale(), 1);
    if (!cache || cache.coldAt === undefined) {
        return null;
    }
    if (cache.compacted) {
        return {
            tone: "cold", minutes: 0,
            lines: [i18n("Prompt cache: cold since the chat was compacted at %1.", shortTime(cache.coldAt)),
                    i18n("The next message sends only the summary, so it costs little.")]
        };
    }
    if (!(cache.tokens > 0)) {
        return null;
    }
    const left = cache.coldAt - now;
    const ttl = cache.ttl * 1000;
    const tokens = formatTokens(cache.tokens);
    const at = shortTime(cache.coldAt);
    if (left <= 0) {
        return {
            tone: "cold", minutes: 0,
            lines: [i18n("Prompt cache: cold since %1.", at),
                    i18n("The next message sends all %1 tokens again, at about 20 times the price of a warm one.", tokens)]
        };
    }
    const minutes = Math.min(Math.ceil(left / 60000), Math.ceil(ttl / 60000));
    // ("min" for one or more: a single function to pass in.)
    const lines = [i18n("Prompt cache: warm for %1 more min (until %2).", minutes, at),
                   i18n("The next message reads its %1 tokens from the cache, at about a tenth of the price.", tokens)];
    if (compactAt > 0 && cache.tokens >= compactAt && cache.ttl >= 1800) {
        const when = shortTime(cache.coldAt - 5 * 60000);
        lines.push(i18n("If it's still idle at %1, Plasma LLM compacts it first (Settings).", when));
    }
    return {tone: left <= ttl / 6 ? "cooling" : "warm", minutes: minutes, lines: lines};
}

// Its colours in the header's words (orange, yellow, blue), on any theme.
function cacheColor(tone) {
    return tone === "cold" ? "#5aaaf0" : tone === "cooling" ? "#f0c846" : "#f68c3c";
}
