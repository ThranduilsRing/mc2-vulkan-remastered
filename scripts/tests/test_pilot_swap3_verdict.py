"""pilot_swap3_verdict.py: a synthetic swap3 log passes; each failure class is named."""
from __future__ import annotations

import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import pilot_swap3_verdict as v  # noqa: E402


def _lance(tick, at, order):
    return ["[PILOT v1] tick=%d event=lance_orders at=%s part=%d cur=%d last=%d" % (tick, at, p, o, o) for p, o in order]


def _log(skip_view=False, move=True, drift=False, extra=(), dispatch="order=move mechs=2 point=10,20", lost_possess=False):
    out, t = [], 0
    for n in range(1, 4):
        t += 100
        orders = [(11, 5 if (move or n > 1) else 0), (12, 5 if (move or n > 1) else 0)]
        pre = [(11, 0), (12, 0)] if n == 1 else orders
        if lost_possess and n > 1:
            pre = [(11, 0), (12, 0)]
        out += _lance(t, "possess", pre)
        out.append("[PILOT v1] tick=%d event=possess part=10" % t)
        out.append("[PILOT v1] tick=%d event=view view=chase" % (t + 10))
        if n == 1 and dispatch:
            out.append("[PILOT v1] tick=%d event=lance %s" % (t + 5, dispatch))
        if not (skip_view and n == 2):
            out.append("[PILOT v1] tick=%d event=view view=cockpit" % (t + 20))
        out.append("[PILOT v1] tick=%d event=view view=tactical" % (t + 30))
        out.append("[PILOT v1] tick=%d event=release" % (t + 40))
        out += _lance(t + 40, "release", [(11, 7 if drift and n == 3 else 5), (12, 5)] if move or n > 1 else [(11, 0), (12, 0)])
    return out + list(extra)


def test_pass():
    assert v.verdict(_log()) == []


def test_missing_swap():
    assert any("count 2" in f for f in v.verdict(_log()[:-8]))


def test_view_order():
    assert any("swap 2" in f for f in v.verdict(_log(skip_view=True)))


def test_orders_unchanged():
    assert any("unchanged" in f for f in v.verdict(_log(move=False)))


def test_lancemate_drift():
    assert any("differ" in f for f in v.verdict(_log(drift=True)))


def test_crash_token():
    assert any("crash" in f for f in v.verdict(_log(extra=["Assertion failed: x"])))


def test_crashed_asset_name_is_not_a_crash():
    assert v.verdict(_log(extra=["[CONTENT_COOK] source=data/tgl/lifeboatcrashed.tgl cache=miss"])) == []


def test_lost_order_at_possess_fails():
    assert any("differ" in f for f in v.verdict(_log(lost_possess=True)))


def test_refused_dispatch_fails():
    fl = v.verdict(_log(dispatch="order=move refused (no reticle point)"))
    assert any("dispatch" in f for f in fl)


def test_zero_recipients_fails():
    assert any("dispatch" in f for f in v.verdict(_log(dispatch="order=move mechs=0 point=1,1")))


def test_missing_dispatch_fails_even_if_rows_change():
    assert any("dispatch" in f for f in v.verdict(_log(dispatch="")))
