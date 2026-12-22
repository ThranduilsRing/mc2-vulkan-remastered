"""tools/toy_scene/measure.py plays a game run only as long as its number needs (launch queue slice 3). A fake run_smoke writes the engine's log lines."""
import importlib.util
import json
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]


def load():
    spec = importlib.util.spec_from_file_location("measure_length", ROOT / "tools/toy_scene/measure.py")
    m = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(m)
    return m


def engine_log(seconds, fps, bake_frames=430, park=100):
    """What the engine logs at a steady `fps`: a heartbeat a second, a window every 120 frames (8 ms, 27 ms until the sun is baked), a cut-off last one."""
    out, frame = ["[CAMERA_PARK v1] frame=%d pos=0,0" % park, "[HEARTBEAT] frames=9 elapsed_ms=700 fps=9.0",
                  "[TIMING v1] event=mission_ready elapsed_ms=17393.0"], park
    window = "[VK_GPU_PASSES v1] frame={} n={} span_ms={:.3f} sum_ms=1.0 dropped=0 overflow=0 pose=- | VKIsl.Terrain.Patches={:.3f}(x1.0)"
    for _ in range(seconds):
        for _ in range(fps):
            frame += 1
            slow = frame <= park + bake_frames
            if frame == park + bake_frames:
                out.append("[RT_TERRAIN_SUN v1] bake_complete chunks=25 frames=426")
            if frame % 120 == 0:
                ms = 27.0 if slow else 13.0 if frame - 120 < park + bake_frames else 8.0 + frame / 1e6
                out.append(window.format(frame, 120, ms, ms))
        out.append(f"[HEARTBEAT] frames={fps} elapsed_ms=1000 fps={fps}.0")
    return "\n".join([*out, window.format(frame, 14, 99.0, 99.0)]) + "\n"


@pytest.fixture
def rig(tmp_path, monkeypatch):
    """run(fps, ...) -> (result, [seconds of every launch]) through the real run_game."""
    def run(fps, m=None, **over):
        m = m or load()
        played, env_seen = [], {}

        def smoke(cmd, env=None, **_):
            played.append(int(cmd[cmd.index("--duration") + 1]))
            env_seen.update(env)
            (Path(env["MC2_SMOKE_ARTIFACT_ROOT"]) / "mc2_01.log").write_text(engine_log(played[-1], fps), encoding="utf-8")
            return type("R", (), {"returncode": 0, "stdout": "", "stderr": ""})()
        monkeypatch.setattr(m.subprocess, "run", smoke)
        monkeypatch.setattr(m, "variant_dir", lambda *a, **k: (None, {}, []))
        monkeypatch.delenv("MC2_GAME_CLASS", raising=False)
        a = type("A", (), dict(dict(install=str(tmp_path), mission="mc2_01", duration=30, gpu="xtx", timeout=5, skip_windows=3, settle=200, windows=7,
                                    park_frame=60, res=(64, 64), patch=None), **over))()
        return m.run_game(a, "inland_low", ["base"], tmp_path, "t"), played, env_seen
    return run


def test_the_length_formula():
    need = load().seconds_needed
    at = [4.0 + i for i in range(30)]
    assert need(at, 30, 30, 14) == 20                    # the 14th window came after 17 s: 17 x 1.15
    assert need([t / 4 for t in at], 30, 30, 14) == 10   # never under 10 s
    assert need(at[:14] + [], 30, 15, 14) == 15          # never over the full length
    assert need(at[:10], 10, 30, 14) == 17               # a short run without 14 windows: scaled up
    assert need([], 10, 30, 14) == 30


def test_only_settled_full_windows_count():
    m = load()
    got = m.settled_windows(engine_log(10, 200), 3, 300)
    spans = [m.parse_log(line, 0)["Frame.span"][0] for _, line in got]
    assert all(8.0 <= v < 8.1 for v in spans) and len(spans) == 12     # not the 27 ms and 13 ms windows of the sun bake, not the cut-off 99 ms one
    assert [t for t, _ in got] == sorted(t for t, _ in got) and got[0][0] == 4.0   # frame 720 is 3.1 s after mission_ready: there by 4 s


def test_the_first_run_is_long_and_the_next_ones_are_short_and_count_the_same_windows(rig):
    first, played, env = rig(200)
    assert played == [30] and env["MC2_GAME_CLASS"] == "timing"
    second, played, _ = rig(200)                                       # a new process: the length is kept in the scratch folder
    assert 10 <= played[0] < 20
    assert first["length"] == {"played_s": 30, "windows": 45, "used": 14} and second["length"]["played_s"] == played[0]
    assert second["length"]["used"] == 14 and second["groups"] == first["groups"]


def test_too_few_windows_are_played_again_at_the_full_length(rig, capsys):
    rig(400)
    res, played, _ = rig(100)                                          # the other arm is four times slower
    assert played == [10, 30] and res["length"]["too_short_s"] == 10 and res["length"]["used"] == 14
    assert "again at 30 s" in capsys.readouterr().out
    assert rig(100)[1] == [26]                                         # and the pose is known to need more now


def test_fixed_length_is_the_old_run(rig):
    rig(200)
    res, played, _ = rig(200, fixed_length=True)
    assert played == [30] and res["length"] == {"played_s": 30, "windows": 45, "used": 45}


@pytest.mark.parametrize("text", ["{", "[1]", '{"mc2_01 64x64 xtx inland_low": [["x", 1]]}', '{"mc2_01 64x64 xtx inland_low": [[1000, 10]]}'])
def test_a_damaged_or_old_length_file_means_the_full_length(rig, tmp_path, text):
    (tmp_path / "run-length.json").write_text(text, encoding="utf-8")
    assert rig(200)[1] == [30]
    assert json.loads((tmp_path / "run-length.json").read_text(encoding="utf-8"))


def test_an_exe_of_another_commit_names_it(rig):
    assert rig(200, ref_commit="abc")[0]["cmd"].endswith("--ref-commit abc")
