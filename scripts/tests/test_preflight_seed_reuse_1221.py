"""Preflight leaves the lane seed unread when the deploy row reuses the install (49 of 49 merge gates, 12-19..21), and only then: the install's own
bytes are always hashed, any doubt runs the seed checks, and a deploy row that does deploy after all checks the seed first."""
import csv
import hashlib
from pathlib import Path
import sys
from types import SimpleNamespace

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import deploy_payload
import exe_fingerprint
import merge_gate as gate
import seed_parity

HEAD = 'a' * 40


def manifest(root, files):
    root.mkdir(parents=True, exist_ok=True)
    with (root / '.deployed_manifest.csv').open('w', newline='') as f:
        w = csv.writer(f)
        w.writerow(['manifest_version', 'v1'])
        w.writerow(['relpath', 'sha256', 'bytes', 'src_commit'])
        for rel, data in files.items():
            (root / rel).write_bytes(data)
            w.writerow([rel, hashlib.sha256(data).hexdigest(), len(data), HEAD])


@pytest.fixture
def world(tmp_path, monkeypatch):
    """Real manifests and real byte checks (verify_published_identity, staleness_report) on a tiny build, install and seed."""
    build = tmp_path / 'build64-ninja'
    (build / 'out/tools/asset_viewer').mkdir(parents=True)
    (build / 'mc2.exe').write_bytes(b'exe')
    install, seed = tmp_path / 'install', tmp_path / 'seed'
    manifest(install, {'mc2.exe': b'exe', 'lib.dll': b'dll', 'data.fst': b'data'})
    manifest(seed, {'mc2.exe': b'old exe', 'lib.dll': b'dll'})
    monkeypatch.setattr(gate, 'ROOT', tmp_path)
    monkeypatch.setattr(gate, 'SEED_UNCHECKED', None)
    monkeypatch.setattr(gate, 'PREFLIGHT_PARTS', {})
    monkeypatch.setattr(deploy_payload, 'intentional_payload', lambda *a, **k: None)
    monkeypatch.setattr(deploy_payload, 'published_shader_sources', lambda *a: {})
    monkeypatch.setattr(exe_fingerprint, 'extract', lambda path: dict(present=True, sha=HEAD, dirty=0))
    monkeypatch.setattr(exe_fingerprint, 'build_current', lambda *a: True)
    w = SimpleNamespace(tmp=tmp_path, install=install, seed=seed, parity=[], hashed=[], parity_error=None)

    def require_seed(path):
        w.parity.append(Path(path).name)
        if w.parity_error:
            raise SystemExit(w.parity_error)
    monkeypatch.setattr(seed_parity, 'require_seed', require_seed)
    real = deploy_payload.staleness_report
    monkeypatch.setattr(deploy_payload, 'staleness_report', lambda t, **k: w.hashed.append(Path(t).name) or real(t, **k))
    w.steps = [('deploy', ['py', 'deploy_payload.py', str(install), '--allow-new-target'], {}), ('tier1', ['runtime'], {})]
    w.preflight = lambda **k: gate.preflight(HEAD, install, 1, w.steps, seed=seed, **k)
    return w


def test_a_reused_deploy_never_reads_the_seed(world, capsys):
    (world.seed / 'lib.dll').write_bytes(b'corrupt')
    world.parity_error = 'stale seed'
    assert world.preflight() == 0 and world.parity == [] and world.hashed == []
    out = capsys.readouterr().out
    assert 'the deploy row reuses it: seed' in out and 'install bytes=' in out and 'seed bytes' not in out
    assert gate.SEED_UNCHECKED == world.seed


@pytest.mark.parametrize('rel', ['mc2.exe', 'lib.dll', 'data.fst'])
def test_one_changed_byte_in_the_install_is_still_refused_and_brings_the_seed_checks_back(world, capsys, rel):
    (world.install / rel).write_bytes(b'dirt')
    assert world.preflight() == 1 and world.parity == ['seed'] and world.hashed == ['install', 'seed'] and gate.SEED_UNCHECKED is None
    assert f'published identity {world.install}' in capsys.readouterr().out


@pytest.mark.parametrize('why', ['fresh', 'another target', 'no target', 'unknown'])
def test_the_seed_is_checked_whenever_the_deploy_may_run(world, monkeypatch, why):
    world.parity_error = 'stale seed'
    kw = {}
    if why == 'fresh':
        kw = dict(reuse_ok=False)
    elif why == 'another target':
        world.steps[0][1][2] = str(world.tmp / 'elsewhere')
    elif why == 'no target':
        world.steps[0] = ('deploy', ['py', 'deploy_payload.py', '--target', 'game'], {})
    else:
        monkeypatch.setattr(gate.gate_reuse, 'install_current', lambda *a: False)
    assert world.preflight(**kw) == 1 and world.parity == ['seed'] and 'seed' in world.hashed and gate.SEED_UNCHECKED is None


def run_deploy_row(world, monkeypatch):
    launched = []
    monkeypatch.setattr(gate, 'git', lambda *args: HEAD)
    monkeypatch.setattr(gate, 'log_lease_holders', lambda: None)
    monkeypatch.setattr(gate, 'ACTIVE_STATE', None)
    monkeypatch.setattr(gate, 'check_capture_commit', lambda *a: None)
    monkeypatch.setattr(gate, 'post_deploy_data_status', lambda name, command, status: status)
    rc = gate.execute(world.steps[:1], HEAD, runner=lambda command, **k: launched.append(command) or SimpleNamespace(returncode=0))
    return rc, launched


def test_an_install_that_changed_after_preflight_is_not_deployed_from_an_unchecked_bad_seed(world, monkeypatch, capsys):
    assert world.preflight() == 0
    (world.install / 'lib.dll').write_bytes(b'dirt')
    world.parity_error = 'stale seed'
    rc, launched = run_deploy_row(world, monkeypatch)
    assert rc == 1 and launched == [] and world.parity == ['seed'] and 'deploy not run: seed parity: stale seed' in capsys.readouterr().out


def test_an_install_that_changed_after_preflight_deploys_from_a_checked_good_seed(world, monkeypatch):
    assert world.preflight() == 0
    (world.install / 'lib.dll').write_bytes(b'dirt')
    _, launched = run_deploy_row(world, monkeypatch)
    assert len(launched) == 1 and world.parity == ['seed'] and world.hashed == ['seed'] and gate.SEED_UNCHECKED is None


def test_a_reused_deploy_row_leaves_the_seed_alone(world, monkeypatch):
    assert world.preflight() == 0
    rc, launched = run_deploy_row(world, monkeypatch)
    assert rc == 0 and launched == [] and world.parity == []


def test_the_gate_time_line_names_preflight_and_a_slow_one_alarms(monkeypatch, capsys, tmp_path):
    out = tmp_path / 'over.txt'
    monkeypatch.setattr(gate, 'ROW_RESULTS', {'tier1': dict(seconds=150)})
    monkeypatch.setattr(gate, 'PREFLIGHT_PARTS', {'install bytes': 60.0, 'seed bytes': 120.0, 'total': 203.0})
    assert gate.gate_budget(0, 300, 0, 'abc', out) is False
    assert '[GATE_TIME] preflight=203s, tier1=150s' in capsys.readouterr().out
    assert 'preflight 203s > budget 90s; parts: seed bytes=120s, install bytes=60s' in out.read_text()
    out.unlink()
    monkeypatch.setattr(gate, 'PREFLIGHT_PARTS', {'install bytes': 60.0, 'total': 70.0})
    assert gate.gate_budget(0, 300, 0, 'abc', out) is False and not out.exists()
