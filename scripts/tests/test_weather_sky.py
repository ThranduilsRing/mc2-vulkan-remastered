import json
from pathlib import Path

import pytest

from tools.weather_sky.weather import evaluate, validate


def preset(name="clear", rate=0):
    return {"schemaVersion": 1, "id": f"carver/{name}", "weather": {
        "environment": "atmosphere", "temperatureC": 4, "visibilityM": 4800,
        "windLowMps": [3, -2], "windHighMps": [1, 2], "rainMmH": rate,
        "snowMmH": 0, "hailMmH": 0}}


def mission():
    return {"schemaVersion": 1, "preset": "carver/clear", "seed": 1010, "timeline": [
        {"atSeconds": 10, "to": "carver/cold_rain", "blendSeconds": 4}]}


def test_explicit_clear_and_mission_override():
    validate(preset())
    validate({**mission(), "overrides": {"windLowMps": [-2, 4]}, "rules": {"profile": "stock"}})
    with pytest.raises(ValueError):
        validate({})


@pytest.mark.parametrize("changes", [
    {"windLowMps": [3]}, {"visibilityM": float("nan")}, {"rainMmH": -1},
    {"environment": "airless", "hailMmH": 2},
    {"clouds": [{"id": "low", "baseM": 20, "topM": 10, "coverage": 0.8}]},
])
def test_invalid_preset(changes):
    doc = preset()
    doc["weather"].update(changes)
    with pytest.raises(ValueError):
        validate(doc)


def test_timeline_order_and_preset_identity():
    doc = mission()
    doc["timeline"] *= 2
    with pytest.raises(ValueError, match="increase"):
        validate(doc)
    with pytest.raises(ValueError):
        validate({**mission(), "preset": "../clear"})


def test_authored_transition_end_on_game_and_preview_clocks():
    docs = {p["id"]: p for p in [preset(), preset("cold_rain", 12)]}
    for hz in (10, 30):
        def sample(seconds):
            return evaluate(mission(), docs, tick=seconds * hz, tick_hz=hz, east_north_m=(0, 0))
        assert sample(9).rain_mm_h == 0
        assert 0 < sample(12).rain_mm_h < 12
        assert sample(14).rain_mm_h == 12


def test_fixture_pause_fast_forward_and_reload():
    root = Path(__file__).resolve().parents[2] / "tests/fixtures/mods/weather-sky/data"
    doc = json.loads((root / "missions/mc2_01.weather.json").read_text())
    presets = {p["id"]: p for path in (root / "weather/presets").glob("*/*.json")
               if (p := json.loads(path.read_text()))}

    def sample(tick, hz=30):
        return evaluate(doc, presets, tick=tick, tick_hz=hz, east_north_m=(0, 0))

    assert sample(0).rain_mm_h == 0
    assert sample(120).rain_mm_h == 50
    assert sample(120).clouds["low"] == (130, 500, pytest.approx(0.45))
    saved_tick = json.loads(json.dumps({"tick": 600}))["tick"]
    assert sample(saved_tick) == sample(600) == sample(200, hz=10)
    assert sample(660).rain_mm_h == 0
    assert 0 < sample(900).wetness_mm < sample(660).wetness_mm


def test_interrupted_transition_and_resolve_future_targets():
    doc = mission()
    doc["timeline"].append({"atSeconds": 12, "to": "carver/clear", "blendSeconds": 2})
    presets = {p["id"]: p for p in (preset(), preset("cold_rain", 12))}

    def sample(seconds):
        return evaluate(doc, presets, tick=seconds * 30, tick_hz=30, east_north_m=(0, 0))

    assert [sample(s).rain_mm_h for s in (11, 12, 13, 14)] == [3, 6, 3, 0]
    doc["timeline"][-1]["to"] = "carver/unknown"
    with pytest.raises(ValueError, match="unknown"):
        sample(0)
    doc["timeline"].clear()
    doc["overrides"] = {"environment": "airless", "rainMmH": 4}
    with pytest.raises(ValueError, match="airless"):
        sample(0)
