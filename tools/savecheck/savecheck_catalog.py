#!/usr/bin/env python3
"""Offline model of the purchase catalog a save loads against, for tools/savecheck/savecheck_restore.cpp (headless owner-save restore check).

Reads (never writes): the saves, stock.mc2pak (release data), the owner's mods dir. Emits, per save and per code state, the candidate list and the saved
inventory entries for savecheck_restore. Rules mirrored from code/logisticsdata_init.cpp loadVariants (buildings.csv MECH/VEHICLE rows, package chassis,
compat-only chassis), code/purchase_catalog.h (compatOnlyStems, sameStem), mclib/campaign_mods.h (layer order), mclib/vfs.cpp (which packs mount).
It is a MODEL of the engine's catalog (no engine runs): every verdict is [MEASURED on the model], not a game load.
Modes: base_off = unfixed code, session without @purchase-all; base_on = unfixed code, session with @purchase-all; tip = fixed code (74ade10f88).
"""
import csv, io, json, os, re, sys, zipfile, glob, pathlib

MODS = pathlib.Path(os.environ.get('SAVECHECK_MODS', 'A:/Games/mc2-opengl/mc2-win64-v0.4/mods'))
STOCK = os.environ.get('SAVECHECK_STOCK', 'G:/mc2-installs/pc-lane-07/paks/stock.mc2pak')
COMPAT_BASES = ('mc2x-compat', 'mco-compat')
ALIAS = {'jevelin': 'javelin', 'javelin': 'jevelin'}


def parse_fit(path):
    blocks, cur = {}, None
    for ln in open(path, encoding='latin-1'):
        ln = ln.rstrip('\r\n')
        m = re.match(r'\[(.+)\]', ln)
        if m:
            cur = m.group(1)
            blocks.setdefault(cur, {})
            continue
        m = re.match(r'(\w+(?:\[\d+\])?)\s+(\w+)\s*=\s*(.*)', ln)
        if m and cur is not None:
            v = m.group(3).strip()
            if v.startswith('"') and v.endswith('"'):
                v = v[1:-1]
            blocks[cur][m.group(2)] = v
    return blocks


def split_ids(s):
    return [i for i in re.split(r'[,;]', s or '') if i and i != '-' and re.fullmatch(r'[A-Za-z0-9_\-@.]+', i) and i not in ('.', '..')]


class Layer:
    def __init__(self, id_):
        self.id = id_
        self.files = {}   # lower key -> path
        if id_ == 'stock':
            z = zipfile.ZipFile(STOCK)
            self.z = z
            for n in z.namelist():
                self.files[n.lower()] = n
        else:
            self.z = None
            root = MODS / id_
            for p in (root / 'data').rglob('*'):
                if p.is_file():
                    self.files[p.relative_to(root).as_posix().lower()] = p

    def read(self, key):
        v = self.files.get(key.lower())
        if v is None:
            return None
        return (self.z.read(v) if self.z else open(v, 'rb').read()).decode('latin-1')


_layers = {}
def layer(id_):
    if id_ not in _layers:
        _layers[id_] = Layer(id_)
    return _layers[id_]


def modjson(id_):
    try:
        return json.load(open(MODS / id_ / 'mod.json', encoding='utf-8'))
    except Exception:
        return {}


def mod_installed(id_):
    return (MODS / id_ / 'mod.json').is_file()


def rows_of(txt):
    return list(csv.reader(io.StringIO(txt)))


def stock_stems_of_buildings(txt):
    return [r[0].lower() for r in rows_of(txt)[1:] if len(r) > 4 and r[3] in ('MECH', 'VEHICLE') and r[0]]


def same_stem(a, b):
    a, b = a.lower(), b.lower()
    return a == b or ALIAS.get(a) == b


def asset_packs():
    """Installed campaign-free packs with units (vfs.cpp installedAssets): mount in every mode except stock needs mountForStock."""
    out = []
    for d in sorted(p.name for p in MODS.iterdir() if p.is_dir()):
        mj = modjson(d)
        if not mj or mj.get('type') == 'campaign' or mj.get('campaign'):
            continue
        if d in ('mc2-industrial-kit', 'mc2-vehicle-kit'):
            continue
        data = MODS / d / 'data'
        units = 'package_chassis' in mj.get('capabilities', []) or (data / 'objects').exists() or (data / 'defs' / 'equipment').exists()
        campaign = bool(mj.get('campaign')) or (data / 'campaign').exists() or (data / 'campaigns').exists()
        if mj.get('type') == 'assets' and units and not campaign:
            out.append(d)
    return out


def package_stems(pack):
    """Stems of the package chassis a pack registers (data/defs/chassis/**/chassisdef.fit Stem)."""
    out = []
    mj = modjson(pack)
    if 'package_chassis' not in mj.get('capabilities', []):
        return out
    for k in layer(pack).files:
        if k.startswith('data/defs/chassis/') and k.endswith('chassisdef.fit'):
            m = re.search(r'^\s*st\s+Stem\s*=\s*"([^"]*)"', layer(pack).read(k), re.M)
            if m:
                out.append(m.group(1).lower())
    return out


def infer_mod(campaign_name):
    """The installed campaign mod(s) whose data/campaign/*.fit carries this CampaignName (for a save that records no ActiveMod)."""
    out = []
    for d in sorted(p.name for p in MODS.iterdir() if p.is_dir()):
        if modjson(d).get('type') != 'campaign':
            continue
        for k in layer(d).files:
            if k.startswith('data/campaign/') and k.endswith('.fit'):
                m = re.search(r'^\s*st\s+CampaignName\s*=\s*"([^"]*)"', layer(d).read(k) or '', re.M)
                if m and m.group(1) == campaign_name:
                    out.append(d)
                    break
    return out


def context(blocks, purchase_all_session, infer=False):
    g = blocks.get('General', {})
    recorded = 'ActiveMod' in g and 'ModDeps' in g
    active = '' if g.get('ActiveMod', '-') in ('-', '') else g['ActiveMod']
    deps = split_ids(g.get('ModDeps', ''))
    inferred = []
    if infer and not recorded:
        inferred = infer_mod(g.get('CampaignName', ''))
        if inferred:
            active = inferred[0]
    stock_mode = not active
    # layers, highest priority first: active campaign mod, its own deps, selected add-ons, compat base, compat-core, stock
    stack = []
    def push(i):
        if i and i not in stack and (i == 'stock' or mod_installed(i)):
            stack.append(i)
    if active:
        push(active)
        for d in modjson(active).get('dependencies', []):
            for i in split_ids(d):
                push(i)
    for i in deps:
        if i not in COMPAT_BASES:
            push(i)
    bases = [i for i in ([d for d in modjson(active).get('dependencies', []) if d in COMPAT_BASES] if active else []) + deps if i in COMPAT_BASES]
    for i in bases:
        push(i)
    if bases:
        push('compat-core')
    # campaign-free packs (vfs.cpp): every installed asset pack in a mod campaign; only the defaults and selected ones in stock mode
    mounted_pk = []
    depsel = ','.join(deps)
    for p in asset_packs():
        if not stock_mode or p in ('bt2018_mechs', 'mw5_mechs', 'mw5-vehicles') or p in deps:
            mounted_pk.append(p)
    stack = [s for s in stack] + [p for p in mounted_pk if p not in stack]
    push('stock')
    return dict(recorded=recorded, inferred=inferred, active=active, deps=deps, stock_mode=stock_mode, stack=stack, bases=bases, packs=mounted_pk, purchase_all_session=purchase_all_session)


def find_file(stack, key):
    for lid in stack:
        if layer(lid).files.get(key.lower()) is not None:
            return lid
    return None


def variant_names(txt):
    rows = rows_of(txt)
    out, r = [], 22
    while r < len(rows) and len(rows[r]) > 1 and rows[r][0].strip().lower() == 'variantname' and rows[r][1].strip():
        out.append(rows[r][1].strip())
        r += 97
    return out


def build_catalog(ctx, saved_stems, fixed):
    stack = ctx['stack']
    # buildings.csv: whole file from the highest layer that has it
    # stock campaign: a compat kit mounts its mech art and chassis CSVs only (vfs.cpp stockCompatModels), never its buildings.csv
    win = 'stock' if ctx['stock_mode'] else find_file(stack, 'data/art/buildings.csv')
    row_stems = stock_stems_of_buildings(layer(win).read('data/art/buildings.csv'))
    pkg = []
    for p in ctx['packs']:
        pkg += package_stems(p)
    stems = list(dict.fromkeys(row_stems + pkg))
    taken = list(stems)
    # compat-only chassis (stock campaign only, compat mounts only)
    added = []
    if ctx['stock_mode']:
        purchase_all = ctx['purchase_all_session']
        if purchase_all or (fixed and saved_stems):
            cand = []
            for lid in stack:
                if lid in COMPAT_BASES or lid == 'compat-core':
                    for k in layer(lid).files:
                        m = re.fullmatch(r'data/objects/([^/]+)\.csv', k)
                        if m and find_file(stack, k) in COMPAT_BASES + ('compat-core',) and k not in layer('stock').files and any(('data/tgl/' + m.group(1) + '.ini') in layer(x).files for x in stack if x in COMPAT_BASES + ('compat-core',)):
                            cand.append(m.group(1))
            uniq = []
            for s in cand:
                if not any(same_stem(s, t) for t in taken) and not any(same_stem(s, u) for u in uniq):
                    uniq.append(s)
            for s in uniq:
                if not purchase_all and not any(same_stem(s, w) for w in saved_stems):
                    continue
                txt = layer(find_file(stack, f'data/objects/{s}.csv')).read(f'data/objects/{s}.csv')
                if variant_names(txt):
                    added.append(s)
    stems += added
    cands = []
    for s in stems:
        key = f'data/objects/{s}.csv'
        lid = find_file(stack, key)
        if lid is None and s in ALIAS:
            key = f'data/objects/{ALIAS[s]}.csv'
            lid = find_file(stack, key)
        names = variant_names(layer(lid).read(key)) if lid else []
        pack = '' if lid in (None, 'stock') else lid
        if not names:
            names = [s]
        for n in names:
            cands.append((pack, f'data/objects/{s}.csv', n, 1))
    return cands, dict(winner_buildings=win, row_stems=len(row_stems), package=len(pkg), compat_only=added)


def entries_of(blocks):
    g = blocks.get('General', {})
    n = int(g.get('InventoryCount', 0) or 0)
    out = []
    for i in range(n):
        b = blocks.get(f'Inventory{i}')
        if b is None:
            out.append((i, None, None, None, None, None))
            continue
        d = b.get('Designer')
        out.append((i, b.get('Chassis', ''), b.get('PurchasePack'), b.get('Variant', ''), -1 if d is None else (1 if d.upper() == 'TRUE' else 0)))
    return out


def saved_variants(blocks):
    out = []
    n = int(blocks.get('General', {}).get('VariantCount', 0) or 0)
    for i in range(n):
        b = blocks.get(f'Variant{i}', {})
        ch = b.get('Chassis') or b.get('LayoutChassis')
        if ch:
            out.append((b.get('PurchasePack') or '', ch, b.get('VariantName', '')))
    return out


def stem_of(path):
    return re.sub(r'\.[^.]*$', '', re.split(r'[\\/]', path)[-1]).lower()


def emit(save_dir, mode, out):
    infer = mode.endswith('_mod')
    mode = mode.replace('_mod', '')
    fixed = mode == 'tip'
    pa = mode == 'base_on'
    meta = {}
    for p in sorted(glob.glob(save_dir + '/*.fit')):
        name = os.path.basename(p)
        blocks = parse_fit(p)
        ctx = context(blocks, pa, infer)
        ents = entries_of(blocks)
        svars = saved_variants(blocks)
        want = list(dict.fromkeys(stem_of(e[1]) for e in ents if e[1]) | dict.fromkeys(stem_of(v[1]) for v in svars))
        cands, info = build_catalog(ctx, want, fixed)
        present = {stem_of(c[1]) for c in cands}
        # saved custom variants join the catalog when their chassis is in it (readSavedVariants rejects the rest)
        for pack, ch, vn in svars:
            if any(same_stem(stem_of(ch), s) for s in present):
                real = next(c for c in cands if same_stem(stem_of(c[1]), stem_of(ch)))
                cands.append((pack, real[1], vn, 0))
        out.write(f'S\t{name}\n')
        for c in cands:
            out.write('C\t%s\t%s\t%s\t%d\n' % c)
        for e in ents:
            if e[1] is None:
                continue
            out.write('E\t%d\t%s\t%s\t%s\t%d\n' % (e[0], e[1], e[2] if e[2] is not None else '-', e[3], e[4]))
        meta[name] = dict(ctx={k: v for k, v in ctx.items() if k != 'stack'}, stack=ctx['stack'], info=info, missing_blocks=[e[0] for e in ents if e[1] is None], entries=len(ents))
    return meta


if __name__ == '__main__':
    save_dir, mode, out_path, meta_path = sys.argv[1:5]
    with open(out_path, 'w', encoding='utf-8', newline='\n') as f:
        meta = emit(save_dir, mode, f)
    json.dump(meta, open(meta_path, 'w'), indent=1)
