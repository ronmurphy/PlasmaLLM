#!/usr/bin/env python3
"""Makes the generated tables of the code map's builtins.cpp and
calledforyou.cpp from the installed Godot, Python and Node, so they are read
from the real thing, never typed (docs/code-map.md). Run it again for newer
ones, in an empty folder:

    godot --headless --dump-extension-api      # writes extension_api.json
    python3 path/to/gen_tables.py

It writes godot_builtins.inc and godot_classes.inc (Godot's built-in types'
methods; every engine class with its parent and virtual methods), python.inc
and js.inc. Paste each over the table of the same name in builtins.cpp or
calledforyou.cpp, and update the versions their comments give.
"""
import json, subprocess, sys, textwrap
d = json.load(open('extension_api.json'))

def pack(entries, width=150, indent='    '):
    out, line = [], indent
    for e in entries:
        piece = e + ','
        if len(line) + len(piece) + 1 > width and line.strip():
            out.append(line.rstrip()); line = indent
        line += piece + ' '
    if line.strip(): out.append(line.rstrip())
    return '\n'.join(out)

def by_method(pairs, order):
    # pairs: (type, method) -> sorted [(method, "Type1 Type2 ...")], types in `order`
    m = {}
    for t, n in pairs:
        m.setdefault(n, []).append(t)
    rows = []
    for n in sorted(m):
        ts = sorted(set(m[n]), key=order.index)
        rows.append('{"%s"_L1, "%s"_L1}' % (n, ' '.join(ts)))
    return rows, len(m), len(pairs)

# --- Godot's built-in types ---
GODOT_ORDER = ['Array','Dictionary','String','StringName','NodePath','Callable','Signal',
  'Vector2','Vector2i','Vector3','Vector3i','Vector4','Vector4i','Color','Rect2','Rect2i',
  'Quaternion','Basis','Transform2D','Transform3D','Plane','AABB','Projection','RID',
  'PackedByteArray','PackedInt32Array','PackedInt64Array','PackedFloat32Array','PackedFloat64Array',
  'PackedStringArray','PackedVector2Array','PackedVector3Array','PackedVector4Array','PackedColorArray']
have = {b['name'] for b in d['builtin_classes'] if b.get('methods')}
assert have == set(GODOT_ORDER), have ^ set(GODOT_ORDER)
gp = [(b['name'], m['name']) for b in d['builtin_classes'] for m in b.get('methods', [])]
rows, nn, np_ = by_method(gp, GODOT_ORDER)
open('godot_builtins.inc','w').write(pack(rows) + '\n')
print('godot builtins: %d names, %d methods' % (nn, np_))

# --- Godot's classes: parent and virtuals ---
cls = sorted(d['classes'], key=lambda c: c['name'])
rows = []
nv = 0
for c in cls:
    v = sorted(m['name'] for m in c.get('methods', []) if m.get('is_virtual'))
    nv += len(v)
    rows.append('{"%s"_L1, "%s"_L1, "%s"_L1}' % (c['name'], c.get('inherits', ''), ' '.join(v)))
open('godot_classes.inc','w').write(pack(rows) + '\n')
print('godot classes: %d, virtual entries %d' % (len(cls), nv))

# --- Python's dict, list, str, set ---
PY_ORDER = ['dict','list','str','set']
pp = [(t, n) for t in PY_ORDER for n in dir(eval(t)) if not n.startswith('_')]
rows, nn, np_ = by_method(pp, PY_ORDER)
open('python.inc','w').write(pack(rows) + '\n')
print('python %s: %d names, %d methods' % (sys.version.split()[0], nn, np_))

# --- JavaScript's Array, Map, Set, String, Promise ---
JS_ORDER = ['Array','Map','Set','String','Promise']
js = subprocess.run(['node','-e','''
const t={Array,Map,Set,String,Promise};const o={};
for(const k in t){const p=t[k].prototype;o[k]=Object.getOwnPropertyNames(p).filter(n=>{const d=Object.getOwnPropertyDescriptor(p,n);return n!=="constructor"&&(typeof d.value==="function"||(d.get&&n==="size"));});}
console.log(JSON.stringify(o))'''], capture_output=True, text=True, check=True).stdout
js = json.loads(js)
# String's old HTML methods (Annex B: anchor, big, blink…) are left out: not common.
# toString, toLocaleString and valueOf are Object's, which a class overrides: another case.
ANNEX_B = {'toString','toLocaleString','valueOf','anchor','big','blink','bold','fixed','fontcolor','fontsize','italics','link','small','strike','sub','sup','substr','trimLeft','trimRight'}
jp = [(t, n) for t in JS_ORDER for n in js[t] if n not in ANNEX_B]
rows, nn, np_ = by_method(jp, JS_ORDER)
open('js.inc','w').write(pack(rows) + '\n')
print('js (node %s): %d names, %d methods' % (subprocess.run(['node','--version'],capture_output=True,text=True).stdout.strip(), nn, np_))
