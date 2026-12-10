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


def _tree(tmp_path, hud_body):
    """A synthetic tree with every listed file present: whole files clean, pilot_drive.cpp holding drawHud."""
    for rel in chk.WHOLE_FILES:
        f = tmp_path / rel
        f.parent.mkdir(parents=True, exist_ok=True)
        f.write_text("void f() {}\n")
    f = tmp_path / "code/pilot_drive.cpp"
    f.parent.mkdir(parents=True, exist_ok=True)
    f.write_text("void other() { scenarioTime; }\nvoid drawHud(int x) {\n" + hud_body + "\n}\n"
                 + "".join(f"void {n}() {{}}\n" for n in ("sampleFrameInput", "updateCamera", "validateSessionPresentation", "validateSessionAt")))
    return tmp_path


def test_synthetic_tree_reports_a_live_read_in_drawhud_with_file_line_and_variable(tmp_path):
    fails = chk.scan(_tree(tmp_path, "    float a = scenarioTime;"))
    assert len(fails) == 1 and fails[0].startswith("code/pilot_drive.cpp:3:") and "scenarioTime" in fails[0]   # `other()` is not draw side
    assert chk.scan(_tree(tmp_path, "    float a = render_view::clock().scenarioTime;")) == []


def test_synthetic_whole_file_read_is_reported(tmp_path):
    root = _tree(tmp_path, "")
    (root / chk.WHOLE_FILES[0]).write_text("void f() {\n  if (turn > 1) return;\n}\n")
    fails = chk.scan(root)
    assert len(fails) == 1 and fails[0].startswith(chk.WHOLE_FILES[0] + ":2:") and "turn" in fails[0]


def test_a_listed_file_that_is_missing_or_lost_its_function_fails_instead_of_passing_vacuously(tmp_path):
    root = _tree(tmp_path, "")
    (root / chk.WHOLE_FILES[1]).unlink()
    assert any(chk.WHOLE_FILES[1] in f and "missing" in f for f in chk.scan(root))
    (root / "code/pilot_drive.cpp").write_text("void renamedHud() { scenarioTime; }\n")
    assert any("no function body matches" in f for f in chk.scan(root))
