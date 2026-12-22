"""Content guards for the restored mech lab and world-marker routes."""

import os
from pathlib import Path
import re
import subprocess

import pytest

from scripts import console_child

ROOT = Path(__file__).resolve().parents[2]
FIT = "data/defs/ui/packages/default/game/mcl_mc.fit"
LAB = "code/mechlabscreen.cpp"
VARIANT = "code/logisticsvariant.cpp"
STATS = "code/logisticsvariant_stats.cpp"


def source(path):
    ref = os.environ.get("MC2_OWNER_FIXES_PROOF_REF")
    if ref:
        return console_child.run_console(subprocess.check_output,
                                         ["git", "show", f"{ref}:{path}"], cwd=ROOT, text=True)
    return (ROOT / path).read_text(encoding="utf-8")


def body(path, signature):
    return source(path).split(signature, 1)[1].split("\n}", 1)[0]


def control(key):
    return source(FIT).split(f'key = "game.mcl_mc.{key}"', 1)[1].split("\n[", 1)[0]


def rect(key):
    return tuple(map(int, re.search(r'\bcontrolRect = "([\d,]+)"', control(key))[1].split(",")))


def test_cost_label():
    x, y, w, h = rect("text.cost_of_changes_header")
    vx, vy, _, _ = rect("text.cost_of_changes_readout")
    assert y == vy and x + w <= vx
    assert h >= int(re.search(r"fontSize = (\d+)", control("text.cost_of_changes_header"))[1])
    init = body(LAB, "int MechLabScreen::init(")
    assert f"textObjects[4].moveTo({x}, {y})" in init
    assert f"textObjects[4].resize({w}, {h})" in init
    assert f"textObjects[5].moveTo({vx}, {vy})" in init
    masks = source("code/logistics_blank_rects.h").split("kLab[] = {", 1)[1].split("};", 1)[0]
    for coords in re.findall(r"\{([\d, ]+)\}", masks):
        mx, my, mw, mh = map(int, coords.split(","))
        assert x + w <= mx or mx + mw <= x or y + h <= my or my + mh <= y


def test_bulk_action_labels():
    labels = re.search(r'labels\[\]\{([^}]+)\}', body(LAB, "void MechLabScreen::drawLocationView(")).group(1)
    for action in ("STRIP ARMOR", "MAX ARMOR", "STRIP WEAPONS"):
        assert f'"{action}"' in labels
        assert f'visibleText = "{action}"' in control(f"button.{action.lower().replace(' ', '_')}_button")


def test_selected_weapon_header():
    render = body(LAB, "void MechLabScreen::render(")
    assert render.count("blankRects(") == 1
    assert render.index("blankRects(") < render.index("headerIcon.render()")
    select = body(LAB, "MechLabScreen::setComponent(")
    assert 'iconPath.init(artPath, pCurComponent->getIconFileName(), "tga")' in select
    assert "headerIcon.setTexture(iconPath)" in select
    assert "headerIcon.setComponent(*pCurComponent)" in select

    def view_values(field):
        return map(int, re.search(rf"{field} = locationViewActive\(\) \? (\d+)\.f : (\d+)\.f", render).groups())

    for icon_x, icon_w, text_x in zip(view_values("iconX"), view_values("iconW"), view_values("infoX")):
        assert icon_x + icon_w <= text_x
    heat_y, range_y = map(int, re.findall(r"line\((\d+),", render)[-2:])
    meter_rows = [int(y) for y in re.findall(r"meter\([^,]+, (\d+),", render)]
    assert meter_rows == [heat_y + 12, heat_y + 12, range_y + 12]


def test_title_bar_toggle():
    layout = source("code/mechlab_loc_layout.h")
    x, y, w, h = map(int, re.search(r"toggleRect\(\) \{ return \{([^}]+)\}", layout)[1].split(","))
    tx, ty, tw, th = rect("text.mech_lab_header")
    assert tx + tw - w <= x and ty <= y and y + h <= ty + th
    assert x + w <= rect("image.cbills_icon")[0]
    assert w / 2 >= 87
    render = body(LAB, "void MechLabScreen::drawLocationView(")
    assert 'text({toggle.x,toggle.y+2,toggle.w*.5f,toggle.h},"EXPERIMENTAL LAYOUT"' in render
    assert 'text({toggle.x+toggle.w*.5f,toggle.y+2,toggle.w*.5f,toggle.h},"CLASSIC"' in render
    assert render.index('"CLASSIC"') < render.index("if (!on) return")
    update = body(LAB, "void MechLabScreen::update()")
    assert "toggleRect().contains" in update
    assert "setLocationView(userInput->getMouseX() < mc2::mechlab_loc::toggleRect().cx())" in update


def test_dirty_picker_preserves_edits_until_accept():
    update = body(LAB, "void MechLabScreen::update()")
    picker = update.split("mechList.update();", 1)[1].split("mechList.pointInside", 1)[0]
    assert re.search(r"if \(pVariant && \(!original \|\| !\(original->get\(\) == \*pVariant\)\)\).*?"
                     r"mechList.SelectItem.*?handleMessage\(0, MB_MSG_NEXT\);[^\n]*\s+return;\s+}",
                     picker, re.S)
    assert picker.index("MB_MSG_NEXT") < picker.index("setMechToModify")
    dialog = update.split("if ( bSaveDlg )", 1)[1].split("else if ( bErrorDlg )", 1)[0]
    accept, cancel = dialog.split("== NO )")
    assert "acceptMechModifications(" in accept and "status = UP;" in accept
    assert "bSaveDlg = 0;" in cancel and "pCurDialog->end();" in cancel
    assert "acceptMechModifications(" not in cancel and "begin()" not in cancel


def test_classic_fitting_and_placement_routes():
    init = body(VARIANT, "int LogisticsChassis::init(")
    assert "stockOmniMech(authoredName)" in init
    assert re.search(r"offset \+= 97.*?VariantInfo.*?ComponentPlacement.*?stockMountsKnown = true;.*?"
                     r"std::find\(seen.begin.*?offset \+ 26 \+ \*item.*?while \(std::count", init, re.S)
    fit = body(VARIANT, "LogisticsVariant::stockWeaponLocation(")
    assert "stockWeaponLayout(chassis->stockWeaponSlots, chassis->omniMech, chassis->stockMountsKnown)" in fit
    assert "unrestricted || (candidate.allowed" in fit
    add = body(STATS, "LogisticsVariant::addComponent( LogisticsComponent")
    assert add.index("restoreLocationRecord(locationRecord())") < add.index("layoutState.version = 2")
    assert "layoutState.version = std::max(layoutState.version, 1)" in body(STATS, "LogisticsVariant::removeComponent(")
    assert "if (chassis->omniMech) return NO_MORE_ARMOR" in body(STATS, "LogisticsVariant::canAddComponent(")
    assert "std::unexpected(NO_MORE_ARMOR)" in body(STATS, "LogisticsVariant::removeComponent(")


def test_world_hud_markers_composite_over_water_and_grass():
    # Owner 11-14, re-ruled 12-03 after the M8 regression: the red sensor/move diamonds and the compass draw on top of
    # water and grass. Routing world HUD markers to scene depth (a79bb42af) sank them under water.
    path = "mclib/preview_draw.cpp"
    reserve = body(path, "void TG_Shape::ReserveCpuDraw")
    assert "if (hud || !renderTGLShapes" in reserve
    assert "cpuDrawFlags(theShape->alphaTestOn, hud, clamped)" in reserve
    draw = body(path, "void TG_Shape::CpuDraw")
    assert "cpuDrawFlags(theShape->alphaTestOn, hud, clamped)" in draw
    assert "if (!compass && forcedZ >= 0.0f)" in draw
    assert re.search(r"\} else if \(hud\) \{", draw)
    assert "else if (compass) {" not in draw


@pytest.mark.parametrize(("strength", "height", "distance", "gain"), [
    (0.0, 0.5, 20.0, 0.0),
    (0.25, 0.5, 20.0, 0.1375),
    (1.0, 1.0, 20.0, 0.0),
    (1.0, 1.1, 20.0, 0.0),
    (1.0, 0.0, 20.0, 0.0),
    (1.0, 0.5, 60.0, 0.0),
], ids=["zero-strength", "fractional-strength", "band-edge", "above-band", "waterline", "horizontal-edge"])
def test_terrain_stranded_froth(strength, height, distance, gain):
    shader = source("shaders/vulkan/terrain_tier1.frag.slang")
    before, block = shader.split("// Stranded froth on the draining film", 1)
    # fbc842dd8 (beach sand layer, owner-accepted look) hoisted the band conditions into an enclosing swash-froth branch;
    # the froth body keeps only the strength test. The band and distance limits are pinned on that enclosing branch.
    outer = re.findall(r"\n\s*if \(([^\n]+)\) \{", before)[-1]
    assert set(outer.split(" && ")) == {
        "TS_shorelineOn == 2", "horizDist < 60.0", "aboveWater > 0.0", "aboveWater < 1.0",
    }
    match = re.search(r"\n\s*if \(([^\n]+)\) \{(.*?)\n                \}", block, re.S)
    assert match is not None
    condition, residual = match.groups()
    assert condition == "uT.shorelineFoamStrength > 0.0"
    final_blend = re.search(
        r"lit = lerp\(lit, float3\(0.82, 0.84, 0.74\) \* lumR, "
        r"clamp\(uT.shorelineFoamStrength \* ([\d.]+) \* residual \* above, 0.0, 1.0\)\);",
        residual,
    )
    assert final_blend is not None
    # Evaluate the pinned branch at unit residual and above-water coverage.
    actual = strength * float(final_blend[1]) if strength > 0 and 0 < height < 1 and distance < 60 else 0
    assert actual == pytest.approx(gain)
