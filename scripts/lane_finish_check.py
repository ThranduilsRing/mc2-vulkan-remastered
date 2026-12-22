#!/usr/bin/env python3
"""Offline lane hand-off: all shipped targets, scripts pytest and contracts."""
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / 'tools'))
import console_child
from lane_precheck import SCRATCH_CLONE_ARGS, Stop, TreeLock
from smoke_lib.paths import PROOF_ROOT

TARGETS = ('mc2', 'mc2_asset_viewer', 'mc2_tests', 'mc2_authored_order_seam', 'EditRel', 'build-cc-tgdump')
NINJA_KINDS = ('mc2', 'mc2_asset_viewer', 'mc2_authored_order_seam', 'EditRel')   # one tree: built by ONE ninja call
RECEIPTS = Path(os.environ.get('MC2_PRECHECK_RECEIPTS', 'A:/Games/mc2-ops/precheck'))
SCHEMA = 2


def receipt_path(sha):
    if not re.fullmatch('[0-9a-f]{40}', sha):
        raise ValueError('finish receipt requires a full commit SHA')
    return RECEIPTS / (sha + '.finish.json')


def valid_receipt(doc, sha):
    if not isinstance(doc, dict) or not isinstance(doc.get('rows'), list):
        return False
    rows = doc.get('rows', [])
    if not all(isinstance(r, dict) for r in rows):
        return False
    return (doc.get('schema') == SCHEMA and doc.get('tip') == sha
            and doc.get('verdict') == 'PASS'
            and {r.get('name') for r in rows} == {*TARGETS, 'pytest', 'contracts'}
            and all(r.get('status') in ('PASS', 'INHERITED') for r in rows))


RUN_TIMEOUT_S = 3600            # one child row (a build, the scripts pytest); the contracts board gets the longer limit below
CONTRACTS_TIMEOUT_S = 5400
TIMEOUT_RC = 124


def run(root, command, log, env=None):
    """Run one row with a deadline. A hung child is killed as a tree and reads rc 124 ('<runner>': no verdict, never PASS)."""
    log.parent.mkdir(parents=True, exist_ok=True)
    limit = CONTRACTS_TIMEOUT_S if log.stem == 'contracts' else RUN_TIMEOUT_S
    with log.open('w', encoding='utf-8') as out:
        child = subprocess.Popen(command, cwd=root, stdout=out, stderr=subprocess.STDOUT, env=env,
                                 **console_child.child_kwargs(redirected=True))
        try:
            rc = child.wait(timeout=limit)
        except subprocess.TimeoutExpired:
            import proc
            proc.kill_tree(child.pid)
            child.wait(timeout=30)
            out.write(f'\nTIMEOUT after {limit}s\n')
            rc = TIMEOUT_RC
    return rc, log.read_text(encoding='utf-8', errors='replace')


def failures(kind, rc, output):
    if not rc:
        return []
    if rc == TIMEOUT_RC:
        return ['<runner>']
    if kind == 'pytest':
        # A parametrized node id may contain spaces inside its [...] (e.g. [winerror-INFRA (1): WinError 32]).
        summaries = re.findall(r'^(FAILED|ERROR) (\S+?\[[^\]]*\]|\S+)(?: - (.*))?$', output, re.M)
        details = re.search(r'={3,} (?:FAILURES|ERRORS) ={3,}(.*?)={3,} short test summary info', output, re.S)
        if (rc != 1 or not summaries or len(summaries) != len(re.findall(r'^(?:FAILED|ERROR) ', output, re.M))
                or not details or not re.search(r'^E\s', details[1], re.M)):
            return ['<runner>']
        return sorted('\n'.join([node, phase, reason])
                      for phase, node, reason in summaries)
    if kind == 'contracts':
        rows = re.findall(r'^  (\S+) +\d+\.\d+s +FAIL +<---(.*)$', output, re.M)
        if rc != 1 or not rows:
            return ['<runner>']
        full = re.split(r'^={5,}\n  CONTRACT CHECK RESULTS$', output, maxsplit=1, flags=re.M)[0]
        failures = []
        for name, reason in rows:
            header = re.escape(name) + r' ---\n'
            detail = re.search(r'^--- ' + header + r'(.*?)(?=^--- |\Z)', full, re.M | re.S)
            if not detail:
                detail = re.search(r'^  --- ' + header + r'(.*?)(?=^  --- |\Z)', output, re.M | re.S)
            if not detail or not detail[1].strip() or 'lines elided' in detail[1]:
                return ['<runner>']
            if name in ('kit_art', 'tools_tests'):
                # The tools runner prints one violation per failing test. Its
                # repeated pytest tails show only the last few failures.
                violations = re.findall(r'^ *VIOLATION: (.+)$', detail[1], re.M)
                if not violations:
                    return ['<runner>']
                for violation in violations:
                    match = re.fullmatch(r'(\S+): NEW failure \(not in the ledger\)', violation)
                    failures.append(name + '\n' + match[1] if match else '<runner>')
            elif name == 'scripts_tests':
                # The detail is the failing modules' whole pytest output (durations, counts, tmp paths): it never matches the base run,
                # so every red classified NEW. The runner's own `FAIL: <module> (rc=N) <node id>` lines name the failures.
                node_re = r'\S+?\[[^\]]*\]|\S+'
                fails = []
                for line in re.findall(r'^FAIL: .*$', detail[1], re.M):
                    match = re.fullmatch(rf'FAIL: (\S+) \(rc=-?\d+\)((?: +(?:{node_re}))*)\s*', line)
                    if not match:
                        return ['<runner>']   # a FAIL: line we cannot parse is a failure we cannot name: never drop it
                    fails.extend((match[1], node) for node in re.findall(node_re, match[2]) or [''])
                if not fails:
                    return ['<runner>']
                failures.extend(name + '\n' + (node or module) for module, node in fails)
            else:
                failures.append('\n'.join([name, reason.strip(), detail[1].strip()]))
        return sorted(set(failures))
    # A matching target alone cannot excuse a new compiler/linker failure.
    errors = re.findall(r'^.*?(?:fatal error |error [A-Z]+\d+:|CMake Error).*$', output, re.M)
    return sorted(set(re.sub(r'\s+', ' ', line.strip()) for line in errors)) or ['<runner>']


def command(kind, ids=()):
    if kind == 'pytest':
        return [sys.executable, '-B', '-m', 'pytest', *(ids or ['scripts/tests']),
                '-n', '3', '-ra', '--tb=short', '-p', 'no:cacheprovider']
    if kind == 'contracts':
        from lane_merge import git_bash
        return [git_bash(), 'scripts/check-contracts.sh', '-j3', '--no-cache',
                *(['--rows', '^(' + '|'.join(re.escape(i) for i in ids) + ')$'] if ids else [])]
    if kind == 'build-cc-tgdump':
        return [sys.executable, '-B', '-c',
                "import sys; sys.path.insert(0, 'scripts'); import kit_payload; kit_payload.build_importer('.', jobs=3)"]
    if kind == 'mc2_tests':
        return [sys.executable, '-B', 'tools/build_contract_harnesses.py', '--compile-cache', '--unit-only', '-j', '3']
    return [sys.executable, '-B', 'scripts/ninja_build.py', '-j3', *(NINJA_KINDS if kind == 'ninja-all' else (kind,))]


def build_phase(root, proof):
    """Run every build row under ONE pool grant (one ticket, not six). The four ninja targets are one ninja call; only when it fails
    does each target run alone, so each row names its own failure. Returns {kind: (rc, output)}."""
    import build_tokens
    results = {}
    proof.mkdir(parents=True, exist_ok=True)

    def one(kind, cmd, log):
        try:
            return run(root, cmd, log)
        except OSError as exc:
            log.parent.mkdir(parents=True, exist_ok=True)
            log.write_text(str(exc), encoding='utf-8')
            return 1, str(exc)

    with build_tokens.pooled_grant(3, label='lane_finish_check builds'):
        rc, output = one('ninja-all', command('ninja-all'), proof / 'ninja-all.log')
        for kind in NINJA_KINDS:
            if rc:
                results[kind] = one(kind, command(kind), proof / (kind + '.log'))
            else:
                note = 'built by ninja-all.log (one ninja call for ' + ', '.join(NINJA_KINDS) + ')\n'
                (proof / (kind + '.log')).write_text(note, encoding='utf-8')
                results[kind] = (0, note)
        for kind in ('mc2_tests', 'build-cc-tgdump'):
            results[kind] = one(kind, command(kind), proof / (kind + '.log'))
    return results


def write_json(path, doc):
    path.parent.mkdir(parents=True, exist_ok=True)
    pending = path.with_suffix('.tmp')
    pending.write_text(json.dumps(doc, indent=2) + '\n', encoding='utf-8')
    pending.replace(path)


def inherited(current, previous, root, baseline):
    def normalized(items, tree):
        return {re.sub(r'\.(cpp|h)\(\d+\)', r'.\1(<line>)',
                       i.replace(str(tree) + '\\', '<tree>/').replace(tree.as_posix() + '/', '<tree>/'))
                for i in items}
    return '<runner>' not in current and normalized(current, root) <= normalized(previous, baseline)


def baseline_receipt(base, kind):
    receipt = receipt_path(base)
    try:
        doc = json.loads(receipt.read_text(encoding='utf-8'))
        if doc.get('schema') != SCHEMA or doc.get('tip') != base:
            return None
        row, = (row for row in doc['rows'] if row['name'] == kind)
        if row['status'] == 'PASS':
            return [], ROOT, str(receipt)
        if row['status'] in ('NEW', 'INHERITED'):
            log = Path(row['log'])
            if log.parts[-3:] == ('finish', base, kind + '.log'):
                ids = failures(kind, 1, log.read_text(encoding='utf-8', errors='replace'))
                if '<runner>' not in ids:
                    return ids, ROOT, str(receipt)
    except (OSError, AttributeError, KeyError, TypeError, ValueError):
        return None


CLAIMED_BASELINES = {}   # lane root name -> the pool root held for its baseline checks; released when check() ends


def baseline_tree(root, base):
    """The tree baseline checks run in. It must be a cache-covered root: a clone at <lane>/build-finish-base is outside every sccache
    base dir (its paths strip to a different key than the slot's), so its first build compiled everything cold. An existing legacy clone is
    reused (already paid for); otherwise one pool root (tools/make_wt.py) is claimed for this lane and released when check() ends."""
    legacy = root / 'build-finish-base'
    if (legacy / '.git').exists():
        return legacy
    held = CLAIMED_BASELINES.get(root.name)
    if held:
        return held
    import make_wt
    try:
        path = Path(make_wt.wait_claim('finish-base-' + root.name, base=base))
    except SystemExit as exc:
        raise ValueError(f'no cache-covered baseline tree: {exc}') from None
    CLAIMED_BASELINES[root.name] = path
    return path


def release_baseline(root):
    path = CLAIMED_BASELINES.pop(root.name, None)
    if path is not None:
        try:
            import make_wt
            make_wt.release(str(path))
        except (SystemExit, OSError) as exc:   # a failed release never fails the check; the root frees on the next claim by the same name
            print(f'lane_finish_check: baseline tree {path} not released: {exc}')


def _context():
    return [sys.version, sys.platform, os.environ.get('COMPUTERNAME'), os.environ.get('MC2_BOX_RETIRED')]


def _shared_baseline(base, kind):
    return RECEIPTS / 'finish-base-shared' / base / (kind + '.json')


def shared_baseline_hit(base, kind, ids):
    """A complete earlier base run of these rows/tests at this same main SHA on this host (any lane): its failures for `ids`, else None.
    Contracts rows only (the pytest baseline is deliberately re-run under each run's environment). Same command, commit and host as a rerun; a superset of ids serves a subset."""
    try:
        doc = json.loads(_shared_baseline(base, kind).read_text(encoding='utf-8'))
        if (doc['base'] != base or doc['kind'] != kind or doc['context'] != _context() or '<runner>' in doc['failures']
                or not isinstance(doc['ids'], list) or not set(ids) <= set(doc['ids'])):
            return None
        want = set(ids)
        return [f for f in doc['failures'] if f.splitlines()[0] in want], doc['tree']
    except (OSError, ValueError, KeyError, TypeError, IndexError):
        return None


def shared_baseline_store(base, kind, ids, failures_, tree):
    """Keep a complete base run for the next lane; a run that covers fewer ids than the stored one never replaces it."""
    if '<runner>' in failures_ or not ids:
        return
    try:
        old = json.loads(_shared_baseline(base, kind).read_text(encoding='utf-8'))
        if old.get('context') == _context() and set(ids) <= set(old.get('ids', ())):
            return
    except (OSError, ValueError, TypeError):
        pass
    try:
        write_json(_shared_baseline(base, kind), dict(base=base, kind=kind, context=_context(), ids=sorted(ids),
                                                      failures=failures_, tree=str(tree)))
    except OSError as exc:
        print(f'lane_finish_check: shared baseline not stored: {exc}')


def baseline_check(root, base, kind, ids):
    # Compare pytest failures under this run's environment. A saved green
    # receipt from another host or run cannot rule out a baseline failure here.
    if kind == 'contracts':
        cached = baseline_receipt(base, kind)
        if cached is not None:
            return cached
    if kind == 'contracts' and ids:
        hit = shared_baseline_hit(base, kind, ids)
        if hit is not None:
            print(f'lane_finish_check: {kind} baseline for {len(ids)} id(s) reused from an earlier run at {base[:10]}', flush=True)
            return hit[0], Path(hit[1]), str(_shared_baseline(base, kind))
    # Targeted baseline runs are not full-tip receipts.
    saved = Path(PROOF_ROOT) / root.name / 'finish-base' / base / (kind + '.json')
    with TreeLock(str(RECEIPTS / 'finish-base' / (root.name + '.lock')), wait_s=600):
        tree = baseline_tree(root, base)
        if not (tree / '.git').exists():
            tree.parent.mkdir(parents=True, exist_ok=True)
            console_child.run_console(subprocess.run, ['git', *SCRATCH_CLONE_ARGS, str(root), str(tree)], check=True)
            console_child.run_console(subprocess.run, ['git', '-C', str(tree), 'checkout', '--quiet', '--detach', base], check=True)
        def git(*args):
            return console_child.run_console(subprocess.check_output, ['git', '-C', str(tree), *args], text=True).strip()
        if git('status', '--porcelain', '--untracked-files=no'):
            raise ValueError('baseline checkout has tracked changes')
        console_child.run_console(subprocess.run, ['git', '-C', str(tree), 'fetch', '--quiet', str(root), base], check=True)
        console_child.run_console(subprocess.run, ['git', '-C', str(tree), 'checkout', '--quiet', '--detach', base], check=True)
        if git('rev-parse', 'HEAD') != base or git('status', '--porcelain', '--untracked-files=no'):
            raise ValueError('baseline checkout identity differs')
        if kind in ('mc2', 'mc2_asset_viewer', 'EditRel') and not all(
                (tree / 'build64-ninja' / name).is_file() for name in ('CMakeCache.txt', 'build.ninja')):
            if not os.environ.get('VCPKG_INSTALLED_DIR'):
                cache = (root / 'build64-ninja/CMakeCache.txt').read_text(encoding='utf-8')
                pinned = re.search(r'^VCPKG_INSTALLED_DIR:PATH=(.+)$', cache, re.M)
                if not pinned:
                    raise ValueError('assigned warm tree has no pinned dependencies')
                os.environ['VCPKG_INSTALLED_DIR'] = pinned[1]
            partial = tree / 'build64-ninja/CMakeCache.txt'
            if partial.is_file():
                partial.write_text(re.sub(r'^VCPKG_INSTALLED_DIR:PATH=.*$',
                                          lambda _: 'VCPKG_INSTALLED_DIR:PATH=' + os.environ['VCPKG_INSTALLED_DIR'],
                                          partial.read_text(encoding='utf-8'), flags=re.M), encoding='utf-8')
            # The baseline predates the repair; use today's configurator on its source tree.
            from configure_ninja import configure
            configure(str(tree), 'build64-ninja')
        rc, output = run(tree, command(kind, ids if kind in ('pytest', 'contracts') else ()),
                         saved.with_suffix('.log'))
        if git('rev-parse', 'HEAD') != base or git('status', '--porcelain', '--untracked-files=no'):
            raise ValueError('baseline checkout changed during check')
        old = failures(kind, rc, output)
        write_json(saved, dict(failures=old, tree=str(tree), returncode=rc))
        if kind == 'contracts' and ids:
            shared_baseline_store(base, kind, ids, old, tree)
        return old, tree, str(saved)


def default_base(root):
    """The branch lanes merge into: lane_merge.merge_target is the one place that names it."""
    from lane_merge import merge_target
    return merge_target(str(root))


def check(root=ROOT, base_ref=None):
    try:   # lane builds run BELOW_NORMAL off the game cores from birth; children inherit (scripts/smoke_lib/lane_pin.py)
        from smoke_lib import lane_pin
        lane_pin.pin_self(str(root))
    except Exception:  # noqa: BLE001 a pin failure never fails a check
        pass
    try:
        return _check(root, base_ref)
    finally:
        release_baseline(root)


def _check(root, base_ref):
    def git(*args):
        return console_child.run_console(subprocess.check_output, ['git', '-C', str(root), *args], text=True).strip()
    tip = git('rev-parse', 'HEAD')
    if git('status', '--porcelain', '--untracked-files=no'):
        print('lane_finish_check: NEW: commit tracked changes before checking the final tip')
        return 1
    base = git('merge-base', tip, base_ref or default_base(root))
    proof = Path(PROOF_ROOT) / root.name / 'finish' / tip
    rows = []
    started = time.monotonic()
    # Bound all child build/lease waits; never launch a game.
    os.environ.update(MC2_BUILD_JOBS='3', MC2_BUILD_LOCK_WAIT='600', PYTHONDONTWRITEBYTECODE='1')
    proof.mkdir(parents=True, exist_ok=True)
    built = build_phase(root, proof)
    from concurrent.futures import ThreadPoolExecutor
    pool = ThreadPoolExecutor(2)
    futures = {k: pool.submit(run, root, command(k), proof / (k + '.log')) for k in ('pytest', 'contracts')}
    for kind in (*TARGETS, 'pytest', 'contracts'):
        log = proof / (kind + '.log')
        if kind in built:
            rc, output = built[kind]
        else:
            try:
                rc, output = futures[kind].result()
            except (OSError, subprocess.SubprocessError) as exc:
                rc, output = 1, str(exc)
                log.parent.mkdir(parents=True, exist_ok=True)
                log.write_text(output, encoding='utf-8')
        ids = failures(kind, rc, output)
        row = dict(name=kind, status='PASS' if not rc else 'NEW', failures=ids, log=str(log))
        if rc and '<runner>' not in ids:
            try:
                selected = [i.splitlines()[0] for i in ids] if kind in ('pytest', 'contracts') else ids
                previous, tree, receipt = baseline_check(root, base, kind, selected)
                row['base_receipt'] = receipt
                row['classification'] = {i: 'INHERITED' if inherited([i], previous, root, tree) else 'NEW' for i in ids}
                row['status'] = 'INHERITED' if all(v == 'INHERITED' for v in row['classification'].values()) else 'NEW'
            except (OSError, ValueError, RuntimeError, Stop, SystemExit, subprocess.SubprocessError) as exc:
                row['base_error'] = str(exc)
                row['status'] = 'INFRA'   # the base comparison could not run: no verdict, not a red lane
        if rc == TIMEOUT_RC:
            row['status'] = 'INFRA'       # a row killed at its deadline says nothing about the tip (an unparseable failure stays NEW)
        rows.append(row)
        print(f'lane_finish_check: {kind} {row["status"]} {log}', flush=True)
    pool.shutdown(wait=True)
    unchanged = git('rev-parse', 'HEAD') == tip and not git('status', '--porcelain', '--untracked-files=no')
    states = {r['status'] for r in rows}
    verdict = 'FAIL' if not unchanged or 'NEW' in states else 'NO_VERDICT' if 'INFRA' in states else 'PASS'
    doc = dict(schema=SCHEMA, tip=tip, base=base, verdict=verdict, rows=rows,
               seconds=round(time.monotonic() - started, 1))
    write_json(receipt_path(tip), doc)
    print(f'lane_finish_check: {doc["verdict"]} receipt={receipt_path(tip)} seconds={doc["seconds"]}')
    return {'PASS': 0, 'FAIL': 1, 'NO_VERDICT': 77}[verdict]


if __name__ == '__main__':
    import argparse
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--base', help='branch or commit whose merge-base with HEAD decides which failures are inherited '
                                       '(default: the merge target lane_merge names)')
    raise SystemExit(check(base_ref=parser.parse_args().base))
