"""Game Rules AI row: exactly three boxes (Stock, Magic, TechBrain level drop-down) plus the 4 level entries."""
import re
from pathlib import Path

FIT = Path(__file__).resolve().parents[2] / "data/defs/ui/packages/default/game/mcl_gamerules.fit"


def test_ai_row_has_three_boxes_and_no_level_box():
    keys = re.findall(r'key = "game\.mcl_gamerules\.button\.(ai_\w+)"', FIT.read_text(encoding="utf8"))
    assert keys == ["ai_stock", "ai_magic", "ai_tech", "ai_opt0", "ai_opt1", "ai_opt2", "ai_opt3"]


def test_ai_boxes_sit_side_by_side_on_one_row():
    text = FIT.read_text(encoding="utf8")
    rects = {k: tuple(map(int, r.split(","))) for k, r in re.findall(r'button\.(ai_(?:stock|magic|tech))"[^}]*?\n    rect = "([^"]+)"', text, re.S) and
             [(m[0], m[1]) for m in re.findall(r'button\.(ai_(?:stock|magic|tech))"[^}]*?\n    rect = "([^"]+)"', text, re.S)]}
    xs = [rects[k] for k in ("ai_stock", "ai_magic", "ai_tech")]
    assert len({r[1] for r in xs}) == 1
    assert xs[0][0] + xs[0][2] <= xs[1][0] and xs[1][0] + xs[1][2] <= xs[2][0]


def test_mod_rows_have_descriptions():
    source = (Path(__file__).resolve().parents[2] / "code/gamerulesdialog.cpp").read_text(encoding="utf8")
    builtins = source.split("constexpr ModText builtins[] = {", 1)[1].split("};", 1)[0]
    rows = re.findall(r'\{"([^"]+)", "([^"]+)", "([^"]+)"\}', builtins)
    assert len(rows) == 7
    assert all(description.strip() for _, _, description in rows)
    # Every catalogue row has a fallback, including mods without manifest prose.
    assert 'return "Adds gameplay content for this campaign.";' in source


def test_mods_column_ai_boxes_cannot_edit_rules():
    """A hidden button still hit-tests: the mods column's AI boxes overlay its mod rows, so they are disabled and their ids never forwarded."""
    source = (Path(__file__).resolve().parents[2] / "code/gamerulesdialog.cpp").read_text(encoding="utf8")
    assert "d->modsPanel.setDefsElementDisabled( aiKey( k ), true )" in source
    handler = source.split("int GameRulesDialog::ModsPanel::handleMessage", 1)[1].split("void GameRulesDialog::refreshMods", 1)[0]
    assert "who >= kAiStock && who < kAiOption + mc2::rules::kTechBrainLevels) return 0" in handler
    assert handler.index("kAiStock") < handler.index("owner->handleMessage(0, who)")
