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


@pytest.mark.xfail(strict=True, raises=NotImplementedError, reason="weather-sky: fixed-tick evaluation")
def test_authored_transition_end_on_game_and_preview_clocks():
    docs = {p["id"]: p for p in [preset(), preset("cold_rain", 12)]}
    for hz in (10, 30):
        def sample(seconds):
            return evaluate(mission(), docs, tick=seconds * hz, tick_hz=hz, east_north_m=(0, 0))
        assert sample(9).rain_mm_h == 0
        assert 0 < sample(12).rain_mm_h < 12
        assert sample(14).rain_mm_h == 12
