#!/usr/bin/env python3
"""Fills the load-result columns of the owner-save REPORT.md table from savecheck_restore outputs.
usage: savecheck_report.py <orig REPORT.md> <work dir holding out_*.txt and meta_*.json> <out REPORT.md> <header text file>"""
import collections, json, sys

def load(path):
    d = collections.OrderedDict()
    for ln in open(path, encoding='utf-8'):
        f = ln.rstrip('\n').split('\t')
        if f[0] == 'N':
            d.setdefault(f[1], dict(exact=0, stock=0, dropped=0, n=0, dl=[]))
        if f[0] == 'R':
            s = d.setdefault(f[1], dict(exact=0, stock=0, dropped=0, n=0, dl=[]))
            s[f[3]] += 1
            s['n'] += 1
            if f[3] == 'dropped':
                s['dl'].append(f[4])
    return d

def verdict(s):
    if s['dropped'] == 0 and s['stock'] == 0:
        return 'RESTORES_CLEAN'
    parts = []
    if s['dropped']:
        parts.append('%d of %d dropped' % (s['dropped'], s['n']))
    if s['stock']:
        parts.append('%d on stock loadout' % s['stock'])
    return 'RESTORES_WITH_NOTICE (%s)' % ', '.join(parts)

def main():
    orig, work, out, head = sys.argv[1:5]
    L = {m: load(f'{work}/out_{m}.txt') for m in ('base_off', 'base_on', 'tip', 'base_off_mod', 'tip_mod')}
    M = json.load(open(f'{work}/meta_tip.json'))
    MM = json.load(open(f'{work}/meta_tip_mod.json'))
    lines = open(orig, encoding='utf-8').read().splitlines()
    o = [open(head, encoding='utf-8').read().rstrip('\n'), '']
    o.append('| save | mtime | campaign | ActiveMod | mission | unfixed 0.1.4 (29b8dda30d) | hotfix (74ade10f88) | repaired by hotfix | static note |')
    o.append('|---|---|---|---|---|---|---|---|---|')
    tally = collections.Counter()
    for ln in lines:
        if not ln.startswith('| ') or ln.startswith('| save ') or not ln.split('|')[1].strip().endswith('.fit'):
            continue
        c = [x.strip() for x in ln.strip().strip('|').split('|')]
        name = c[0]
        if name not in L['tip']:
            o.append(f'| {name} | {c[1]} | {c[2]} | {c[3]} | {c[4]} | CANNOT_CLASSIFY | CANNOT_CLASSIFY | - | not parsed |')
            tally['CANNOT_CLASSIFY'] += 1
            continue
        b, t = L['base_off'][name], L['tip'][name]
        bon = L['base_on'][name]
        fixed = (b['dropped'] > t['dropped'])
        note = c[6] if len(c) > 6 else ''
        ctx = M[name]['ctx']
        if t['n'] == 0:
            note = (note + ' no inventory to restore.').strip()
        if not ctx['recorded']:
            tm = L['tip_mod'][name]
            note = (note + ' Records no ActiveMod/ModDeps, so the game loads it under whatever mod the session has active; verdict above is a session with NO campaign mod. ').strip() + ' '
            if MM[name]['ctx']['inferred']:
                note += 'With campaign mod %s active: %s. ' % (MM[name]['ctx']['inferred'][0], verdict(tm))
            else:
                note += 'No installed campaign mod carries this campaign name; same verdict in any session. '
        if t['dropped']:
            stems = collections.Counter(x.rsplit('(', 1)[-1].rstrip(')') for x in t['dl'])
            note += 'Dropped chassis: ' + ', '.join('%s x%d' % kv for kv in stems.most_common(8)) + '. '
        if bon['dropped'] != b['dropped']:
            note += 'With @purchase-all on at load, unfixed code drops %d. ' % bon['dropped']
        v_b, v_t = verdict(b), verdict(t)
        tally[v_t.split(' ')[0]] += 1
        o.append(f"| {name} | {c[1]} | {c[2]} | {c[3]} | {c[4]} | {v_b} | {v_t} | {'YES (%d mech restored)' % (b['dropped'] - t['dropped']) if fixed else 'no change'} | {note.strip()} |")
    o.append('')
    o.append('Totals (hotfix verdicts): ' + ', '.join('%s %d' % kv for kv in sorted(tally.items())) + '.')
    open(out, 'w', encoding='utf-8', newline='\n').write('\n'.join(o) + '\n')

main()
