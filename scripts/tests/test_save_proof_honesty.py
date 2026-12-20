"""Save/determinism proof tools fail on missing digests, dropped packets, no save (Astra 12-19 testgap-save-load #4 #5 #6 #7 #8 #9)."""
import sys
from pathlib import Path
from unittest.mock import patch

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / 'tools'))
sys.path.insert(0, str(ROOT / 'scripts'))
import campaign_save_roundtrip as campaign  # noqa: E402
import run_player_path as rpp  # noqa: E402
import saveload_roundtrip as sl  # noqa: E402
import sim_determinism as sd  # noqa: E402

FULL = 'n=2 nobj=3 nabl=1 rng=4/5/6 graded=aa visual=bb strict=cc objects=dd abl=ee animrng=7'


def _rewind(payload):
    """Contiguous ticks before and after a load that rewinds the clock to tick 1, every line carrying `payload`."""
    pre = [f'[SIMID v1] simframe={i} t={i / 30:.3f} {payload}' for i in range(4)]
    post = [f'[SIMID v1] simframe={4 + i} t={(1 + i) / 30:.3f} {payload}' for i in range(3)]
    return pre + post


def test_full_observations_pass_the_continuation():
    ok, report = sl.analyze(_rewind(FULL), frames_needed=3)
    assert ok, report


@pytest.mark.parametrize('drop', ['', 'n', 'nobj', 'nabl', 'rng', 'graded', 'strict', 'objects', 'abl', 'animrng'])
def test_analyze_rejects_incomplete_observations_in_both_halves(drop):
    payload = '' if not drop else ' '.join(f for f in FULL.split() if not f.startswith(drop + '='))
    ok, report = sl.analyze(_rewind(payload), frames_needed=3)
    assert not ok, report
    assert 'missing' in ' '.join(report) and (not drop or drop in ' '.join(report)), report


def _save(path, packets):
    sl.si.scs.write(str(path), packets, False)
    return str(path)


def test_lossy_baseline_does_not_waive_new_resave_corruption(tmp_path):
    first_pk = [(0, b'00.06.01.0614\0'), (4, b'mission' * 40), (4, b'M' * 300)]
    lossy_pk = first_pk[:2] + [(4, b'L' * 300)]          # the known, recorded re-save loss
    corrupt_pk = first_pk[:2] + [(4, b'L' * 77 + b'X' + b'L' * 222)]
    first, lossy, corrupt = (_save(tmp_path / n, p) for n, p in (('a.ims', first_pk), ('b.ims', lossy_pk), ('c.ims', corrupt_pk)))
    fp = {'sha': 'abc', 'dirty': 0}
    base = sl.baseline_record('m', 10, 20, first, lossy, fp, first_save_only=True, rc=0)
    assert base['resave_matches_policy'] is False
    assert sl.check_baseline_record(base, sl.baseline_record('m', 10, 20, first, lossy, fp, first_save_only=True, rc=0))[0]
    ok, report = sl.check_baseline_record(base, sl.baseline_record('m', 10, 20, first, corrupt, fp, first_save_only=True, rc=0))
    assert not ok, report
    assert 're-save' in ' '.join(report) and 'run 1 differs' in ' '.join(report), report


@pytest.mark.parametrize('rel', ['data/missions/example.fit', 'data/objects/example.csv'])
def test_fingerprint_detects_same_size_loose_simulation_edit(tmp_path, rel):
    f = tmp_path / rel
    f.parent.mkdir(parents=True)
    f.write_text('speed = 10\n', encoding='utf-8')
    before = sd.data_fingerprint(str(tmp_path), {})
    f.write_text('speed = 90\n', encoding='utf-8')
    after = sd.data_fingerprint(str(tmp_path), {})
    assert sd.fingerprint_mismatch(before, after), (before, after)
    assert not sd.fingerprint_mismatch(after, sd.data_fingerprint(str(tmp_path), {}))


def test_legacy_pin_without_content_digest_still_compares_the_size_digest():
    assert not sd.fingerprint_mismatch({'digest': 'd1'}, {'digest': 'd1', 'content_digest': 'c'})
    assert sd.fingerprint_mismatch({'digest': 'd1'}, {'digest': 'd2', 'content_digest': 'c'})


def test_campaign_rejects_one_retyped_pilot_among_multiple(capsys):
    a = [(0, b'version'), (0, b'campaign'), (1, b'pilot'), (1, b'pilot')]
    b = a[:3] + [(2, b'other')]
    with patch.object(campaign.si, 'load', side_effect=lambda p: (None, a if p == 'a' else b)), \
         patch.object(campaign.si, 'packet_kind', side_effect=lambda typ, raw: 'MechWarriorData' if typ == 1 else 'other'), \
         patch.object(campaign, 'logistics_text', return_value='same logistics'):
        assert campaign.compare('a', 'b') == 1
    assert '[3]' in capsys.readouterr().out


GOOD_CAMPAIGN = ('FITini \r\n[Version]\r\nl VersionNumber = 10004\r\n[General]\r\nl VariantCount = 0\r\nl PilotCount = 2\r\n'
                 'st CampaignFile = "data/campaign/campaign.fit"\r\nFITend\r\n')


def test_mods_save_requires_a_new_parseable_campaign_save(tmp_path):
    sc = rpp.parse_scenario(ROOT / 'tests/player_path_mods/mods_save.pp')
    assert sc['saves'] == ['mco.fit']
    save_dir = tmp_path / 'savegame'
    save_dir.mkdir()
    before = rpp.saves_snapshot(save_dir)
    assert rpp.save_problems(save_dir, sc['saves'], before)                 # screenshot and mark done, but no save
    (save_dir / 'mco.fit').write_bytes(b'FITini \r\n[General]\r\n')         # truncated
    assert rpp.save_problems(save_dir, sc['saves'], before)
    (save_dir / 'mco.fit').write_text(GOOD_CAMPAIGN, encoding='latin-1')
    assert rpp.save_problems(save_dir, sc['saves'], before) == []
    assert rpp.save_problems(save_dir, sc['saves'], rpp.saves_snapshot(save_dir))   # present before the run: not a new save


def test_normal_simid_line_gap_is_documented():
    """Finding #6 (PARTIAL): heat and RNG-state are hashed only on the replay/net path; the gap is documented, not hidden."""
    src = (ROOT / 'code/sim_identity.cpp').read_text(encoding='utf-8')
    doc = (ROOT / 'docs/known_issues.md').read_text(encoding='utf-8')
    assert 'SIMID-NORMAL-COVERAGE' in src and 'SIMID-NORMAL-COVERAGE' in doc
