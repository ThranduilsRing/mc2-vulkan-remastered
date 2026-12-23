"""No wave may take its phase from the distance to the shore or from the depth (owner 11-27, 11-29, 12-21, 12-22: lines parallel to every shore,
rings round every deep spot). Reads the shader source, needs no capture and is never skipped.

A small taint walk, function by function: the shore distance and the depths are "shore" values, and so is everything computed from one. A
periodic function (sin, cos, frac, noise, a texture read, or one of the wave functions) with a shore value in its argument draws a contour
line, so it fails. A monotone ramp (smoothstep, exp) of a shore value is a weight, not a phase, and is allowed. The old looks keep their known
lines, named one by one in OLD_LOOKS: a new line fails, and so does a listed line that is gone, so the list can only shrink.

Not seen here: the arrival of the surf that RenderCore/surf_shore.h bakes from a blurred coast (ssShore reads it from a buffer; look approved by
the owner 12-23). tests/unit/test_shore_surf.cpp "ShoreFoam/coast" checks that no crest repeats the shoreline.
"""
import re
from pathlib import Path

SHADERS = Path(__file__).resolve().parents[2] / "shaders" / "vulkan"
WATER, SURF, ATOLL = SHADERS / "water_geom.frag.slang", SHADERS / "include" / "shore_surf.slang", SHADERS / "include" / "water_atoll.slang"
SWELL = SHADERS / "include" / "water_atoll_swell.slang"
SEEDS = {"shoreDistance", "shoreDepth", "fieldThick", "tintThick", "softnessThick", "WaterThickness", "waterSoftDepth", "waterColourDepth"}
PERIODIC = re.compile(r"\b(sin|cos|tan|frac|fmod|vnoise|gs_noise2|gs_hash|Sample|SampleLevel|SampleGrad|ssWave|ssRunTop|gsSwellSlope|gsSwellPhase|"
                      r"gsElevation|waterWaveSlope|waterRippleSlope|waterWindWaves|atSwell|atGust|atSoft|atNoise|atSky|atPlace)\s*\(")
WEIGHT = re.compile(r"\b(smoothstep|step|exp|ddx|ddy|fwidth|ssBreak|sampleH|waterCachedHeight|waterFineHeight|waterRawCenter)\s*\(")
# The sums the waves are added to. A shore phase is reported at the wave that has it, not again at every later use of the sum.
SUMS = {"waveSlope", "waveVar", "waveN", "waveNormal", "col", "foamMix", "shoreCrest"}
OLD_LOOKS = {
    # look 1, the crest train: the lines the owner sees today. It goes when the new look becomes the default.
    "cos(cph)", "sin(cph)",
    # shoreline look 0 (off by default)
    "sin(shoreDistance * 0.18 + time * 1.8 + coastPhase)",
}


def strip_comments(text):
    return re.sub(r"//[^\n]*|/\*.*?\*/", "", text, flags=re.S)


def closing(text, start, pair):
    depth = 0
    for i in range(start, len(text)):
        depth += {pair[0]: 1, pair[1]: -1}.get(text[i], 0)
        if depth == 0:
            return i
    return len(text)


def functions(text):
    pos, head = 0, re.compile(r"^[ \t]*(?:static\s+)?\w+\s+\w+\s*\([^;{}]*\)\s*(?::\s*\w+\s*)?\{", re.M)
    while m := head.search(text, pos):
        pos = closing(text, m.end() - 1, "{}")
        yield text[m.end():pos]


def names(expr):
    while m := WEIGHT.search(expr):
        expr = expr[:m.start()] + "1.0" + expr[closing(expr, m.end() - 1, "()") + 1:]
    return set(re.findall(r"(?<![\w.])[A-Za-z_]\w*", expr))


def shore_phases(body):
    shore = set(SEEDS)
    assigns = re.findall(r"\b([A-Za-z_]\w*)(?:\.\w+)?\s*[-+*/]?=(?!=)\s*([^;]+);", body)
    while grew := {t for t, value in assigns if t not in shore | SUMS and names(value) & shore}:
        shore |= grew
    calls = [(m.group(1), body[m.end():closing(body, m.end() - 1, "()")]) for m in PERIODIC.finditer(body)]
    return {f"{fn}({' '.join(arg.split())})" for fn, arg in calls if names(arg) & shore}


def scan(text):
    return set().union(*(shore_phases(body) for body in functions(strip_comments(text))))


def test_no_new_wave_takes_its_phase_from_shore_distance_or_depth():
    found = set().union(*(scan(f.read_text(encoding="utf-8")) for f in (WATER, SURF, ATOLL, SWELL)))
    new, gone = found - OLD_LOOKS, OLD_LOOKS - found
    assert not new, "a wave phase from shore distance or depth draws lines parallel to the shore:\n  " + "\n  ".join(sorted(new))
    assert not gone, "these old lines are gone: delete them from OLD_LOOKS too:\n  " + "\n  ".join(sorted(gone))


def test_the_check_sees_direct_and_indirect_shore_phases():
    def bad(code):
        return scan("void f() {" + code + "}")
    assert bad("float a = sin(shoreDistance * 0.2 + time);")
    assert bad("float bend = 0.1 * shoreDepth; float ph = dot(p, k) + bend; float c = cos(ph);")
    assert bad("float2 at = wp; at += dir * (shoreDistance * 0.3); float n = gs_noise2(at / 60.0);")
    assert bad("SurfWave w = ssWave(wp, toShore, shoreDistance, coast, time);")
    assert bad("float s = frac(tintThick / 6.0);")
    assert not bad("float w = smoothstep(8.0, 40.0, shoreDistance); float c = w * sin(dot(p, k) - time);")
    assert not bad("float dark = exp(-0.05 * shoreDepth); col *= dark;")


def test_the_shared_beach_wave_takes_no_shore_distance():
    surf = strip_comments(SURF.read_text(encoding="utf-8"))
    m = re.search(r"SurfWave ssWave\(([^)]*)\)", surf)
    assert m and re.sub(r"\s", "", m.group(1)) == "float2wp,float2toShore,floatcoast,floattime"
