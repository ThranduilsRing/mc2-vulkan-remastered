#!/bin/sh
# Checks the release pipeline seed recorder (tools/record_pipeline_seed.py) and the cut's call (scripts/build_release.sh): the named
# player presets follow GuiRuntime/GraphicsPanelModel.h kPresets, the Steam Deck tier is Medium at 75% render scale with ray-traced
# shadows off, and missions with --options and a pilot-view run reach run_smoke.py with MC2_OPTIONS_OVERRIDE / MC2_INPUT_SCRIPT.
# Offline: the game is never launched (--dry-run).
set -eu
repo=$(cd -- "$(dirname -- "$0")/.." && pwd -P)
if command -v py >/dev/null 2>&1; then runpy() { py -3 "$@"; }
elif command -v python3 >/dev/null 2>&1; then runpy() { python3 "$@"; }
else runpy() { python "$@"; }
fi
fail=0
bad() { echo "FAIL $*"; fail=1; }

out=$(runpy "$repo/tools/record_pipeline_seed.py" --dry-run --install "$repo" --out "$repo/seed.bin" \
    --missions mc2_01:low,mc2_17 --options high,deck --pilot mc2_01:medium 2>&1) \
    || bad "the recorder refused --options/--pilot/--dry-run: $out"
printf '%s\n' "$out" | grep -q '^run: mission=mc2_01 profile=low pilot=no ' || bad "a pinned mission did not plan one low run"
printf '%s\n' "$out" | grep -q '^run: mission=mc2_17 profile=high pilot=no ' || bad "a plain mission did not plan a high run"
printf '%s\n' "$out" | grep -q '^run: mission=mc2_17 profile=deck pilot=no ' || bad "a plain mission did not plan a deck run"
printf '%s\n' "$out" | grep -q '^run: mission=mc2_01 profile=medium pilot=yes ' || bad "the pilot-view run is missing"
printf '%s\n' "$out" | grep -q 'RenderScale=0.75' || bad "the Steam Deck profile does not render at 75%"

badout=$(runpy "$repo/tools/record_pipeline_seed.py" --dry-run --install "$repo" --out "$repo/seed.bin" --options ultra 2>&1) \
    && bad "an unknown option profile was accepted" || true
printf '%s\n' "$badout" | grep -q 'unknown option profile' || bad "an unknown option profile is not refused by name"

grep -q 'record_pipeline_seed\.py.*--options ' "$repo/scripts/build_release.sh" || bad "build_release.sh records the seed without --options profiles"
grep -q 'record_pipeline_seed\.py.*--missions ' "$repo/scripts/build_release.sh" || bad "build_release.sh records the seed without --missions"

runpy - "$repo" <<'PY' || fail=1
import pathlib, re, sys
repo = pathlib.Path(sys.argv[1])
sys.path.insert(0, str(repo / "tools"))
import record_pipeline_seed as rps

text = (repo / "GuiRuntime" / "GraphicsPanelModel.h").read_text(encoding="utf-8")
names = ["ShadowQuality", "BaseQuality", "SpatialAA", "TextureQuality", "ReflectionQuality", "WaterDetail",
         "AtmosphereQuality", "ValleyFog", "ImpactDecals", "RtSunShadows", "GroundAo", "VfxSoftParticles",
         "VfxLitParticles", "PostCAS", "objectShadows", "nonWeaponFx", "highObjectDetail", "RenderScale"]
rows = {}
for m in re.finditer(r"^\s*\{([^{}]+)\},\s*//\s*(Low|Medium|High|Ultra)\b.*$", text, re.M):
    vals = [v.strip() for v in m.group(1).split(",")]
    assert len(vals) == len(names), (m.group(2), vals)
    rows[m.group(2).lower()] = {n: ("1" if v == "true" else "0" if v == "false"
                                    else "%g" % float(v[:-1] if v.endswith("f") else v) if n == "RenderScale" else v)
                                for n, v in zip(names, vals)}
profiles = rps.PRESETS
for name in ("low", "medium", "high"):
    for key in ("ShadowQuality", "BaseQuality", "SpatialAA", "TextureQuality", "ReflectionQuality", "WaterDetail",
                "AtmosphereQuality", "ValleyFog", "ImpactDecals", "RtSunShadows", "GroundAo", "VfxSoftParticles",
                "VfxLitParticles", "PostCAS", "RenderScale"):
        assert profiles[name][key] == rows[name][key], (name, key, profiles[name][key], rows[name][key])
    assert profiles[name]["RtTreeShadows"] == profiles[name]["RtSunShadows"], name
assert profiles["deck"] == dict(profiles["medium"], RenderScale="0.75"), profiles["deck"]
assert profiles["deck"]["RtSunShadows"] == "0" and profiles["deck"]["RtTreeShadows"] == "0"

script = repo / "pilot.script"
env = rps.run_env({"PATH": "x", "MC2_OPTIONS_OVERRIDE": "stale", "MC2_INPUT_SCRIPT": "old"}, "deck", None)
assert env["MC2_OPTIONS_OVERRIDE"] == rps.option_override("deck") and "MC2_INPUT_SCRIPT" not in env
env = rps.run_env({"MC2_OPTIONS_OVERRIDE": "stale"}, None, script)
assert "MC2_OPTIONS_OVERRIDE" not in env and env["MC2_INPUT_SCRIPT"] == str(script)
assert "F8" in rps.PILOT_SCRIPT
try:
    rps.option_override("no-such-profile")
except ValueError:
    pass
else:
    raise AssertionError("an unknown option profile was accepted")
PY

exit $fail
