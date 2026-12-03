"""Mech bay pages (LOCATIONS = mcl_mb_layout.fit, CLASSIC = mcl_mb_layout_classic.fit): one grid, no overhangs, thin storage."""
from __future__ import annotations

import re
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
PAGES = ROOT / "data" / "defs" / "ui" / "packages" / "default" / "game"
STORAGE_MAX_W = 200          # storage panel interior, px of the 800x600 page (stock was 245)
CENTER = (356, 577)          # centre column (ADD/REMOVE, weight panel) edges
RECT_KEYS = ("rect", "legacyLocalRect", "controlRect", "hitRect", "artRect")


def load(name: str) -> dict[str, dict[str, str]]:
    text = (PAGES / name).read_text(encoding="utf-8-sig")
    out = {}
    for m in re.finditer(r"^Gui\w+ \{(.*?)^\}", text, re.S | re.M):
        body = m.group(1)
        kv = dict(re.findall(r'^\s*(\w+) = "?([^"\n]*)"?', body, re.M))
        key = kv.get("key", "")
        if key.startswith("game.mcl_mb_layout."):
            out[key[len("game.mcl_mb_layout."):]] = kv
    return out


def R(page, name, key="rect"):
    x, y, w, h = (int(v) for v in page[name][key].split(","))
    return x, y, x + w, y + h          # left, top, right, bottom


@pytest.fixture(params=["mcl_mb_layout.fit", "mcl_mb_layout_classic.fit"], ids=["locations", "classic"])
def page(request):
    return load(request.param), request.param.endswith("classic.fit")


def test_rect_keys_agree_and_inside_page(page):
    p, _ = page
    for name, kv in p.items():
        if "rect" not in kv or kv["rect"] == "0,0,0,0" or kv.get("role") in ("metadata", "animation"):
            continue
        for k in RECT_KEYS:
            if name.startswith("text."):    # stock text rows keep their legacy rect (cbills_text)
                break
            assert kv.get(k, kv["rect"]) == kv["rect"], f"{name}: {k} differs from rect"
        l, t, r, b = R(p, name)
        if name.startswith(("weight_warning",)):
            continue
        assert 0 <= l and 0 <= t and r <= 800 and b <= 600, f"{name} leaves the 800x600 page: {kv['rect']}"


def test_storage_is_thin_and_children_inside(page):
    p, _ = page
    sl, st, sr, sb = R(p, "rect.available_mechs_focus_rect")
    assert sr - sl <= STORAGE_MAX_W
    for n in ("rect.mech_storage_box", "text.mech_storage_header", "button.purchase_mechs_button",
              "image.mcl_mb_6_02", "image.mcl_mb_6_03"):
        l, t, r, b = R(p, n)
        assert sl <= l and r <= sr, f"{n} crosses the storage panel edge ({l},{r} vs {sl},{sr})"
    bl, _, br, _ = R(p, "button.purchase_mechs_button")
    assert (bl, br) == (sl, sr), "BUY/SELL spans exactly the storage panel"
    assert abs(R(p, "text.mech_storage_header")[0] - R(p, "rect.mech_storage_box")[0]) <= 1
    assert sl >= CENTER[1] + 11 - 1, "storage starts after the centre column's right post"


def test_centre_column_shares_edges(page):
    p, classic = page
    cl, cr = CENTER
    add, rem = R(p, "button.add_mech_button"), R(p, "button.remove_mech_button")
    s, t = R(p, "image.s"), R(p, "image.t")
    tw = R(p, "rect.team_weight")
    for n, (l, _, r, _) in {"add": add, "s": s, "t": t, "weight": tw}.items():
        assert abs(l - cl) <= 1, f"{n} left edge {l}"
    for n, (_, _, r, _) in {"remove": rem, "s": s, "t": t, "weight": tw}.items():
        assert abs(r - cr) <= 1, f"{n} right edge {r}"
    if classic:
        assert add[3] <= rem[1]                               # stacked
    else:
        assert add[1] == rem[1] and add[2] <= rem[0] + 1      # side by side, one top
    # the gauge brackets sit on the panel edges, the arc is centred between them
    bl, br = R(p, "image.team_weight_bracket_left"), R(p, "image.team_weight_bracket_right")
    assert abs(bl[0] - cl) <= 1 and abs(br[2] - cr) <= 1
    arc = R(p, "list.list")
    assert abs((arc[0] + arc[2]) - (cl + cr)) <= 2
    m5, p5 = R(p, "button.refund_drop_weight_button"), R(p, "button.buy_drop_weight_button")
    assert m5 == R(p, "button.refund_drop_weight_button", "textRect")
    assert p5 == R(p, "button.buy_drop_weight_button", "textRect")
    assert m5[2] <= arc[0] and arc[2] <= p5[0]
    assert bl[2] <= m5[0] and p5[2] <= br[0]
    cur0, cur1 = R(p, "image.brackets_around_current_team_weight_limit_thing"), R(p, "image.brackets_around_current_team_weight_limit_thing_01")
    assert cur0[2] == cur1[0] and cur0[0] == m5[0] and cur1[2] == p5[2]
    assert bl[0] >= tw[0] and br[2] <= tw[2]


@pytest.mark.parametrize("size", [(1920, 1080), (2560, 1440), (3840, 2160), (2000, 1084)])
def test_weight_gauge_containment(page, size):
    p, _ = page
    scale = min(size[0] / 800, size[1] / 600)
    ox, oy = (size[0] - 800 * scale) / 2, (size[1] - 600 * scale) / 2

    def display(rect):
        l, t, r, b = rect
        return l * scale + ox, t * scale + oy, r * scale + ox, b * scale + oy

    def inside(inner, outer):
        l, t, r, b = display(inner)
        ol, ot, or_, ob = display(outer)
        assert ol <= l <= r <= or_ and ot <= t <= b <= ob

    panel = R(p, "rect.team_weight")
    for part in ("list.list", "text.team_weight_limit_header", "image.team_weight_icon",
                 "button.refund_drop_weight_button", "button.buy_drop_weight_button",
                 "image.team_weight_bracket_left", "image.team_weight_bracket_right"):
        inside(R(p, part), panel)

    arc = R(p, "list.list")
    l, t, r, b = arc
    # The stock 115x60 mask has its ray origin at (57, 57) and radius 50.
    sx, sy = (r - l) / 115, (b - t) / 60
    cx, cy = l + 57 * sx, t + 57 * sy
    inside((cx - 50 * sx, cy - 50 * sy, cx + 50 * sx, cy), arc)
    assert abs(cx - (l + r) / 2) <= sx / 2
    left_box = R(p, "image.brackets_around_current_team_weight_limit_thing")
    right_box = R(p, "image.brackets_around_current_team_weight_limit_thing_01")
    readout_box = (left_box[0], left_box[1], right_box[2], right_box[3])
    inside(readout_box, panel)
    for part in ("text.current_team_weight_header", "text.team_weight_readout"):
        inside(R(p, part), readout_box)


def test_lower_row_edges_and_bottoms(page):
    p, _ = page
    load_l, load_t, load_r, load_b = R(p, "list.loadout")
    mod = R(p, "button.change_weapons_button")
    var = R(p, "text.variant_name_header")
    assert (mod[0], mod[2]) == (load_l, load_r) == (var[0], var[2])
    assert R(p, "rect.component_info_box") == (load_l, load_t, load_r, load_b)
    assert load_b < mod[1]                                    # list above the button, no overlap
    cap = R(p, "image.new_static_to_left_of_mechlab_button")
    assert cap[2] == mod[0] and cap[1] == mod[1] and cap[3] == mod[3]
    # one bottom line: stats block, mech preview and MODIFY 'MECH
    bottoms = {R(p, "image.mech_info_jump_dist_icon")[3], R(p, "image.mech_picture_bottom_bracket")[3], mod[3]}
    assert max(bottoms) - min(bottoms) <= 1, bottoms
    for n in ("image.mcl_mb_6", "image.mcl_mb_6_01"):         # the button's end caps stay inside it
        l, t, r, b = R(p, n)
        assert mod[0] <= l and r <= mod[2] and mod[1] <= t and b <= mod[3]


def test_top_rows_and_header_strip_aligned(page):
    p, classic = page
    assert R(p, "button.rules")[1] == R(p, "button.main_menu_button")[1], "RULES and MAIN MENU share a top"
    assert R(p, "text.help_text")[3] == R(p, "button.back_button")[3] - 1 or abs(R(p, "text.help_text")[3] - R(p, "button.back_button")[3]) <= 1
    if not classic:
        assert abs(R(p, "text.mech_storage_header")[1] - R(p, "text.deployment_teams_header")[1]) <= 2


def test_default_view_is_classic_and_tab_label():
    opts = (ROOT / "Gates" / "render_options.h").read_text(encoding="utf-8")
    assert re.search(r"bool mechLabLocations = false;", opts)
    assert re.search(r"bool mechBayExperimental = false;", opts)   # the bay has its own switch, CLASSIC by default (owner 12-03)
    for f in ("code/logistics_blank_rects.h", "code/mechlabscreen.cpp"):
        assert "EXPERIMENTAL LAYOUT" in (ROOT / f).read_text(encoding="utf-8", errors="replace"), f
