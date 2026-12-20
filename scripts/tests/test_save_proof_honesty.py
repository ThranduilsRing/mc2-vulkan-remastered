import sys
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
import saveload_roundtrip as sl
import campaign_save_roundtrip as campaign


def test_continuation_requires_state_digests():
    lines = [f'[SIMID v1] simframe={i} t={i / 30:.3f} n=2 '
             for i in (0, 1, 2, 0, 1)]
    ok, report = sl.analyze(lines, frames_needed=2)
    assert not ok, report


def test_campaign_rejects_changed_pilot_packet_kind():
    a = [(0, b'version'), (0, b'campaign'), (1, b'pilot'), (1, b'pilot')]
    b = a[:3] + [(2, b'other')]
    with patch.object(campaign.si, 'load', side_effect=lambda p: (None, a if p == 'a' else b)), \
         patch.object(campaign.si, 'packet_kind', side_effect=lambda typ, raw: 'MechWarriorData' if typ == 1 else 'other'), \
         patch.object(campaign, 'logistics_text', return_value='same logistics'):
        assert campaign.compare('a', 'b') == 1
