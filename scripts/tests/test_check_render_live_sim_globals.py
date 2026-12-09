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
