#!/usr/bin/env python3
"""TSan data-race pair extractor (extends E:/mc2-live/proofs/tsan-overlap-1/dedupe.py) and tsan-pairs.md writer.

  py -3 tools/tsan_pairs.py --md OUT.md [--census LOG ...] [--json OUT.json] [--title T] TSAN_REPORT...

Reads raw ThreadSanitizer report files (tsan-<mission>-<k>.<pid>), dedupes data races by (our-code write frame,
our-code read frame), lists non-race report kinds, folds the MC2_SIM_OVERLAP_AUDIT=2 census lines
('[SIM_OVERLAP v1] VIOLATION census site="..." count=N' or first-of-site 'VIOLATION kind site=...') into a read-set
table, and prints the historical pair table (pairs fixed on origin/main, with their fix commits).
"""
import argparse
import collections
import json
import posixpath
import re
import sys

FRAME = re.compile(r'^\s*#\d+ (.*?) (/\S+?):(\d+)(?::\d+)? \(')
ACCESS = re.compile(r'^\s*(Previous )?(?i:(write|read|atomic write|atomic read)) of size (\d+) at (0x[0-9a-f]+) by (main thread|thread T\d+)')
MISSION = re.compile(r'(mc2_\d+)')
CENSUS = re.compile(r'\[SIM_OVERLAP v1\] VIOLATION census site="([^"]*)" count=(\d+)')
FIRST = re.compile(r'\[SIM_OVERLAP v1\] VIOLATION (\S+) site=(.*?) count=(\d+)')

# (pair, fix commit(s) on origin/main, run that found it)
HISTORY = [
    ("turn++ (mission_update.cpp:1176) vs GameTacMap::render gametacmap.cpp:182", "18c24e5886", "tsan-overlap-1"),
    ("turn++ vs gpuprof breadcrumb vk_render_infra.cpp:500", "18c24e5886", "tsan-overlap-1"),
    ("scenarioTime (mission_update.cpp:275) vs pilot_drive.cpp:659 validateSession", "18c24e5886", "tsan-overlap-1"),
    ("scenarioTime vs Mech3DAppearance render mech3d_render.cpp:469", "18c24e5886", "tsan-overlap-1"),
    ("BldgAppearance selected/teamId/homeTeamRelationship (bdactor.cpp:814-819) vs bdactor_render.cpp:98-351 (4 pairs)", "18c24e5886", "tsan-overlap-1"),
    ("mc2_hitch2::ScopeTable add/reset (hitch_stats.h:179-195, gos_smoke.cpp:281) main vs present worker (2 sub-reports)", "18c24e5886", "tsan-overlap-1"),
    ("scenarioTime (mission_update.cpp:275) vs ControlGui::renderChatText controlgui_chat.cpp:338", "56373d79c0", "separation-3"),
    ("TG_Shape::lastTurnTransformed (turn) vs TG_Shape::Touch via TreeAppearance::render", "56373d79c0", "separation-3"),
    ("render-vs-sim race, GameObject renderView position (3 races)", "425664599 (merge 35853b9199 race-fix-1)", "linux-imgui-tsan-1"),
    ("Linux imgui TSan fix (mechcmd2_cmdline.cpp / mechcmd2_frame.cpp)", "merge 3b8441537d linux-imgui-tsan-1", "linux-imgui-tsan-1"),
    ("File::lastError and VFS counters (mclib/file.cpp, vfs.cpp)", "merge c3a10d0c15 sidecar-race-1", "sidecar-race-1"),
]


def norm(path):
    return posixpath.normpath(re.sub(r'.*?/src/(build64-tsan/\.\./)?', '', path))


def ours(frames):
    for fn, path, line in frames:
        if '/src/' in path and '/usr/' not in path and '3rdparty' not in path and '_deps' not in path:
            return fn, norm(path) + ':' + line
    return None, None


def parse_reports(text, mission):
    """Return (races, others): races = list of dicts, others = Counter of non-race report kinds."""
    races, others = [], collections.Counter()
    for blk in text.split('WARNING: ThreadSanitizer: ')[1:]:
        blk = blk.split('SUMMARY:')[0]
        kind = blk.split('(pid')[0].strip()
        if kind != 'data race':
            others[f'{kind} {mission}'] += 1
            continue
        accs, cur = [], None
        for ln in blk.split('\n'):
            m = ACCESS.match(ln)
            if m:
                cur = {'op': m.group(2).lower(), 'thr': m.group(5), 'frames': []}
                accs.append(cur)
                continue
            if ln.strip() == '' and cur is not None and cur['frames']:
                cur = None
            fm = FRAME.match(ln)
            if fm and cur is not None:
                cur['frames'].append(fm.groups())
        if len(accs) < 2:
            others[f'incomplete data race (truncated report, {len(accs)} access) {mission}'] += 1
            continue
        a, b = accs[0], accs[1]
        ao, bo = ours(a['frames']), ours(b['frames'])
        if (a['op'].endswith('read') and b['op'].endswith('write')) or (a['op'] == b['op'] and str(ao[1]) > str(bo[1])):
            a, b, ao, bo = b, a, bo, ao  # canonical order: writer first
        loc = re.search(r'Location is (.*)', blk)
        races.append({'key': (ao[1], bo[1], a['op'], b['op']), 'a': (a['op'], ao[0], ao[1], a['thr']),
                      'b': (b['op'], bo[0], bo[1], b['thr']), 'loc': loc.group(1)[:120] if loc else '',
                      'sample': blk[:2600], 'mission': mission})
    return races, others


def dedupe(races):
    out = collections.OrderedDict()
    for r in races:
        e = out.setdefault(r['key'], {'a': r['a'], 'b': r['b'], 'loc': r['loc'], 'sample': r['sample'], 'count': 0, 'missions': set()})
        e['count'] += 1
        e['missions'].add(r['mission'])
    return list(out.values())


def parse_census(text):
    """Distinct audit sites with their last-seen count. Census tables win over first-of-site lines."""
    sites = {}
    for m in CENSUS.finditer(text):
        sites[m.group(1)] = int(m.group(2))
    for m in FIRST.finditer(text):
        if m.group(1) == 'census':
            continue
        sites.setdefault(f'{m.group(1)} {m.group(2).strip()}', 0)
    return sites


def render_md(title, deduped, others, census, files, frames_note=''):
    L = [f'# {title}', '']
    L.append(f'Source report files: {len(files)}. {frames_note}'.rstrip())
    L += ['', '## 1. Historical pairs (fixed, with fix commits on origin/main)', '', '| # | Pair | Fix | Found by |', '|---|---|---|---|']
    for i, (p, fix, run) in enumerate(HISTORY, 1):
        L.append(f'| {i} | {p} | {fix} | {run} |')
    L += ['', '## 2. Residual pairs on this run', '']
    incomplete = sum(v for k, v in others.items() if k.startswith('incomplete data race'))
    if incomplete:
        L.append(f'INCOMPLETE: {incomplete} truncated data-race warning(s) could not be parsed; the absence of pairs below proves nothing.')
        L.append('')
    if not deduped and not incomplete:
        L.append('None: no data-race report in the run (setup-noise suppressions in tools/box/tsan.supp are third-party only).')
    else:
        L += ['| # | Write | Read | Data | Reports | Missions |', '|---|---|---|---|---|---|']
        for i, r in enumerate(deduped, 1):
            L.append(f"| {i} | {r['a'][2]} {r['a'][1]} ({r['a'][3]}) | {r['b'][2]} {r['b'][1]} ({r['b'][3]}) | {r['loc']} | {r['count']} | {', '.join(sorted(r['missions']))} |")
    if others:
        L += ['', 'Non-race reports: ' + ', '.join(f'{k} x{v}' for k, v in sorted(others.items()))]
    L += ['', '## 3. MC2_SIM_OVERLAP_AUDIT=2 census read set (render-side reads of sim-owned data while the worker runs)', '']
    if not census:
        L.append('No census log supplied.')
    else:
        L += ['| site | hits |', '|---|---|']
        for s, c in sorted(census.items(), key=lambda kv: (-kv[1], kv[0])):
            L.append(f'| `{s}` | {c} |')
    return '\n'.join(L) + '\n'


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('reports', nargs='*')
    ap.add_argument('--md')
    ap.add_argument('--json')
    ap.add_argument('--census', action='append', default=[])
    ap.add_argument('--title', default='TSan sim-write / draw-read pairs')
    ap.add_argument('--note', default='')
    a = ap.parse_args(argv)
    races, others = [], collections.Counter()
    for f in a.reports:
        mm = MISSION.search(f.replace('\\', '/').rsplit('/', 1)[-1])
        r, o = parse_reports(open(f, errors='replace').read(), mm.group(1) if mm else '?')
        races += r
        others.update(o)
    deduped = dedupe(races)
    census = {}
    for f in a.census:
        census.update(parse_census(open(f, errors='replace').read()))
    if a.json:
        json.dump({'races': [dict(r, missions=sorted(r['missions'])) for r in deduped], 'other_reports': dict(others), 'census': census},
                  open(a.json, 'w'), indent=1)
    md = render_md(a.title, deduped, others, census, a.reports, a.note)
    if a.md:
        open(a.md, 'w', encoding='utf-8').write(md)
    else:
        sys.stdout.write(md)
    print(f'pairs={len(deduped)} reports={len(races)} other={sum(others.values())} census_sites={len(census)}', file=sys.stderr)
    return 1 if any(k.startswith('incomplete data race') for k in others) else 0


if __name__ == '__main__':
    sys.exit(main())
