"""#57 (release 0.1.4 hotfix, forward-ported): a sensor, ECM, probe or engine selected in the MechLab never reaches the weapon
stats branch, which indexes the 3-entry rangeColors by getRangeType() (NO_RANGE = 3 for a non-weapon; the hardened STL fast-fails).
Each pin also requires the pre-fix text to FAIL the same pattern (old shapes inlined)."""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
LAB = "code/mechlabscreen.cpp"


def text(rel):
    return (ROOT / rel).read_text(encoding="utf-8", errors="replace")


def body(src, signature):
    start = src.index(signature)
    return src[start:src.index("\n}\n", start)]


SAFE_PANEL = r"else if \( !pCurComponent->isWeapon\(\) \)"
OLD_SAFE_PANEL = "else if ( pCurComponent->getType() == COMPONENT_FORM_ENGINE )"
RANGE_INDEX = r"rangeColors\[([^\]]+)\]"


def test_set_component_sends_every_non_weapon_to_the_safe_panel():
    set_component = body(text(LAB), "void\tMechLabScreen::setComponent(")
    assert re.search(SAFE_PANEL, set_component)
    assert OLD_SAFE_PANEL not in set_component
    assert not re.search(SAFE_PANEL, OLD_SAFE_PANEL)
    # the safe panel comes before the weapon branch that reads the range colour
    assert re.search(SAFE_PANEL, set_component).start() < set_component.index("textObjects[7].setColor( mc2::logistics_ui::rangeTextColor(")


def test_range_colour_index_is_clamped():
    # the table lives behind mc2::logistics_ui::rangeTextColor (tests/unit/test_logistics_ui_ub_guards.cpp calls it);
    # the lab itself must hold no table index of its own
    assert not re.findall(RANGE_INDEX, text(LAB))
    assert "rangeTextColor( pCurComponent->getRangeType()" in text(LAB)
    for index in re.findall(RANGE_INDEX, "x = rangeColors[pCurComponent->getRangeType()]"):
        assert "std::clamp<int>(" not in index
    assert "std::clamp<int>(" not in re.findall(RANGE_INDEX, "rangeColors[pCurComponent->getRangeType()]")[0]


def test_alternate_panel_and_defs_icons_treat_non_weapons_as_non_weapons():
    src = text(LAB)
    assert "const bool isWeapon = ( pCurComponent && pCurComponent->isWeapon() );" in src
    render = body(src, "void MechLabScreen::render(int xOffset, int yOffset)")
    assert "if (pCurComponent->isWeapon())\n\t\t\tmeter(0, 122," in render
