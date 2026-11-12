#!/usr/bin/env python3
"""Print the character roster of the inFAMOUS 2 EBOOT.

    list_characters.py /path/to/EBOOT.elf [--all] [--json]

Two sources, both read from the ELF alone:

  1. The engine's class registry (gen_symbols.py builds it into a temporary
     directory, ~4 s, nothing is written under work/runs/): every class that
     derives from CPo (the "playable object" base: CStep, CNpc, CHero, CBeast,
     CDeadDropBird, tools, turret, binoculars...) plus every class named like a
     tactic / skill / buddy. With vtable, constructor, Create, object size.
  2. The name tables that hold the story characters. Kuo, Nix, Bertrand, John...
     are NOT classes: the string tables below name them.
       - progress markers  (NpcKuoFbi, NpcNix, NpcLaroche, NpcJohn, ...)
       - 3-letter voice/actor codes (Hro Zek Jhn Kes Kuo Nix Clk Brt ...)
       - full first names (Zeke John Kessler Kuo Nix Clackity ...)
       - buddy voice groups (AssistBuddy, Kuo, Nix, Militia, Ice, Cop, ...)
     A table is found by anchor string (no fixed address), so a different
     disc build still works as long as the strings exist.

Output holds strings from the game: keep it out of git.
"""
import argparse
import json
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import gen_symbols as g

# (label, first entry, last entry or None = until the pointers stop)
TABLES = [
    ('progress markers', 'NewGame', 'GameComplete'),
    ('actor codes (3 letters)', 'Imposter', 'Pm3'),
    ('actor names', 'Zeke', 'Sara'),
    ('buddy voice groups', 'HelperEvil', 'Nix'),
]

ROSTER_RE = r'(Tactic|Skill|Buddy|Escort|Follow)'


def cstr(img, ea):
    o = ea - img.base
    return img.mem[o:img.mem.find(b'\0', o)].decode('latin1')


def find_table(img, first, last):
    """Find a pointer array whose entries are strings and which contains first..last."""
    pat = first.encode() + b'\0'
    at = 0
    cands = []
    while True:
        at = img.mem.find(pat, at)
        if at < 0:
            break
        if at == 0 or img.mem[at - 1] == 0:
            cands.append(img.base + at)
        at += 1
    for sea in cands:
        # first pointer to that string, in a data range
        import struct
        ptn = struct.pack('>I', sea)
        i = img.mem.find(ptn)
        while i >= 0:
            ea = img.base + i
            out = []
            while True:
                p = img.u32(ea)
                if not p or not img.valid(p):
                    break
                s = cstr(img, p)
                if not s or not s.isprintable() or len(s) > 64:
                    break
                out.append((ea, p, s))
                ea += 4
                if last and s == last:
                    break
            names = [x[2] for x in out]
            if names and names[0] == first and (last is None or names[-1] == last):
                return out
            i = img.mem.find(ptn, i + 1)
    return None


def run_index(elf):
    d = tempfile.mkdtemp(prefix='ps3re-')
    r = subprocess.run([sys.executable, '-I', os.path.join(HERE, 'gen_symbols.py'),
                        '--elf', elf, '--out', d], capture_output=True, text=True, check=False)
    if r.returncode:
        sys.exit('gen_symbols failed: ' + r.stderr.strip().splitlines()[-1])
    with open(os.path.join(d, 'symbols.json')) as f:
        data = json.load(f)
    for n in os.listdir(d):
        os.remove(os.path.join(d, n))
    os.rmdir(d)
    return data


def chain(classes, n):
    out = []
    while n:
        out.append(n)
        n = classes[n]['parent']
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
    ap.add_argument('elf')
    ap.add_argument('--all', action='store_true', help='all 553 classes, not just the roster')
    ap.add_argument('--json', action='store_true')
    a = ap.parse_args()
    if not os.path.isfile(a.elf):
        sys.exit('no such file: ' + a.elf)

    sym = run_index(a.elf)
    classes = sym['classes']
    import re
    rx = re.compile(ROSTER_RE)
    rows = []
    for n in sorted(classes, key=lambda k: classes[k]['id']):
        c = classes[n]
        ch = chain(classes, n)
        cpo = 'CPo' in ch
        if not (a.all or cpo or rx.search(n)):
            continue
        rows.append(dict(
            name=n, id=c['id'], parent=c['parent'], po=cpo, size=c.get('size'),
            create=c.get('create'), ctor=c.get('ctor'), vtables=c['vtables'][:1]))

    img = g.Image(a.elf)
    tables = {}
    for label, first, last in TABLES:
        t = find_table(img, first, last)
        tables[label] = None if t is None else dict(
            addr='0x%X' % t[0][0], entries=[dict(slot='0x%X' % e, str='0x%X' % p, name=s) for e, p, s in t])

    if a.json:
        json.dump(dict(classes=rows, tables=tables), sys.stdout, indent=1)
        return

    def h(v):
        if v is None:
            return '-'
        return v if isinstance(v, str) else '0x%X' % v

    print('# classes (%d)  columns: id name <parent size ctor Create vtable' % len(rows))
    for r in rows:
        sz = r['size']
        print('%4d %-26s <%-14s %-7s ctor %-10s create %-10s vt %s%s' % (
            r['id'], r['name'], r['parent'] or '-', h(sz) if sz else '-',
            h(r['ctor']), h(r['create']), ','.join(r['vtables']) or '-',
            '  [CPo]' if r['po'] else ''))
    for label, t in tables.items():
        print()
        if t is None:
            print('# %s: not found' % label)
            continue
        print('# %s @ %s (%d)' % (label, t['addr'], len(t['entries'])))
        print('  ' + ' '.join(e['name'] for e in t['entries']))


if __name__ == '__main__':
    main()
