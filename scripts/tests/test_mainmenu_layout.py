import re
from pathlib import Path

FIT = Path(__file__).resolve().parents[2] / "data/defs/ui/packages/default/game/mcl_mm.fit"
FRAME = (268, 116, 536, 497)  # inner black panel: x0, y0, x1, y1


def buttons():
    s = FIT.read_text(encoding="utf-8")
    out = {}
    for m in re.finditer(r'key = "game\.mcl_mm\.button\.(\w+)".*?\n    rect = "(\d+),(\d+),(\d+),(\d+)"', s, re.S):
        out[m.group(1)] = tuple(int(v) for v in m.groups()[1:])
    out.pop("info_legalese_button", None)
    return out


def test_ten_buttons_fit_frame_editor_above_exit():
    b = buttons()
    assert len(b) == 10
    rows = sorted(b.items(), key=lambda kv: kv[1][1])
    assert [k for k, _ in rows][-2:] == ["editor", "exit"]
    for _, (x, y, w, h) in rows:
        assert FRAME[0] <= x and x + w <= FRAME[2] and FRAME[1] <= y and y + h <= FRAME[3]
    for (_, a), (_, c) in zip(rows, rows[1:]):
        assert a[1] + a[3] <= c[1]
