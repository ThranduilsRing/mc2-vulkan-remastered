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


def test_failure_ids_and_fail_closed():
    unit = finish.command('mc2_tests')
    assert 'tools/build_contract_harnesses.py' in unit and '--unit-only' in unit and '--run' not in unit
    assert finish.failures('pytest', 1, 'FAILED scripts/tests/test_a.py::test_x - bad\n') == ['scripts/tests/test_a.py::test_x']
    assert finish.failures('contracts', 1, '  alpha  1.04s  FAIL  <--- reason') == ['alpha']
    assert finish.failures('contracts', 1, 'bash unavailable') == ['<runner>']
    assert not finish.inherited(['<runner>'], ['<runner>'], Path('a'), Path('b'))
    assert finish.inherited(['a/x.cpp: error C1000: broken'], ['b/x.cpp: error C1000: broken'], Path('a'), Path('b'))
    assert not finish.inherited(['new failure'], ['old failure'], Path('a'), Path('b'))


def test_receipt_rejects_stale_failed_and_partial(tmp_path, monkeypatch, capsys):
    sha = 'a' * 40
    monkeypatch.setattr(finish, 'RECEIPTS', tmp_path)
    monkeypatch.setattr(lane_merge, 'git_out', lambda *a: sha)
    monkeypatch.setattr(lane_merge.lane_merge_trust, 'delegate', lambda *a: None)
    monkeypatch.setattr(lane_merge, 'pin_cpus', lambda *a: None)
    assert lane_merge.main(['--batch', sha, '--dry-run', '--root', str(tmp_path)]) == 5
    assert 'lane_finish_check' in capsys.readouterr().err
    doc = dict(schema=finish.SCHEMA, tip=sha, verdict='PASS',
               rows=[dict(name=n, status='PASS') for n in (*finish.TARGETS, 'pytest', 'contracts')])
    for change in ({'tip': 'b' * 40}, {'verdict': 'FAIL'}, {'rows': []}, {'schema': 0}, {}):
        finish.write_json(finish.receipt_path(sha), {**doc, **change})
        assert lane_merge.missing_receipts(str(tmp_path), [sha]) == ([sha] if change else [])


def test_baseline_same_ids_cached_by_base(tmp_path, monkeypatch):
    monkeypatch.setattr(finish, 'RECEIPTS', tmp_path / 'receipts')
    tree = tmp_path / 'finish-base' / ('b' * 40)
    (tree / '.git').mkdir(parents=True)
    calls = []
    def run(root, command, log):
        calls.append(command)
        return 1, 'FAILED scripts/tests/test_x.py::test_old - old\n'
    monkeypatch.setattr(finish, 'run', run)
    ids = ['scripts/tests/test_x.py::test_old']
    first = finish.baseline_check(tmp_path, 'b' * 40, 'pytest', ids, tmp_path)
    assert finish.baseline_check(tmp_path, 'b' * 40, 'pytest', ids, tmp_path) == first
    assert len(calls) == 1 and ids[0] in calls[0] and 'scripts/tests' not in calls[0]


@pytest.mark.parametrize('new', [False, True])
def test_finish_runs_every_target_and_only_new_fails(tmp_path, monkeypatch, new):
    sha = 'a' * 40
    monkeypatch.setattr(finish, 'RECEIPTS', tmp_path / 'receipts')
    monkeypatch.setattr(finish, 'PROOF_ROOT', str(tmp_path / 'proofs'))
    monkeypatch.setenv('MC2_LANE_SCRATCH', str(tmp_path))
    monkeypatch.setattr(finish.subprocess, 'check_output', lambda c, **k:
                        '' if 'status' in c else sha)
    seen = []
    def run(root, command, log):
        seen.append(command)
        return (1, 'FAILED scripts/tests/test_x.py::test_old - old') if 'pytest' in command else (0, '')
    monkeypatch.setattr(finish, 'run', run)
    monkeypatch.setattr(finish, 'baseline_check', lambda *a:
                        ([] if new else ['scripts/tests/test_x.py::test_old'], tmp_path, 'base.json'))
    assert finish.check(tmp_path) == int(new)
    doc = json.loads(finish.receipt_path(sha).read_text())
    assert len(seen) == 7 and finish.valid_receipt(doc, sha) == (not new)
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


@pytest.mark.parametrize('repaired', [True, False])
def test_manifest_refresh_once_then_recheck(tmp_path, monkeypatch, repaired):
    import deploy_payload
    target, seed = tmp_path / 'candidate', tmp_path / 'seed'
    calls = []
    monkeypatch.setattr(gate, 'refresh_gate_install', lambda *a: calls.append(a))
    def report(*a, **kw):
        assert kw == {'full': True}
        return dict(has_manifest=True, version_ok=True, missing=[], stale=[] if calls and repaired else ['mc2.exe'])
    monkeypatch.setattr(deploy_payload, 'staleness_report', report)
    if repaired:
        gate.verify_seed_bytes(target, target, seed, 'head')
    else:
        with pytest.raises(ValueError, match='after automatic refresh'):
            gate.verify_seed_bytes(target, target, seed, 'head')
    assert calls == [(target, 'head')]
    monkeypatch.setattr(deploy_payload, 'staleness_report', lambda *a, **k:
                        dict(has_manifest=True, version_ok=True, missing=[], stale=['mc2.exe']))
    with pytest.raises(ValueError, match='published seed bytes'):
        gate.verify_seed_bytes(seed, target, seed, 'head')
    assert len(calls) == 1


@pytest.mark.parametrize('dirty,rc', [(True, 0), (False, 0), (False, 1)])
def test_refresh_uses_clean_head_deploy(tmp_path, monkeypatch, dirty, rc):
    calls = []
    monkeypatch.setattr(gate, 'git', lambda *a: 'head' if a[0] == 'rev-parse' else ' M script.py' if dirty else '')
    monkeypatch.setattr(gate, 'run_child', lambda command, **k: calls.append(command) or SimpleNamespace(returncode=rc))
    if dirty or rc:
        with pytest.raises(ValueError):
            gate.refresh_gate_install(tmp_path, 'head')
    else:
        gate.refresh_gate_install(tmp_path, 'head')
    assert bool(calls) == (not dirty)
    if calls:
        assert '--no-pack' in calls[0] and '--full-verify' in calls[0] and str(tmp_path) in calls[0]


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
