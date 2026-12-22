"""saveload pins follow tools/sim_determinism.py: Linux reads and writes tests/saveload/baselines/linux/, every other platform the root dir."""
from __future__ import annotations

import os
import sys
from pathlib import Path
from unittest.mock import patch
import pytest

pytestmark = pytest.mark.portable

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import saveload_roundtrip as sl  # noqa: E402


def test_linux_pins_live_in_the_linux_subdir():
    with patch.object(sl.sys, "platform", "linux"):
        assert sl.baseline_path("mc2_01") == os.path.join(sl.BASELINE_DIR, "linux", "mc2_01.json")
        assert sl.text_ref_path("mc2_01") == os.path.join(sl.BASELINE_DIR, "linux", "mc2_01.text.txt")


def test_windows_pins_stay_in_the_root_dir():
    with patch.object(sl.sys, "platform", "win32"):
        assert sl.baseline_path("mc2_01") == os.path.join(sl.BASELINE_DIR, "mc2_01.json")
        assert sl.text_ref_path("mc2_01") == os.path.join(sl.BASELINE_DIR, "mc2_01.text.txt")


def test_first_save_only_pin_still_enforces_an_outside_mask_resave_difference():
    """The Linux pins are first-save-only but recorded a policy-matching re-save: a re-save that now differs outside the mask must fail."""
    base = {"mission": "m", "save_at": 10, "load_at": 20, "gates": {}, "exe": {"sha": "a", "dirty": 0},
            "comparison": {"mode": "exact"}, "mask": None, "judged": "first-save-only", "resave_present": True,
            "packets": 1, "overall": "d", "resave_identical": True, "resave_matches_policy": True, "runs": [["data", 0, 1, "h"]]}
    same = dict(base)
    ok, lines = sl.check_baseline_record(base, same)
    assert ok, lines
    outside = dict(base, resave_identical=False, resave_matches_policy=False)
    ok, lines = sl.check_baseline_record(base, outside)
    assert not ok and any("re-save" in ln for ln in lines)


def _changed_reload(base):
    return dict(base, resave_matches_policy=False, resave_identical=False,
                resave_overall='changed', resave_runs=[['data', 0, 1, 1, 'changed']])


def test_changed_reload_rejects_recorded_loss():
    import json
    base = json.loads((Path(sl.BASELINE_DIR) / 'mc2_01.json').read_text())
    base.update(resave_matches_policy=False, resave_identical=False,
                resave_runs=base['runs'], resave_overall='known-loss')
    ok, lines = sl.check_baseline_record(base, _changed_reload(base))
    assert not ok
    assert any(line.startswith('run 0 differs') for line in lines)


def test_committed_baselines_judge_reload():
    import json
    paths = sorted(Path(sl.BASELINE_DIR).rglob('*.json'))
    assert len(paths) == 10
    unjudged = set()
    for path in paths:
        base = json.loads(path.read_text())
        changed = _changed_reload(base)
        if not sl.check_baseline_record(base, dict(base))[0] or sl.check_baseline_record(base, changed)[0]:
            unjudged.add(path.relative_to(sl.BASELINE_DIR).as_posix())
    # OPEN mc2_03.json: its first save moved on main (run 75, sections packet 6519), so its re-save is not recorded (952).
    assert unjudged == {'linux/mc2_01.json', 'mc2_03.json'}, (
        f'Unjudged: {sorted(unjudged)}; on Windows record with '
        'py -3 tools/saveload_roundtrip.py --baseline --mission <mission> --install <install> '
        '--mask tools/save_noise_mask.json --first-save-only --out <dir> --save-dir <dir>/savegame; '
        'OPEN mc2_03.json: windowed, once its first save is explained; '
        'OPEN linux/mc2_01.json: on Linux record with '
        'python3 tools/saveload_roundtrip.py --baseline --mission mc2_01 --install <install> '
        '--mask tools/save_noise_mask.json --first-save-only --headless --out <dir> --save-dir <dir>/savegame')


@pytest.mark.parametrize('mission,first,resave', [
    ('mc2_01', '0cda75f7a2c7f0d2', 'ac170fc872dc7eb2'),
])
def test_committed_reload_has_only_known_loss(mission, first, resave):
    import json
    base = json.loads((Path(sl.BASELINE_DIR) / f'{mission}.json').read_text())
    assert base['overall'] == first
    assert base.get('resave_overall') == resave, (
        'Lane must record and verify the known reload loss. For a later authorized re-pin, update expected digests '
        'in the same Repin-Sim commit after save_inspect diff confirms only text packet 2 changes on reload.')
    fingerprint = base.get('data_fingerprint', {})
    assert fingerprint.get('digest') == '83436998c4ddbf5f'
    assert fingerprint.get('content_digest') == 'b0434cb5043f616c'
    before, after = base['runs'], base['resave_runs']
    assert len(before) == len(after)
    differences = [(a, b) for a, b in zip(before, after) if a != b]
    assert len(differences) == 1
    assert differences[0][0][:3] == differences[0][1][:3] == ['text', 2, 1]


def test_committed_baseline_content_fingerprints():
    import json
    for path in sorted(Path(sl.BASELINE_DIR).rglob('*.json')):
        fingerprint = json.loads(path.read_text()).get('data_fingerprint', {})
        if 'content_digest' in fingerprint:
            assert fingerprint['content_digest'] == 'b0434cb5043f616c', str(path)
