"""Regenerates the per-mission enemy strength table in code/difficulty_estimate.h from the stock mission and object data.

usage: py -3 tools/difficulty_table.py <mc2srcdata root> [--write]

Strength unit = C-bills: a mech is its chassis C-Bills plus every component C-Bills of the placed variant (the same sum the mech lab
prices a variant with); a vehicle, turret or infantry part is its BattleRating times the median C-bills-per-BR of the stock mechs.
Every Part of the mission whose TeamID is not the player's (0) counts, spawn groups and reinforcements included.
"""
import re
import statistics
import sys
from pathlib import Path


def mech_variants(csv_path):
    rows = [r.split(',') for r in csv_path.read_text(encoding='latin1').replace('\r', '').split('\n')]
    chassis = 0
    for r in rows:
        if len(r) > 4 and r[3] == 'ChassisC-Bills':
            chassis = int(float(r[4] or 0))
    variants, cur = [], None
    for r in rows:
        if r and r[0] == 'VariantID':
            cur = {'cost': chassis, 'br': 0.0}
            variants.append(cur)
        elif cur is not None and r and re.match(r'Item\d+MasterId', r[0]) and len(r) > 12:
            try:
                cur['cost'] += int(float(r[12] or 0))
                cur['br'] += float(r[11] or 0)
            except ValueError:
                pass
    chassis_br = 0
    for r in rows:
        if len(r) > 4 and r[3] == 'ChassisBR':
            chassis_br = float(r[4] or 0)
    for v in variants:
        v['br'] += chassis_br
    return variants


def main():
    root = Path(sys.argv[1])
    ratios, mechs = [], {}
    for p in (root / 'objects').glob('*.csv'):
        try:
            vs = mech_variants(p)
        except Exception:
            continue
        if vs:
            mechs[p.stem.lower()] = vs
            ratios += [v['cost'] / v['br'] for v in vs if v['br'] > 0 and v['cost'] > 0]
    per_br = round(statistics.median(ratios))
    out = {}
    unresolved = {}
    for n in range(1, 25):
        txt = (root / 'missions' / f'mc2_{n:02d}.fit').read_text(encoding='latin1').replace('\r', '')
        parts = re.split(r'\n\[Part\d+\]\n', txt)[1:]
        total, units = 0, 0
        for b in parts:
            b = b.split('\n\n')[0]
            team = re.search(r'TeamID = (\d+)', b)
            if not team or int(team.group(1)) == 0:
                continue
            csv = re.search(r'CSVFile = "([^"]*)"', b)
            if not csv:
                continue
            name = csv.group(1).lower()
            var = int(re.search(r'VariantNumber = (\d+)', b).group(1)) if 'VariantNumber' in b else 0
            cost = None
            if name in mechs:
                vs = mechs[name]
                cost = vs[min(var, len(vs) - 1)]['cost']
            else:
                for cand in (name, name + 'ry', name + 'carrier', name.replace('carrier', 'c')):
                    f = root / 'objects' / f'{cand}.fit'
                    if f.exists():
                        m = re.search(r'BattleRating\s*=\s*(\d+)', f.read_text(encoding='latin1'))
                        if m:
                            cost = int(m.group(1)) * per_br
                        break
            if cost is None:   # no object file for the name: a generic vehicle, 25 BR
                unresolved[name] = unresolved.get(name, 0) + 1
                cost = 25 * per_br
            total += cost
            units += 1
        out[n] = (units, total)
    print('// cost per BR', per_br)
    for n, (u, t) in out.items():
        print(f'    {{{u}, {t}}},  // mc2_{n:02d}')
    if unresolved:
        print('// unresolved (not counted):', dict(sorted(unresolved.items(), key=lambda kv: -kv[1])[:15]), file=sys.stderr)
    for name in ('madcat', 'timberwolf', 'bushwacker', 'werewolf', 'vulture', 'atlas'):
        if name in mechs:
            print('// variant costs', name, [v['cost'] for v in mechs[name]], file=sys.stderr)


main()
