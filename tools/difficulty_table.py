"""Regenerates the per-mission enemy strength table in code/difficulty_estimate.h from the stock mission and object data.

usage: py -3 tools/difficulty_table.py <mc2srcdata root> <mc2_bv_calibration evaluator exe>

Strength unit = battle value from the existing calculator (code/battle_value.cpp, data/defs/rules/battle_value.fit), evaluated by the
mc2_bv_calibration exe so all BV arithmetic stays in C++: a part with a component list (mech or vehicle csv) is its placed variant's
compute(); a part with only a BattleRating (turret, infantry, truck) is the vehicle profile's vehicleValue().
Every Part of the mission whose TeamID is not the player's (0) counts, spawn groups and reinforcements included.
Also prints the median BV per authored BattleRating of the stock mechs, the calibration of VehiclePerRating in the profile.
"""
import csv
import io
import re
import statistics
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / 'scripts'))
import bv_calibration_report as bvr  # noqa: E402
import console_child  # noqa: E402

REPO = HERE.parent


def variant_ratings(rows):
    """Authored BattleRating per variant: chassis BR plus every item BR (column 11)."""
    chassis_br = 0.0
    for r in rows:
        if len(r) > 4 and r[3] == 'ChassisBR':
            chassis_br = float(r[4] or 0)
    out = []
    for r in rows:
        if r and r[0] == 'VariantID':
            out.append(0.0)
        elif out and r and re.match(r'Item\d+MasterId', r[0]) and len(r) > 12:
            try:
                out[-1] += float(r[11] or 0)
            except ValueError:
                pass
    return [chassis_br + x for x in out]


def evaluate(evaluator, lines):
    res = subprocess.run([str(evaluator), str(REPO / 'data/defs/rules/battle_value.fit')], input='\n'.join(lines) + '\n', text=True,
                         capture_output=True, check=True, **console_child.child_kwargs(redirected=True))
    return [int(x) for x in res.stdout.split()]


def main():
    root, evaluator = Path(sys.argv[1]), Path(sys.argv[2]).resolve()
    tables = {}
    for p in (root / 'objects').glob('*.csv'):
        text = p.read_text(encoding='latin1').replace('\r', '')
        tables[p.stem.lower()] = list(csv.reader(io.StringIO(text)))
    data = list(bvr.variants(tables))
    values = evaluate(evaluator, [bvr.wire(v) for v in data])
    mechs = {}
    for v, bv in zip(data, values):
        mechs.setdefault(v['stem'], []).append(bv)
    ratios = []
    for stem, bvs in mechs.items():
        for bv, br in zip(bvs, variant_ratings(tables[stem])):
            if br > 0 and bv > 0:
                ratios.append(bv / br)
    print('// median BV per BattleRating', round(statistics.median(ratios), 3))
    ratings, parts_by_mission = {}, {}
    for n in range(1, 25):
        txt = (root / 'missions' / f'mc2_{n:02d}.fit').read_text(encoding='latin1').replace('\r', '')
        parts = []
        for b in re.split(r'\n\[Part\d+\]\n', txt)[1:]:
            b = b.split('\n\n')[0]
            team = re.search(r'TeamID = (\d+)', b)
            csv_name = re.search(r'CSVFile = "([^"]*)"', b)
            if not team or int(team.group(1)) == 0 or not csv_name:
                continue
            name = csv_name.group(1).lower()
            var = int(re.search(r'VariantNumber = (\d+)', b).group(1)) if 'VariantNumber' in b else 0
            if name in mechs:
                parts.append(('mech', mechs[name][min(var, len(mechs[name]) - 1)]))
                continue
            rating = None
            for cand in (name, name + 'ry', name + 'carrier', name.replace('carrier', 'c')):
                f = root / 'objects' / f'{cand}.fit'
                if f.exists():
                    m = re.search(r'BattleRating\s*=\s*(\d+)', f.read_text(encoding='latin1'))
                    rating = int(m.group(1)) if m else None
                    break
            if rating is None:
                rating = 25   # no object file for the name: a generic vehicle
            ratings.setdefault(rating, None)
            parts.append(('rating', rating))
        parts_by_mission[n] = parts
    rated = sorted(ratings)
    vehicle_bv = dict(zip(rated, evaluate(evaluator, [f'V {r}' for r in rated]))) if rated else {}
    for n, parts in parts_by_mission.items():
        total = sum(v if kind == 'mech' else vehicle_bv[v] for kind, v in parts)
        print(f'    {{{len(parts)}, {total}}},  // mc2_{n:02d}')
    for name in ('madcat', 'timberwolf', 'bushwacker', 'werewolf', 'vulture', 'atlas'):
        if name in mechs:
            print('// variant BV', name, mechs[name], file=sys.stderr)


main()
