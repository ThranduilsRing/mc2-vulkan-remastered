"""Offline P1 authoring interface for data/missions/<mission>.weather.json and
data/weather/presets/<namespace>/<name>.json. P0 uses the mission's FIT weather.
"""

import argparse
import json
from dataclasses import dataclass
from pathlib import Path

from jsonschema import Draft202012Validator, ValidationError


def validate(document: dict) -> None:
    """Check one mission or preset before it can supply weather to a preview or mission."""
    schema = json.loads(Path(__file__).with_name("weather.schema.json").read_text(encoding="utf-8"))
    try:
        json.dumps(document, allow_nan=False)
        Draft202012Validator(schema).validate(document)
    except ValidationError as exc:
        raise ValueError(exc.message) from exc
    fields = document.get("weather", document.get("overrides", {}))
    layers = fields.get("clouds", [])
    if len({layer["id"] for layer in layers}) != len(layers):
        raise ValueError("duplicate cloud layer id")
    if any(layer["topM"] <= layer["baseM"] for layer in layers):
        raise ValueError("cloud top must exceed base")
    if fields.get("environment") == "airless" and (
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


def evaluate(mission: dict, presets: dict[str, dict], *, tick: int, tick_hz: int,
             east_north_m: tuple[float, float]) -> WeatherSample:
    """Sample a resolved timeline at a map position on the fixed mission clock."""
    raise NotImplementedError("weather-sky: evaluate resolved mission weather")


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
