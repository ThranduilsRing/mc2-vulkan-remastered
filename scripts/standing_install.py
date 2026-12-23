#!/usr/bin/env python3
"""The standing install of a lane place (owner 12-23 08:43: "It should only be deploying the exe to a lane folder").

Each place where a lane works owns one install that stays: <lane root>/pc-lane-NN for A:/Games/mc2-slotNN, <lane root>/wt-pool-NN for a pool tree
(smoke_lib/paths.py). A second one, `<place>-b`, is made at first need (a baseline whose shaders or data differ, a second player) and stays too.
Until 12-23 each lane made a new install: 2.5 GB and 38,000 file names each time.

When another lane gets the place, `refresh` puts the install back to the lean seed's state and writes only what differs:
  * a file shared with the seed is right when it IS the seed's file (same file number); if a deploy put another file there, it is linked again
  * a private copy is right when its stamp (file number, size, time, NTFS change time) is the one the last refresh wrote down; else it is copied again
  * every other file goes. What a lane made or changed itself (saves, options, logs, kept exes) is moved to <lane root>/_left/<place>/<time>; that goes
    when it is a day old and nobody has the place. Only what a deploy wrote and nobody changed since, bakes, files in the shared mod packs, pdbs and dlls are deleted;
    crash dumps go to the crash archive. The three shared mod packs stay while each file is the one their store lists.
Nothing is written in place: a changed file is a new file with the old name, so the seed and other installs never see a write.
`cache/` is emptied at each change of lane, so no bake of another lane's build is ever read from an install. (The big terrain and shadow bakes are in the
per-mission user folders, by content key, not here.)
`.refresh_in_progress` is there from before the first write to the end. Found at the start, no stamp is believed and every private copy is compared by hash.

  py -3 scripts/make-isolated-deploy.py --from <seed> --to <place install> --for <branch>    makes it, or refreshes the one that is there
  py -3 scripts/standing_install.py check <install>                                          lists what differs from the seed
  py -3 scripts/standing_install.py hand-over <install> <branch>                             refreshes it when another lane had it (every deploy does this first)
  py -3 scripts/standing_install.py keep-exe <install> <name>                                mc2.exe -> mc2_<name>.exe in the same install, for an A/B
"""
from __future__ import annotations

import calendar
import csv
import json
import os
import shutil
import subprocess
import sys
import threading
import time
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import console_child  # noqa: E402
from smoke_lib.paths import CRASH_ROOT, is_place_install, seed_near, tree_of_place  # noqa: E402

MARKER = '.refresh_in_progress'
STATE = '.standing.json'
COMPAT_KEY = '.compat-key'          # which build of the shared mod packs the install holds (deploy_payload.compat_core_payload)
OWN = (MARKER, '.deploy_in_progress', STATE, COMPAT_KEY, '.lane-seed.json', '.deployed_manifest.csv',
       '.deploy-receipts.json')     # hashes by full stamp, change time too: true for whatever file still has that stamp
PACKS = ('compat-core', 'mc2x-compat', 'mco-compat')
LEFT_KEEP_S = 24 * 3600
LANES_OWN = ('.exe', '.cfg', '.ini', '.sav', '.log')    # never deleted, wherever it lies
MAX_REPAIRS = 50
DUMPS = ('.dmp', '.mdmp')


class Busy(RuntimeError):
    """A program runs from the install, or another program holds it."""


def read_state(install) -> dict:
    try:
        state = json.loads((Path(install) / STATE).read_text(encoding='utf-8'))
        return state if isinstance(state, dict) and isinstance(state.get('copies'), dict) else {}
    except (OSError, ValueError):
        return {}


def _write_json(path: Path, data) -> None:
    pending = path.with_name(f'{path.name}.{os.getpid()}.tmp')
    pending.write_text(json.dumps(data), encoding='utf-8')
    os.replace(pending, path)


def _is_link(entry) -> bool:
    return entry.is_symlink() or getattr(entry, 'is_junction', lambda: False)()


def walk(install) -> tuple[dict, list, list]:
    """-> ({relpath: stat}, [folders, deepest last], [links and junctions]). A link is never followed."""
    files, folders, links = {}, [], []
    todo = ['']
    while todo:
        base = todo.pop()
        with os.scandir(Path(install) / base) as it:
            for e in it:
                rel = f'{base}/{e.name}' if base else e.name
                if _is_link(e):
                    links.append(rel)
                elif e.is_dir(follow_symlinks=False):
                    folders.append(rel)
                    todo.append(rel)
                else:
                    files[rel] = os.stat(e.path)   # scandir's own stat has no file number on Windows
    return files, folders, links


def manifest_rows(install) -> dict:
    """{relpath: row} of the install's own manifest."""
    try:
        with (Path(install) / '.deployed_manifest.csv').open(encoding='utf-8-sig', newline='') as f:
            next(f)
            return {r['relpath']: r for r in csv.DictReader(f)}
    except (OSError, StopIteration, csv.Error, KeyError):
        return {}


def store_packs(install, files: dict) -> tuple[set, dict]:
    """-> (relpaths under mods/<pack> to keep, {relpath: store file} to put back) for the packs that a deploy took from the store build named by COMPAT_KEY.
    A file is the store's when its size and time are, or when the manifest says that the deploy wrote it from the store's file and it has the time of that
    write still. Anything else in a pack goes. A pack with many wrong files goes whole: the next deploy links it again. So do all of them when the store
    build is not as it was made: somebody wrote through a link, and the install has the same bytes."""
    root, rows = Path(install), manifest_rows(install)
    try:
        store = root.parent / '_compat-core' / (root / COMPAT_KEY).read_text(encoding='ascii').strip()
        listing = json.loads((store / '.files.json').read_text(encoding='utf-8'))
        from deploy_payload import compat_listing  # noqa: PLC0415
        if listing != compat_listing(store):
            return set(), {}
    except (OSError, ValueError):
        return set(), {}
    keep, repair = set(), {}
    for pack in PACKS:
        want = {f'mods/{r}': v for r, v in listing.items() if r.startswith(pack + '/') and not r.endswith('compat_core_report.json')}
        good = set()
        for rel, (size, mtime) in want.items():
            st, row = files.get(rel), rows.get(rel, {})
            if st is not None and st.st_size == size and (st.st_mtime_ns == mtime or (row.get('mtime_ns'), row.get('dest_mtime_ns')) == (str(mtime), str(st.st_mtime_ns))):
                good.add(rel)
        if good and len(want) - len(good) <= MAX_REPAIRS:
            keep |= good
            repair.update({r: store / r.removeprefix('mods/') for r in want.keys() - good})
    return keep, repair


def refuse_if_running(install) -> None:
    for exe in Path(install).glob('*.exe'):
        try:
            with exe.open('r+b'):
                pass
        except PermissionError as ex:
            if os.name == 'nt':
                raise Busy(f'{exe} is running or cannot be written ({ex})') from ex


def _swap_in(make, target: Path) -> None:
    """`make(pending)` writes a new file, which then takes the name `target`: never a write into the file that is there."""
    target.parent.mkdir(parents=True, exist_ok=True)
    pending = target.with_name(f'{target.name}.refresh-{os.getpid()}')
    pending.unlink(missing_ok=True)
    try:
        make(pending)
        from deploy_payload import _replace_in_place  # noqa: PLC0415
        _replace_in_place(pending, target)   # a read-only file too, without a change to its bit: a shared file's bit is everybody's
    finally:
        pending.unlink(missing_ok=True)


def _drop(path: Path) -> None:
    try:
        path.unlink()
    except PermissionError:
        if os.access(path, os.W_OK):
            raise
        _swap_in(lambda pending: pending.write_bytes(b''), path)   # read-only: the name gets a file of its own first, and that one goes
        path.unlink()


def lanes_files(install, left_root=None) -> tuple:
    """-> (of_the_lane(rel, stat), put_aside(rel)): the one rule for what may be deleted from an install, for a refresh and for every other clean-up."""
    root = Path(install)
    left = Path(left_root or root.parent / '_left') / root.name / time.strftime('%Y%m%d-%H%M%S')
    while left.exists():
        left = left.with_name(left.name + 'x')
    deployed = manifest_rows(root)

    def of_the_lane(rel, st) -> bool:
        """Did the lane make or change it? Not when a deploy wrote it and it has that write's size and time still."""
        low, row = rel.casefold(), deployed.get(rel, {})
        if (row.get('bytes'), row.get('dest_mtime_ns')) == (str(st.st_size), str(st.st_mtime_ns)):
            return False
        return low.endswith(LANES_OWN) or not (low.startswith(('cache/', *(f'mods/{p}/' for p in PACKS))) or low.endswith((*DUMPS, '.pdb', '.dll')))

    def put_aside(rel) -> None:   # a rename: it writes no data
        (left / rel).parent.mkdir(parents=True, exist_ok=True)
        os.replace(root / rel, left / rel)
    return of_the_lane, put_aside


def refresh(src, dst, to_link, to_copy, stamp, sha, lane='', left_root=None, crash_root=None, workers=4, say=print) -> dict:
    """Put the install `dst` back to the state of the seed `src`. `to_link`/`to_copy`: the relpaths a new install links and copies;
    `stamp`, `sha`: make-isolated-deploy's content_stamp and file_sha. -> what was written, and `touched`, the seed files whose link count moved."""
    src, dst = Path(src), Path(dst)
    refuse_if_running(dst)
    marker, old = dst / MARKER, read_state(dst)
    resumed = marker.exists()
    distrust = resumed or not old
    marker.write_text(json.dumps({'pid': os.getpid(), 'at': time.time(), 'for': lane}), encoding='utf-8')
    import deploy_coherence_gate  # noqa: PLC0415
    deploy_coherence_gate.write_marker(dst, f'refresh for {lane}')   # branches from before 12-23 know only this marker: no game starts on a half-done folder
    files, folders, links = walk(dst)
    by_fold: dict = {}
    for rel in files:
        by_fold[rel.casefold()] = rel
    want_link, want_copy = {r.casefold(): r for r in to_link}, {r.casefold(): r for r in to_copy}
    keep, repair = store_packs(dst, files)
    owned = {r.casefold() for r in OWN}
    known = old.get('copies', {})
    done = {'linked': 0, 'copied': 0, 'copied_bytes': 0, 'removed': 0, 'left': 0, 'kept_packs': len(keep), 'hashed': 0}

    for rel in links:   # the link itself, never what it points to
        p = dst / rel
        os.rmdir(p) if p.is_dir() else p.unlink()
        done['removed'] += 1

    left_root = Path(left_root or dst.parent / '_left')
    of_the_lane, put_aside = lanes_files(dst, left_root)

    dumps = [r for r in files if r.casefold().endswith(DUMPS)]
    if dumps:
        archive = Path(crash_root or CRASH_ROOT) / f'{dst.name}-{time.strftime("%Y%m%d-%H%M%S")}'
        for rel in [*dumps, *(r for r in ('mc2.exe', 'mc2.pdb') if r in files)]:
            (archive / rel).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(dst / rel, archive / rel)
        say(f'crash dumps of the last lane: {archive}')

    touched = set()
    for rel, st in files.items():
        low = rel.casefold()
        if low in want_link or low in want_copy or rel in keep or rel in repair or low in owned:
            continue
        p = dst / rel
        if of_the_lane(rel, st):
            put_aside(rel)
            done['left'] += 1
        else:
            _drop(p)
        done['removed'] += 1
    for rel in sorted(folders, key=len, reverse=True):
        try:
            os.rmdir(dst / rel)   # only an empty one goes
        except OSError:
            pass

    def link(rel):
        have = files.get(by_fold.get(rel.casefold(), ''))
        source = src / rel
        st = os.stat(source)
        if have is not None and (have.st_ino, have.st_dev) == (st.st_ino, st.st_dev):
            return None
        if have is not None and of_the_lane(rel, have):
            put_aside(by_fold[rel.casefold()])
        _swap_in(lambda pending: os.link(source, pending), dst / rel)
        return rel

    def copy(rel):
        have, source, target = files.get(by_fold.get(rel.casefold(), '')), src / rel, dst / rel
        st = os.stat(source)
        if have is not None and have.st_nlink == 1 and (have.st_size, have.st_mtime_ns) == (st.st_size, st.st_mtime_ns):
            now = list(stamp(target))
            if not distrust and known.get(rel) == now:
                return rel, now, 0, 0
            if sha(target) == sha(source):
                return rel, now, 0, 1
        if have is not None and of_the_lane(rel, have):
            put_aside(by_fold[rel.casefold()])
        _swap_in(lambda pending: shutil.copy2(source, pending), target)
        return rel, list(stamp(target)), st.st_size, 0

    with ThreadPoolExecutor(max_workers=workers) as pool:
        touched.update(r for r in pool.map(link, to_link) if r)
        rows = list(pool.map(copy, to_copy))
    for rel, source in repair.items():
        if rel in files and of_the_lane(rel, files[rel]):
            put_aside(rel)
        _swap_in(lambda pending, source=source: shutil.copy2(source, pending), dst / rel)
    done['linked'] = len(touched)
    done['copied'] = sum(1 for r in rows if r[2])
    done['copied_bytes'] = sum(r[2] for r in rows)
    done['hashed'] = sum(r[3] for r in rows)
    done['touched'] = touched
    done['copies'] = {r[0]: r[1] for r in rows}
    done['kept'] = keep | set(repair)
    done['repaired'] = set(repair)
    purge_left(left_root)
    return done


def drop_packs(install, left_root=None) -> int:
    """Take the shared mod packs away, because they are of another build or not whole; the next deploy links its own. -> how many files of the lane in them
    were put aside. A deploy from before 12-23 keeps any packs it finds, so the before install of an A/B row must not have them."""
    root = Path(install)
    if not is_place_install(root.name):
        return 0
    of_the_lane, put_aside = lanes_files(root, left_root)
    moved = 0
    for pack in PACKS:
        folder = root / 'mods' / pack
        for path in [p for p in folder.rglob('*') if p.is_file()]:
            rel = path.relative_to(root).as_posix()
            if of_the_lane(rel, path.stat()):
                put_aside(rel)
                moved += 1
        shutil.rmtree(folder, ignore_errors=True)
        if folder.exists():   # half a pack would pass for a whole one
            raise SystemExit(f'{root}: mods/{pack} of another build cannot be removed: a file in it is in use; deploy again when no game runs')
    (root / COMPAT_KEY).unlink(missing_ok=True)
    return moved


def purge_left(left_root) -> None:
    """Delete what was put aside more than a day ago, for places that no claim names. A registry that cannot be read: nothing goes."""
    for place in Path(left_root).glob('*'):
        try:
            if not place.is_dir() or claims_of(place.name)[0]:
                continue
        except RuntimeError:
            return
        for stamp in place.glob('*'):
            try:
                made = time.mktime(time.strptime(stamp.name[:15], '%Y%m%d-%H%M%S'))
            except ValueError:   # not a folder of ours
                continue
            if time.time() - made > LEFT_KEEP_S:
                shutil.rmtree(stamp, ignore_errors=True)


def finish(dst, lane: str, copies: dict) -> None:
    """The last step of a refresh, after the manifest and the receipt were written."""
    import deploy_coherence_gate  # noqa: PLC0415
    _record(dst, lane, copies)
    deploy_coherence_gate.clear_marker(dst)   # what a stopped deploy left is gone too
    (Path(dst) / MARKER).unlink(missing_ok=True)


def differences(install, seed=None) -> list[str]:
    """What an install that was just refreshed has otherwise than a new one: 'name: why'. Names, sizes and times against the seed."""
    from importlib import util  # noqa: PLC0415
    spec = util.spec_from_file_location('iso_deploy_check', Path(__file__).with_name('make-isolated-deploy.py'))
    iso = util.module_from_spec(spec)
    spec.loader.exec_module(iso)
    seed = Path(seed or seed_near(install))
    links, copies = iso.lane_plan(seed, iso._load_guard(), iso.verified_seed(seed, use_cache=True))   # without what every deploy removes
    want = {r.casefold(): r for r, _ in links + copies}
    linked = {r.casefold() for r, _ in links}
    files, _, points = walk(install)
    keep, repair = store_packs(install, files)
    odd = [f'{r}: a link or junction' for r in points]
    seen = set()
    for rel, st in files.items():
        low = rel.casefold()
        seen.add(low)
        if low in {o.casefold() for o in OWN} or rel in keep:
            continue
        if low not in want:
            odd.append(f'{rel}: not in the seed')
            continue
        ref = os.stat(seed / want[low])
        if (st.st_size, st.st_mtime_ns) != (ref.st_size, ref.st_mtime_ns):
            odd.append(f'{rel}: size or time differs')
        elif low in linked and st.st_ino != ref.st_ino:
            odd.append(f'{rel}: not the shared file')
        elif low not in linked and st.st_ino == ref.st_ino:
            odd.append(f'{rel}: shared, but the game writes it')
    return sorted(odd + [f'{want[low]}: missing' for low in want.keys() - seen] + [f'{r}: not as its store has it' for r in repair])


SEED_BUSY_S = 60      # a publish of main renews the seed in 1 to 3 minutes; until then its files and its manifest disagree
SEED_TRIES = 6
REGISTRY_WAIT_S, REGISTRY_TRIES = 10, 4


def slot_claim(entry) -> bool:
    """Is it lane_slot's claim, in the name of the branch it switched the slot to? A claim whose branch could not be read is, by the form of its name."""
    name, branch = entry.get('name') or '', entry.get('branch')
    return name == branch or (branch in (None, '', 'HEAD') and name.startswith('claude/'))


def claims_of(install) -> tuple:
    """-> ([(registered, last touch, name, handed out)] of every claim on the tree of this install, oldest first, stale or not; how long a claim lives).
    RuntimeError when the lane registry cannot be read, or is not there: lane_registry looks in the tree itself when git does not answer in time."""
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools/repo_intel'))
    import lane_registry  # noqa: PLC0415
    tree = lane_registry._norm(tree_of_place(install)).rstrip('/')

    def at(entry, key):
        try:
            return calendar.timegm(time.strptime(entry.get(key) or '', '%Y-%m-%dT%H:%M:%SZ'))
        except ValueError:
            return 0
    listed = lane_registry.list_lanes(Path(__file__).resolve().parents[1])
    if not Path(listed['store']).is_file():
        raise RuntimeError(f"no lane registry at {listed['store']}")
    slot = tree.rsplit('/', 1)[-1].startswith('mc2-slot')   # lane_slot claims in the name of the branch, make_wt with its note; what a session registers is no hand-out
    return sorted((at(e, 'registered_utc'), at(e, 'last_touch_utc'), e.get('name') or '?', slot_claim(e) if slot else str(e.get('note')).startswith('make_wt'))
                  for e in listed['lanes'] if tree and lane_registry._norm(e.get('worktree') or '').rstrip('/') == tree), listed['ttl_secs']


def holder(install) -> tuple:
    """-> (name, since) of the lane that has the tree of this install, or ('', 0). Only a hand-out (make_wt, lane_slot) says it: what a session registers
    for the tree it stands in never does. A tree is handed out again only after its claim was released or got stale, so a hand-out later than that is
    the next lane's. Whether a claim is stale NOW says nothing: a lane may work for longer than a claim lives."""
    claims, lives = claims_of(install)
    name, since, fresh_until = '', 0, None
    for registered, touched, who, handed_out in claims:
        if not handed_out:
            continue
        if fresh_until is None or registered > fresh_until:
            name, since, fresh_until = who, registered, 0
        fresh_until = max(fresh_until, touched + lives)
    return name, since


def _record(install, branch: str, copies: dict) -> None:
    name, since = sure_holder(install)   # a state without its owner would make the next lane, or this one, somebody else
    branch = branch or 'detached'
    _write_json(Path(install) / STATE, {'for': name or branch, 'since': since, 'tree': tree_of_place(install), 'branch': branch, 'at': time.time(), 'copies': copies})


def claim(install, branch: str) -> None:
    """Write down that the install is ready for the lane that has the place now."""
    _record(install, branch, read_state(install).get('copies', {}))


def sure_holder(install, say=print, pause=lambda s: threading.Event().wait(s)) -> tuple:
    """holder(), asked again while the registry is out of reach. Then no deploy: into the last lane's leftovers it would be wrong, and so would a refresh."""
    for left in reversed(range(REGISTRY_TRIES)):
        try:
            return holder(install)
        except RuntimeError as ex:
            why = ex
        if left:
            say(f'standing install {install}: {why}; again in {REGISTRY_WAIT_S} s')
            pause(REGISTRY_WAIT_S)
    raise SystemExit(f'standing install {install}: nobody can say whose it is ({why}); deploy again')


def another_lane_had_it(install, state: dict, branch: str, who: tuple) -> bool:
    """Only when it is certain: the install was made ready, and the tree was handed out to somebody else after that. No state (an install from before 12-23),
    no hand-out, the same name (it renewed its claim) or the same branch: no. `who`: holder()."""
    name, since = who
    if not name or not state.get('at') or since <= state['at'] or name == state.get('for'):   # the same name again: its claim ran out and it renewed it
        return False
    return not branch or branch != state.get('branch')


def hand_over(install, lane: str, say=print, run=subprocess.run, pause=lambda s: threading.Event().wait(s), force=False) -> bool:
    """Before a deploy: when the standing install was certainly last used by another lane, refresh it first. True when it did.
    `lane`: the branch of the tree that deploys. `force`: refresh it for the same lane too."""
    install = Path(install)
    if not is_place_install(install.name) or not (install / '.deployed_manifest.csv').is_file():
        return False
    state = read_state(install)
    if not force and not (install / MARKER).exists() and not another_lane_had_it(install, state, lane, sure_holder(install, say, pause)):
        if not state:
            claim(install, lane)
        return False
    say(f'standing install {install}: last used by {state.get("for") or "an unknown lane"}; back to the seed for {lane or "a detached tree"}')
    for left in reversed(range(SEED_TRIES)):
        r = run([sys.executable, str(Path(__file__).with_name('make-isolated-deploy.py')), '--from', seed_near(install), '--to', str(install),
                 '--for', lane or 'detached'], **console_child.child_kwargs())
        if r.returncode != 2 or not left:   # 2: the seed is not whole at this moment
            break
        say(f'standing install {install}: the seed is being renewed; again in {SEED_BUSY_S} s')
        pause(SEED_BUSY_S)
    if r.returncode:
        raise SystemExit(f'standing install {install}: refresh failed rc={r.returncode}; the next refresh starts again from what is there')
    return True


def keep_exe(install, name: str) -> Path:
    """mc2.exe -> mc2_<name>.exe beside it: a before and an after build in one install. Right only while both builds have the same shaders and data."""
    if not name.replace('-', '').replace('_', '').isalnum():
        raise SystemExit(f'keep-exe: a short plain name, not {name!r}')
    source, target = Path(install) / 'mc2.exe', Path(install) / f'mc2_{name}.exe'
    _swap_in(lambda pending: shutil.copy2(source, pending), target)
    return target


def main(argv=None) -> int:
    argv = sys.argv[1:] if argv is None else argv
    if len(argv) == 2 and argv[0] == 'check':
        odd = differences(argv[1])
        print('\n'.join([*odd[:200], f'{len(odd)} difference(s) from the seed']))
        return 1 if odd else 0
    if len(argv) == 3 and argv[0] == 'hand-over':
        print('refreshed' if hand_over(argv[1], argv[2]) else 'nothing to do')
        return 0
    if len(argv) == 3 and argv[0] == 'keep-exe':
        kept = keep_exe(argv[1], argv[2])
        print(f'{kept}\nFor an A/B with this exe the later build must have the same shaders and data; else deploy the baseline into <place>-b.')
        return 0
    print(__doc__)
    return 2


if __name__ == '__main__':
    sys.exit(main())
