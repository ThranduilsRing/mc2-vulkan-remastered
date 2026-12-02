"""Offline P1 authoring interface for data/missions/<mission>.weather.json and
data/weather/presets/<namespace>/<name>.json. P0 uses the mission's FIT weather.
"""

import argparse
import json
from dataclasses import dataclass
from functools import cache
from pathlib import Path

from jsonschema import Draft202012Validator, ValidationError


@cache
def _validator():
    schema = json.loads(Path(__file__).with_name("weather.schema.json").read_text(encoding="utf-8"))
    return Draft202012Validator(schema)


def validate(document: dict) -> None:
    """Check one mission or preset before it can supply weather to a preview or mission."""
    try:
        json.dumps(document, allow_nan=False)
        _validator().validate(document)
    except ValidationError as exc:
        raise ValueError(exc.message) from exc
    fields = document.get("weather", document.get("overrides", {}))
    layers = fields.get("clouds", [])
    if len({layer["id"] for layer in layers}) != len(layers):
        raise ValueError("duplicate cloud layer id")
    if any(layer["topM"] <= layer["baseM"] for layer in layers):
        raise ValueError("cloud top must exceed base")
    if "weather" in document and fields.get("environment") == "airless" and (
            layers or any(fields.get(rate, 0) for rate in ("rainMmH", "snowMmH", "hailMmH"))):
        raise ValueError("airless weather cannot carry clouds or precipitation")
    times = [key["atSeconds"] for key in document.get("timeline", [])]
    if any(b <= a for a, b in zip(times, times[1:])):
        raise ValueError("timeline keys must increase")


@dataclass(frozen=True)
class WeatherSample:
    """P1 conditions at one mission tick shared by preview, game and offline proof."""

    rain_mm_h: float
    snow_mm_h: float
    hail_mm_h: float
    wind_east_north_mps: tuple[float, float]
    visibility_m: float
    wetness_mm: float
    snow_water_mm: float
    clouds: dict[str, tuple[float, float, float]]


def _blend(source, target, fraction):
    fields = {}
    for key, value in target.items():
        if key not in ("clouds", "environment", "windLowMps", "windHighMps"):
            fields[key] = source[key] + (value - source[key]) * fraction
    for key in ("windLowMps", "windHighMps"):
        fields[key] = tuple(a + (b - a) * fraction for a, b in zip(source[key], target[key]))
    fields["clouds"] = {}
    for key in source["clouds"].keys() | target["clouds"].keys():
        a = source["clouds"].get(key)
        b = target["clouds"].get(key)
        a = a if a is not None else (*b[:2], 0)
        b = b if b is not None else (*a[:2], 0)
        layer = tuple(x + (y - x) * fraction for x, y in zip(a, b))
        if layer[2] > 0:
            fields["clouds"][key] = layer
    return fields


def _reservoir(value, a, b, seconds):
    """Integrate a linear net rate, clamping at each change of sign."""
    if a * b < 0:
        first = seconds * a / (a - b)
        value = max(0, value + a * first / 7200)
        a, seconds = 0, seconds - first
    return max(0, value + (a + b) * seconds / 7200)


def evaluate(mission: dict, presets: dict[str, dict], *, tick: int, tick_hz: int,
             east_north_m: tuple[float, float]) -> WeatherSample:
    """Sample a resolved timeline at a map position on the fixed mission clock."""
    validate(mission)
    if tick < 0 or tick_hz <= 0:
        raise ValueError("invalid mission clock")

    def resolve(name, overrides):
        preset = presets.get(name)
        if not preset or preset.get("id") != name:
            raise ValueError(f"missing weather preset {name}")
        validate(preset)
        fields = preset["weather"] | overrides
        validate(preset | {"weather": fields})
        fields = {"drainMmH": 1.0, "meltMmH": 0.0, "dustDensity": 0.0,
                  "lightningPerMinute": 0.0} | fields
        fields["clouds"] = {layer["id"]: (layer["baseM"], layer["topM"], layer["coverage"])
                            for layer in fields.get("clouds", [])}
        return fields

    source = target = resolve(mission["preset"], mission.get("overrides", {}))
    keys = [(key, resolve(key["to"], {})) for key in mission.get("timeline", [])]
    now = tick / tick_hz
    start = duration = wetness = snow = 0

    def advance(end):
        nonlocal start, duration, source, wetness, snow
        blended = min(end - start, duration)
        current = _blend(source, target, blended / duration) if duration else target
        for a, b, seconds in ((source, current, blended), (target, target, end - start - blended)):
            wet_rate = lambda f: f["rainMmH"] + f["hailMmH"] - f["drainMmH"]
            snow_rate = lambda f: f["snowMmH"] - f["meltMmH"]
            wetness = _reservoir(wetness, wet_rate(a), wet_rate(b), seconds)
            snow = _reservoir(snow, snow_rate(a), snow_rate(b), seconds)
        source, start = current, end

    for key, next_target in keys:
        if key["atSeconds"] > now:
            break
        advance(key["atSeconds"])
        target, duration = next_target, key["blendSeconds"]
    advance(now)
    return WeatherSample(source["rainMmH"], source["snowMmH"], source["hailMmH"],
                         tuple(source["windLowMps"]), source["visibilityM"], wetness, snow,
                         source["clouds"])


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("document", type=Path)
    args = parser.parse_args(argv)
    try:
        validate(json.loads(args.document.read_text(encoding="utf-8")))
    except (ValueError, OSError) as exc:
        parser.exit(1, f"{args.document}: {exc}\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
