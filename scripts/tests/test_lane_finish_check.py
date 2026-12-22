"""Offline lane hand-off and merge machinery repairs; no engine launches."""
import json
from pathlib import Path
import subprocess
import sys
from types import SimpleNamespace

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import lane_finish_check as finish
import ninja_build
import kit_payload
import merge_gate as gate
import lane_merge


@pytest.fixture(autouse=True)
def no_live_pool(monkeypatch):
    """check() takes a pool grant; a test must never queue in the real host pool."""
    monkeypatch.setenv('MC2_BUILD_TOKENS', '0')


def pytest_failure(reason='AssertionError: old', phase='FAILED'):
    return ('=== FAILURES ===\nscripts/tests/test_x.py:2: in test_old\n'
            f'E   {reason}\n=== short test summary info ===\n'
            f'{phase} scripts/tests/test_x.py::test_old - {reason}\n')


def test_failure_ids_and_fail_closed():
    assert 'mc2_authored_order_seam' in finish.TARGETS
    assert finish.command('mc2_authored_order_seam')[-1] == 'mc2_authored_order_seam'
    unit = finish.command('mc2_tests')
    assert 'tools/build_contract_harnesses.py' in unit and '--unit-only' in unit and '--run' not in unit
    assert finish.failures('pytest', 1, 'FAILED scripts/tests/test_a.py::test_x - bad\n') == ['<runner>']
    old = finish.failures('pytest', 1, pytest_failure())
    assert finish.inherited(old, old, Path('a'), Path('b'))
    for output in (pytest_failure('ValueError: old', 'ERROR'), pytest_failure('AssertionError: new')):
        assert not finish.inherited(finish.failures('pytest', 1, output), old, Path('a'), Path('b'))
    contract = '  alpha  1.04s  FAIL  <--- reason\n  --- alpha ---\n    error A\n'
    old = finish.failures('contracts', 1, contract)
    assert old != ['<runner>']
    assert not finish.inherited(finish.failures('contracts', 1, contract + '    error B\n'), old, Path('a'), Path('b'))
    assert finish.failures('contracts', 1, contract + 'lines elided') == ['<runner>']
    assert finish.failures('contracts', 1, 'bash unavailable') == ['<runner>']
    assert not finish.inherited(['<runner>'], ['<runner>'], Path('a'), Path('b'))
    assert finish.inherited(['a/x.cpp: error C1000: broken'], ['b/x.cpp: error C1000: broken'], Path('a'), Path('b'))
    assert not finish.inherited(['new failure'], ['old failure'], Path('a'), Path('b'))



def test_parametrized_ids_with_spaces_parse():
    # A [...] parameter id with spaces must stay one node id, or the whole row degrades to <runner> and never inherits.
    node = 'scripts/tests/test_x.py::test_old[winerror-INFRA (1): WinError 32]'
    output = ('=== FAILURES ===\nscripts/tests/test_x.py:2: in test_old\nE   AssertionError: old\n'
              f'=== short test summary info ===\nFAILED {node} - AssertionError: old\nFAILED {node.replace("winerror", "product")}\n')
    got = finish.failures('pytest', 1, output)
    assert got != ['<runner>'] and len(got) == 2 and got[0].startswith(node.replace('winerror', 'product'))
    assert finish.inherited(got, got, Path('a'), Path('b'))

@pytest.mark.parametrize('new', [False, True])
def test_contract_subrows_use_base_receipt(tmp_path, monkeypatch, new):
    monkeypatch.setattr(finish, 'default_base', lambda root: 'claude/stage-test')
    base, tip = 'b' * 40, 'a' * 40
    monkeypatch.setattr(finish, 'RECEIPTS', tmp_path / 'receipts')
    monkeypatch.setattr(finish, 'PROOF_ROOT', str(tmp_path))
    monkeypatch.setattr(finish.subprocess, 'check_output', lambda c, **k:
                        '' if 'status' in c else base if 'merge-base' in c else tip)
    summary = ('=====\n  CONTRACT CHECK RESULTS\n  kit_art  1.00s  FAIL  <---\n'
               '  --- kit_art ---\n    ... 5 lines elided ...\n')

    def output(node):
        return (f'--- kit_art ---\nVIOLATION: test_kit.py::{node}: NEW failure (not in the ledger)\n'
                'FAILED test_kit.py::test_other - repeated pytest tail\n' + summary)

    log = tmp_path / 'finish' / base / 'contracts.log'
    log.parent.mkdir(parents=True)
    log.write_text(output('test_old'), encoding='utf-8')
    finish.write_json(finish.receipt_path(base), dict(schema=finish.SCHEMA, tip=base, verdict='FAIL',
                      rows=[dict(name='contracts', status='NEW', log=str(log), failures=['<runner>'])]))
    assert finish.failures('contracts', 1, summary) == ['<runner>']
    current = output('test_new' if new else 'test_old')
    monkeypatch.setattr(finish, 'run', lambda root, cmd, log:
                        (1, current) if log.name == 'contracts.log' else (0, ''))
    assert finish.check(tmp_path) == int(new)
    doc = json.loads(finish.receipt_path(tip).read_text())
    assert doc['verdict'] == ('FAIL' if new else 'PASS')
    row = doc['rows'][-1]
    assert row['base_receipt'] == str(finish.receipt_path(base))
    assert row['classification'] == ({'kit_art\ntest_kit.py::test_new': 'NEW'} if new else
                                     {'kit_art\ntest_kit.py::test_old': 'INHERITED'})


def test_receipt_rejects_stale_failed_and_partial(tmp_path, monkeypatch):
    # c237d8885c (THRU-05) dropped the finish receipt as a lane_merge precondition; missing_receipts still judges a receipt.
    sha = 'a' * 40
    monkeypatch.setattr(finish, 'RECEIPTS', tmp_path)
    monkeypatch.setattr(lane_merge, 'git_out', lambda *a: sha)
    assert lane_merge.missing_receipts(str(tmp_path), [sha]) == [sha]
    doc = dict(schema=finish.SCHEMA, tip=sha, verdict='PASS',
               rows=[dict(name=n, status='PASS') for n in (*finish.TARGETS, 'pytest', 'contracts')])
    for change in ({'tip': 'b' * 40}, {'verdict': 'FAIL'}, {'rows': []}, {'schema': 0}, {}):
        finish.write_json(finish.receipt_path(sha), {**doc, **change})
        assert lane_merge.missing_receipts(str(tmp_path), [sha]) == ([sha] if change else [])


def test_receipt_inherits_only_clean_play_catchups(tmp_path, monkeypatch):
    monkeypatch.setattr(finish, 'RECEIPTS', tmp_path / 'receipts')

    def git(*args):
        return finish.console_child.run_console(subprocess.check_output, ['git', *args],
                                                cwd=tmp_path, text=True).strip()

    def commit(name):
        (tmp_path / name).write_text(name)
        git('add', name)
        git('commit', '-qm', name)
        return git('rev-parse', 'HEAD')

    git('init', '-q', '-b', 'claude/play-1113')
    git('config', 'user.name', 'Test')
    git('config', 'user.email', 'test@example.invalid')
    commit('base')
    git('checkout', '-qb', 'lane')
    lane = commit('lane')
    receipt = dict(schema=finish.SCHEMA, tip=lane, verdict='PASS',
                   rows=[dict(name=n, status='PASS') for n in (*finish.TARGETS, 'pytest', 'contracts')])
    finish.write_json(finish.receipt_path(lane), receipt)

    git('checkout', '-q', 'claude/play-1113')
    play = commit('play')
    git('checkout', '-q', 'lane')
    git('merge', '--no-ff', '--no-edit', play)
    clean = git('rev-parse', 'HEAD')
    assert lane_merge.missing_receipts(str(tmp_path), [clean]) == []

    (tmp_path / 'lane').write_text('modified during merge')
    git('add', 'lane')
    git('commit', '--amend', '--no-edit')
    changed = git('rev-parse', 'HEAD')
    assert lane_merge.missing_receipts(str(tmp_path), [changed]) == [changed]
    finish.write_json(finish.receipt_path(clean), {**receipt, 'tip': clean, 'verdict': 'FAIL'})
    assert lane_merge.missing_receipts(str(tmp_path), [clean]) == [clean]


def test_baseline_reused_tree_but_never_cached(tmp_path, monkeypatch):
    monkeypatch.setattr(finish, 'RECEIPTS', tmp_path / 'receipts')
    monkeypatch.setattr(finish, 'PROOF_ROOT', str(tmp_path / 'proofs'))
    tree = tmp_path / 'build-finish-base'
    (tree / '.git').mkdir(parents=True)
    calls = []
    def run(root, command, log):
        calls.append(command)
        return 1, pytest_failure(str(len(calls)))
    monkeypatch.setattr(finish, 'run', run)
    monkeypatch.setattr(finish.subprocess, 'run', lambda *a, **k: None)
    state = {'dirty': False}
    monkeypatch.setattr(finish.subprocess, 'check_output', lambda c, **k:
                        (' M tracked.py' if state['dirty'] else '') if 'status' in c else 'b' * 40)
    ids = ['scripts/tests/test_x.py::test_old']
    first = finish.baseline_check(tmp_path, 'b' * 40, 'pytest', ids)
    monkeypatch.setenv('EXTERNAL_FIXTURE', 'repaired')
    second = finish.baseline_check(tmp_path, 'b' * 40, 'pytest', ids)
    assert second[0] != first[0] and second[1] == first[1] == tree
    assert len(calls) == 2 and ids[0] in calls[0] and 'scripts/tests' not in calls[0]
    state['dirty'] = True
    with pytest.raises(ValueError, match='tracked changes'):
        finish.baseline_check(tmp_path, 'b' * 40, 'pytest', ids)
    assert len(calls) == 2


def test_baseline_repairs_partial_config_with_assigned_dependencies(tmp_path, monkeypatch):
    import configure_ninja
    tree = tmp_path / 'build-finish-base'
    (tree / '.git').mkdir(parents=True)
    partial = tree / 'build64-ninja/CMakeCache.txt'
    partial.parent.mkdir()
    partial.write_text('VCPKG_INSTALLED_DIR:PATH=\n')
    warm = tmp_path / 'build64-ninja/CMakeCache.txt'
    warm.parent.mkdir()
    warm.write_text('VCPKG_INSTALLED_DIR:PATH=A:/pinned/installed\n')
    monkeypatch.delenv('VCPKG_INSTALLED_DIR', raising=False)
    monkeypatch.setattr(finish, 'RECEIPTS', tmp_path / 'receipts')
    monkeypatch.setattr(finish, 'PROOF_ROOT', str(tmp_path / 'proofs'))
    monkeypatch.setattr(finish.subprocess, 'check_output', lambda c, **k: '' if 'status' in c else 'b' * 40)
    monkeypatch.setattr(finish.subprocess, 'run', lambda *a, **k: None)
    calls = []
    monkeypatch.setattr(configure_ninja, 'configure', lambda *a: calls.append(a))
    monkeypatch.setattr(finish, 'run', lambda *a: (0, ''))
    finish.baseline_check(tmp_path, 'b' * 40, 'EditRel', [])
    assert calls == [(str(tree), 'build64-ninja')]
    assert partial.read_text() == warm.read_text()
    assert not (tmp_path / 'build-finish-base.lock').exists()


@pytest.mark.parametrize('new', [False, True])
def test_finish_runs_every_target_and_only_new_fails(tmp_path, monkeypatch, new):
    monkeypatch.setattr(finish, 'default_base', lambda root: 'claude/stage-test')
    sha = 'a' * 40
    monkeypatch.setattr(finish, 'RECEIPTS', tmp_path / 'receipts')
    monkeypatch.setattr(finish, 'PROOF_ROOT', str(tmp_path / 'proofs'))
    monkeypatch.setenv('MC2_LANE_SCRATCH', str(tmp_path))
    monkeypatch.setattr(finish.subprocess, 'check_output', lambda c, **k:
                        '' if 'status' in c else sha)
    seen = []
    def run(root, command, log):
        seen.append(command)
        return (1, pytest_failure()) if 'pytest' in command else (0, '')
    monkeypatch.setattr(finish, 'run', run)
    monkeypatch.setattr(finish, 'baseline_check', lambda *a:
                        ([] if new else finish.failures('pytest', 1, pytest_failure()), tmp_path, 'base.json'))
    assert finish.check(tmp_path) == int(new)
    doc = json.loads(finish.receipt_path(sha).read_text())
    # one ninja call for the four ninja targets (one pool ticket), then tests/importer builds, pytest and contracts
    assert len(seen) == 5 and sum('scripts/ninja_build.py' in c for c in seen) == 1 and finish.valid_receipt(doc, sha) == (not new)
    assert doc['rows'][-2]['status'] == ('NEW' if new else 'INHERITED')


@pytest.mark.parametrize('mode', ['ordinary', 'warm'])
def test_orphan_ninja_tree_reconfigured(tmp_path, monkeypatch, mode):
    tree = tmp_path / 'tree'
    tree.mkdir()
    (tree / 'build.ninja').touch()
    calls = []
    def configure(root, name):
        calls.append((root, name))
        (tree / 'CMakeCache.txt').touch()
    monkeypatch.setattr(ninja_build, 'configure', configure)
    monkeypatch.setattr(ninja_build, 'warm_should_yield', lambda: False)
    monkeypatch.setattr(ninja_build.subprocess, 'Popen', lambda *a, **k: SimpleNamespace(pid=123))
    if mode == 'warm':
        ninja_build._warm_locked(str(tmp_path), [], 'tree', None)
    else:
        ninja_build.ensure_tree(str(tmp_path), 'tree')
    ninja_build.ensure_tree(str(tmp_path), 'tree')
    assert calls == [(str(tmp_path), 'tree')]


def test_orphan_importer_reconfigured(tmp_path, monkeypatch):
    import configure_ninja as cn
    import bootstrap_worktree_build as bootstrap
    tree = tmp_path / 'build-cc-tgdump'
    tree.mkdir()
    (tree / 'build.ninja').touch()
    (tree / 'tg_import_dump.exe').touch()
    calls = []
    monkeypatch.setattr(bootstrap, 'find_cmake', lambda: 'cmake')
    monkeypatch.setattr(cn, 'cache_cmake_args', lambda *a: ([], None))
    monkeypatch.setattr(cn, 'under_vcvars', lambda command, env: calls.append(command) or 0)
    kit_payload.build_importer(tmp_path)
    assert len(calls) == 2 and '-S' in calls[0] and '--build' in calls[1]


@pytest.mark.parametrize('name', ['owner-test-secret', 'mod-install', 'candidate'])
def test_preflight_manifest_drift_is_read_only(tmp_path, monkeypatch, name):
    import deploy_payload
    target, seed = tmp_path / name, tmp_path / 'seed'
    calls = []
    monkeypatch.setattr(gate, 'run_child', lambda *a, **k: calls.append(a))
    def report(*a, **kw):
        assert kw == {'full': True}
        return dict(has_manifest=True, version_ok=True, missing=[], stale=['mc2.exe'])
    monkeypatch.setattr(deploy_payload, 'staleness_report', report)
    with pytest.raises(ValueError, match='deploy explicitly'):
        gate.verify_seed_bytes(target, target, seed, 'head')
    assert calls == []
    monkeypatch.setattr(deploy_payload, 'staleness_report', lambda *a, **k:
                        dict(has_manifest=True, version_ok=True, missing=[], stale=['mc2.exe']))
    with pytest.raises(ValueError, match='published seed bytes'):
        gate.verify_seed_bytes(seed, target, seed, 'head')
    assert calls == []


@pytest.mark.parametrize('name', ['contracts', 'harnesses', 'tier1'])
def test_gate_reuses_pass_without_resume_and_rejects_changed_inputs(tmp_path, monkeypatch, name):
    monkeypatch.setattr(gate, 'runtime_input_tree', lambda *a: 'runtime')
    exe, evidence = tmp_path / 'mc2.exe', tmp_path / 'run.log'
    exe.write_bytes(b'exe')
    evidence.write_text('proof')
    command = ['fake', '--out', str(tmp_path / 'out')]
    monkeypatch.setattr(gate, 'row_evidence', lambda *a: {str(evidence): gate.sha256_path(evidence)})
    signature = ['same']
    monkeypatch.setattr(gate.GateState, 'signature', lambda *a: signature[0])
    path = tmp_path / 'gate-state.json'
    with gate.GateState(path, 'head', exe, tmp_path, [(name, command, {})]) as state:
        state.record(name, command, {}, 'PASS', 0)
    with gate.GateState(path, 'head', exe, tmp_path, [(name, command, {})]) as state:
        assert state.reusable(name, command, {})
        signature[0] = 'changed-runtime-input'
        assert not state.reusable(name, command, {})


@pytest.mark.parametrize('explicit', [None, 'claude/other-base'])
def test_inherited_base_is_the_argument_or_the_merge_target_not_a_hardcoded_branch(tmp_path, monkeypatch, explicit):
    sha = 'a' * 40
    monkeypatch.setattr(finish, 'RECEIPTS', tmp_path / 'receipts')
    monkeypatch.setattr(finish, 'PROOF_ROOT', str(tmp_path / 'proofs'))
    monkeypatch.setattr(finish, 'default_base', lambda root: 'claude/stage-test')
    asked = []
    monkeypatch.setattr(finish.subprocess, 'check_output', lambda c, **k:
                        '' if 'status' in c else (asked.append(c[-1]) or sha) if 'merge-base' in c else sha)
    monkeypatch.setattr(finish, 'run', lambda root, command, log: (0, ''))
    assert finish.check(tmp_path, base_ref=explicit) == 0
    assert asked == [explicit or 'claude/stage-test']
    assert 'play-1113' not in Path(finish.__file__).read_text()


def test_default_base_is_lane_merges_merge_target(tmp_path, monkeypatch):
    import lane_merge
    monkeypatch.setattr(lane_merge, 'merge_target', lambda root, base=None: 'target-sha')
    assert finish.default_base(tmp_path) == 'target-sha'


def test_build_phase_takes_one_pool_grant_and_one_ninja_call(tmp_path, monkeypatch):
    import build_tokens
    calls, entered = [], []
    monkeypatch.setattr(finish, 'run', lambda root, cmd, log: calls.append(cmd) or (0, ''))
    real = build_tokens.pooled_grant
    monkeypatch.setattr(build_tokens, 'pooled_grant', lambda *a, **k: entered.append(1) or real(*a, **k))
    results = finish.build_phase(tmp_path, tmp_path / 'proof')
    ninja = [c for c in calls if any('ninja_build.py' in part for part in c)]
    assert len(ninja) == 1 and entered == [1]
    assert all(kind in ninja[0] for kind in finish.NINJA_KINDS)
    assert set(results) == set(finish.TARGETS) and all(rc == 0 for rc, _ in results.values())


def test_build_phase_reruns_per_target_only_when_the_combined_call_fails(tmp_path, monkeypatch):
    calls = []

    def run(root, cmd, log):
        calls.append(cmd)
        return (1, 'boom') if len(calls) == 1 else (0, '')
    monkeypatch.setattr(finish, 'run', run)
    finish.build_phase(tmp_path, tmp_path / 'proof')
    assert sum(any('ninja_build.py' in p for p in c) for c in calls) == 1 + len(finish.NINJA_KINDS)


def test_scripts_tests_failures_are_named_by_node_id_not_by_the_whole_pytest_tail():
    """The scripts_tests detail holds durations and counts that differ on every run; the failure id must be the module's node id."""
    def log(seconds):
        return ('--- scripts_tests ---\n'
                'FAIL: scripts/tests/test_a.py (rc=1) scripts/tests/test_a.py::test_x\n'
                f'FAILED scripts/tests/test_a.py::test_x\n1 failed, 5 passed in {seconds}s\n'
                'FAIL: scripts/tests/test_b.py (rc=1)\n'
                '=====\n  CONTRACT CHECK RESULTS\n  scripts_tests  9.00s  FAIL  <---  why> x\n')
    first, second = finish.failures('contracts', 1, log('14.79')), finish.failures('contracts', 1, log('135.13'))
    assert first == second == ['scripts_tests\nscripts/tests/test_a.py::test_x', 'scripts_tests\nscripts/tests/test_b.py']
    assert finish.inherited(first, second, Path('.'), Path('.'))
    assert finish.failures('contracts', 1, log('1').replace('FAIL: ', 'x: ')) == ['<runner>']


def test_scripts_tests_module_with_several_failing_nodes_keeps_every_node():
    """#25: run_scripts_tests prints up to five node ids per FAIL: line; the parser used to drop the whole module when there were two."""
    log = ('--- scripts_tests ---\n'
           'FAIL: scripts/tests/test_a.py (rc=1) scripts/tests/test_a.py::test_old\n'
           'FAIL: scripts/tests/test_b.py (rc=1) scripts/tests/test_b.py::test_n1 scripts/tests/test_b.py::test_n2[a b]\n'
           '=====\n  CONTRACT CHECK RESULTS\n  scripts_tests  9.00s  FAIL  <---  why> x\n')
    assert finish.failures('contracts', 1, log) == ['scripts_tests\nscripts/tests/test_a.py::test_old',
                                                   'scripts_tests\nscripts/tests/test_b.py::test_n1',
                                                   'scripts_tests\nscripts/tests/test_b.py::test_n2[a b]']


def test_scripts_tests_unparsed_fail_line_is_rejected_not_ignored():
    log = ('--- scripts_tests ---\n'
           'FAIL: scripts/tests/test_a.py (rc=1) scripts/tests/test_a.py::test_old\n'
           'FAIL: ownership: something odd\n'
           '=====\n  CONTRACT CHECK RESULTS\n  scripts_tests  9.00s  FAIL  <---  why> x\n')
    assert '<runner>' in finish.failures('contracts', 1, log)
