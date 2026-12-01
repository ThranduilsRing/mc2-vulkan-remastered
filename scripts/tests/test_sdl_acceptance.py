import importlib.util
import json
from pathlib import Path


spec = importlib.util.spec_from_file_location("sdl_acceptance", Path(__file__).resolve().parents[2] / "tools/sdl_acceptance.py")
acceptance = importlib.util.module_from_spec(spec)
spec.loader.exec_module(acceptance)


def test_powershell_utf16_audio_log_is_observed(tmp_path, monkeypatch):
    audio = tmp_path / "audio.log"
    audio.write_text("AudioBackend PCM: test cases: 27 | 27 passed | 0 failed", encoding="utf-16")
    inputs = tmp_path / "input.log"
    inputs.write_text("", encoding="utf-8")
    result = tmp_path / "result.json"
    monkeypatch.setattr("sys.argv", ["sdl_acceptance", "check", "--input-log", str(inputs),
                                   "--audio-log", str(audio), "--out", str(result)])
    assert acceptance.main() == 1  # Unobserved input/video rows remain incomplete.
    assert json.loads(result.read_text())["rows"]["sfx-music"] == "PASS"


def test_missing_observations_never_pass():
    rows = acceptance.grade("")["rows"]
    assert set(rows.values()) == {"NOT RUN"}


def test_repeated_pass_cannot_hide_failure():
    result = acceptance.grade("[INPUT_SCRIPT v1] frame=1 cmd=mark SDL_ACCEPT key-held PASS\n[INPUT_SCRIPT v1] frame=2 cmd=mark SDL_ACCEPT key-held FAIL\n[INPUT_SCRIPT v1] frame=3 cmd=mark SDL_ACCEPT key-held PASS\n")
    assert result["rows"]["key-held"] == "FAIL"
    assert result["rows"]["text-input"] == "NOT RUN"


def test_hidden_window_does_not_prove_game_presentation_recovery():
    rows = acceptance.grade("[INPUT_SCRIPT v1] frame=1 cmd=mark SDL_ACCEPT window-hidden-resize PASS\n")["rows"]
    assert rows["window-hidden-resize"] == "PASS"
    assert rows["window-resize"] == "NOT RUN"
    assert rows["fullscreen-toggle"] == "NOT RUN"


def test_empty_or_failed_audio_is_not_accepted():
    assert acceptance.grade("", "AudioBackend PCM: test cases: 0 | 0 passed | 0 failed")["rows"]["sfx-music"] == "FAIL"
    assert acceptance.grade("", "AudioBackend PCM: test cases: 12 | 11 passed | 1 failed")["rows"]["sfx-music"] == "FAIL"
    assert acceptance.grade("", "test cases: 12 | 12 passed | 0 failed")["rows"]["sfx-music"] == "NOT RUN"


def test_sync_requires_progress_and_bounded_offset():
    trace = "audio=1\n[AUDIO_START] channel=video-pcm\nsync: video_pts=0.000 audio_pts=0.000 offset_ms=0.000\n"
    assert acceptance.grade("", video_log=trace)["rows"]["cinematic-av-sync"] == "NOT RUN"
    trace += "sync: video_pts=2.000 audio_pts=1.800 offset_ms=200.000\n"
    assert acceptance.grade("", video_log=trace)["rows"]["cinematic-av-sync"] == "FAIL"
    assert acceptance.grade("", video_log=trace)["rows"]["comm-av-sync"] == "NOT RUN"


def test_silent_wall_clock_cannot_prove_audio_sync():
    trace = "sync: video_pts=0.000 audio_pts=0.000 offset_ms=0.000\nsync: video_pts=2.000 audio_pts=2.000 offset_ms=0.000\n"
    assert acceptance.grade("", video_log=trace)["rows"]["cinematic-av-sync"] == "NOT RUN"
    trace = "audio=1\n[AUDIO_START] channel=video-pcm\n" + trace
    assert acceptance.grade("", comm_log=trace)["rows"]["comm-av-sync"] == "PASS"
    assert acceptance.grade("", comm_log=trace + "master clock fallback")["rows"]["comm-av-sync"] == "FAIL"
