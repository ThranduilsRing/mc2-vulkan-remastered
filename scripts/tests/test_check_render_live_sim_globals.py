"""tsan-overlap-1 census misses: the draw side never reads the live `turn` / `scenarioTime` globals."""
import importlib.util
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("check_render_live", ROOT / "scripts" / "check-render-live-sim-globals.py")
chk = importlib.util.module_from_spec(spec)
spec.loader.exec_module(chk)


def found(src):
    return [v for _, v in chk.hits(chk.strip(src))]


def test_tree_is_clean():
    assert chk.scan(ROOT) == []


def test_live_reads_are_found_members_and_comments_are_not():
    assert found("if (turn < 2) return; f(::scenarioTime);") == ["turn", "scenarioTime"]
    assert found("a.turn; p->scenarioTime; render_view::clock().turn; // turn\nlog(\"turn\"); X::turn;") == []


def test_char_literals_and_raw_strings_do_not_confuse_the_scanner():
    # A '{' or '}' literal used to move function_bodies()'s brace count; a quoted word must stay blanked.
    src = "void f() { char o = '{'; char c = '}'; char q = '\''; auto r = R\"(turn { scenarioTime)\"; use(turn); }"
    assert found(src) == ["turn"]
    bodies = list(chk.function_bodies(chk.strip(src), r"\bf\s*\("))
    assert len(bodies) == 1 and bodies[0][1].rstrip().endswith("}") and bodies[0][1].count("{") == 1


def test_pilot_presentation_entry_points_are_scanned_and_the_known_list_is_empty():
    names = " ".join(rx for _, rx in chk.FUNCTIONS)
    for fn in ("drawHud", "sampleFrameInput", "updateCamera", "validateSessionPresentation", "validateSessionAt"):
        assert fn in names
    assert not chk.KNOWN
