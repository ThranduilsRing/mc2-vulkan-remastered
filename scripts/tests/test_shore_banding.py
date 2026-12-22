"""Shore banding check: a luminance profile run from open water across a shore onto land changes smoothly.

Concentric light/dark rings around an island show as repeated reversals of the profile. MC2_SHORE_BANDING_PNG names a
capture and MC2_SHORE_BANDING_LINE its profile "x0,y0,x1,y1" (water end first); without them only the detector is tested.
MC2_SHORE_BANDING_WIDTH averages each point over that many pixels along the shore: ripples cancel, lines parallel to the shore stay.
"""
import os

import pytest


def reversals(lum, prominence=12.0, smooth=3):
    """Direction changes of the box-smoothed profile whose swing exceeds `prominence` (0-255 luminance)."""
    s = [sum(lum[max(0, i - smooth):i + smooth + 1]) / len(lum[max(0, i - smooth):i + smooth + 1]) for i in range(len(lum))]
    ext, direction, turns = s[0], 0, 0
    for v in s[1:]:
        if direction == 0:
            if abs(v - ext) > prominence:
                direction, ext = (1 if v > ext else -1), v
        elif (v - ext) * direction > 0:
            ext = v
        elif abs(v - ext) > prominence:
            turns, direction, ext = turns + 1, -direction, v
    return turns


def profile(img, x0, y0, x1, y1, width=0):
    """Mean luminance along the line, `width` pixels wide. The whole strip must lie in the picture: border pixels are never repeated, or a
    profile that misses the shore would read as smooth and pass."""
    n = max(abs(x1 - x0), abs(y1 - y0))
    if n < 8 or width < 0:
        raise ValueError(f"profile ({x0},{y0})-({x1},{y1}) width {width} is too short to show a band, or its width is negative")
    length = ((x1 - x0) ** 2 + (y1 - y0) ** 2) ** 0.5
    ax, ay = -(y1 - y0) / length, (x1 - x0) / length   # along the shore
    # The strip is convex: it lies in the picture when both ends of its middle line and of its two borders do. Not the sampled offsets: they
    # need not reach the middle or the borders.
    for cx, cy in ((x0, y0), (x1, y1)):
        for k in (0.0, -width / 2, width / 2):
            px, py = cx + ax * k, cy + ay * k
            if not (0 <= px <= img.width - 1 and 0 <= py <= img.height - 1):
                raise ValueError(f"profile ({x0},{y0})-({x1},{y1}) width {width} leaves the {img.width}x{img.height} picture at ({px},{py})")
    offsets = range(-(width // 2), width // 2 + 1, 3)
    lum = []
    for i in range(n + 1):
        cx, cy = x0 + (x1 - x0) * i / n, y0 + (y1 - y0) * i / n
        v = [img.getpixel((round(cx + ax * k), round(cy + ay * k))) for k in offsets]
        lum.append(sum(v) / len(v))
    return lum


def test_a_profile_outside_the_picture_is_refused():
    from PIL import Image
    img = Image.new("L", (90, 90))
    img.putdata([80 + 40 * (x // 12 % 2) for _ in range(90) for x in range(90)])
    assert reversals(profile(img, 5, 45, 85, 45), 5.0) >= 3
    bad = [(100, 45, 180, 45, 0), (5, 45, 95, 45, 0), (-1, 45, 85, 45, 0), (45, 5, 45, 90, 0),   # outside, or one end outside
           (5, 10, 85, 10, 48),                                                                  # the line is inside, its strip is not
           (45, 45, 45, 45, 0), (45, 45, 48, 45, 0), (5, 45, 85, 45, -4)]                        # a point, too short, no width
    # One pixel outside on each side, at every width: the sampled offsets of widths 2 to 5 miss the middle line or a border.
    for width in range(0, 9):
        half = (width + 1) // 2
        bad += [(5, 90, 85, 90, width), (5, -1, 85, -1, width), (90, 5, 90, 85, width), (-1, 5, -1, 85, width)]
        if width:
            bad += [(5, 90 - half, 85, 90 - half, width), (5, half - 1, 85, half - 1, width), (85, 90 - half, 5, 90 - half, width),
                    (90 - half, 5, 90 - half, 85, width), (half - 1, 5, half - 1, 85, width)]
        assert len(profile(img, 5, 89 - half, 85, 89 - half, width)) == 81 and len(profile(img, half, 5, half, 85, width)) == 81   # just inside
    for x0, y0, x1, y1, width in bad:
        with pytest.raises(ValueError):
            profile(img, x0, y0, x1, y1, width)


def test_a_wide_profile_keeps_shore_lines_and_drops_ripples():
    from PIL import Image
    ripples, rings = Image.new("L", (90, 90)), Image.new("L", (90, 90))
    ripples.putdata([80 + 40 * ((x * 7 + y * 5) % 11 < 5) for y in range(90) for x in range(90)])
    rings.putdata([80 + 40 * (y // 12 % 2) for y in range(90) for x in range(90)])   # shore at the bottom, lines parallel to it
    assert reversals(profile(ripples, 45, 5, 45, 85, 48), 5.0) <= 1
    assert reversals(profile(rings, 45, 5, 45, 85, 48), 5.0) >= 3


def test_detector_separates_rings_from_a_smooth_shore():
    smooth_shore = [40 + i for i in range(120)] + [160 - i // 2 for i in range(80)]  # water -> sand -> land
    rings = smooth_shore[:100] + [90] * 20 + [150] * 20 + [80] * 30
    assert reversals(smooth_shore) <= 1
    assert reversals(rings) >= 3


@pytest.mark.skipif(not os.environ.get("MC2_SHORE_BANDING_PNG"), reason="no capture named")
def test_capture_shore_profile_has_no_bands():
    from PIL import Image
    img = Image.open(os.environ["MC2_SHORE_BANDING_PNG"]).convert("L")
    x0, y0, x1, y1 = (int(v) for v in os.environ["MC2_SHORE_BANDING_LINE"].split(","))
    lum = profile(img, x0, y0, x1, y1, int(os.environ.get("MC2_SHORE_BANDING_WIDTH", "0")))
    prominence = float(os.environ.get("MC2_SHORE_BANDING_PROMINENCE", "12"))   # WATER-MOTION-S1 proof runs it at 5
    limit = int(os.environ.get("MC2_SHORE_BANDING_MAX", "1"))
    assert reversals(lum, prominence) <= limit, f"shore profile bands: {reversals(lum, prominence)} reversals at prominence {prominence}"


def test_swell_values_3_4_take_no_phase_from_shore_distance():
    """MC2_WATER_SHORE_VARIETY 3/4: the crest train (phase from shoreDistance) stays value-1 only; the surf front reads the swell phase."""
    import re
    src = open(os.path.join(os.path.dirname(__file__), "..", "..", "shaders", "vulkan", "water_geom.frag.slang"), encoding="utf-8").read()
    assert re.search(r"if \(wv == 1 && kLowWater == 0 && shorelineLook == 1 && debugMode != 3 && coastWeight > 0\.0", src), "crest train must stay value 1 only"
    m = re.search(r"if \(wv >= 3 && shorelineLook == 1 && coastNight < 0\.5\) \{(.*?)\} else if \(wv != 0", src, re.S)
    assert m, "wv >= 3 surf block not found"
    assert "frac(surf.x / 6.2831853)" in m.group(1), "the surf front must come from the swell phase"
    assert not re.search(r"(sin|cos)\([^;]*shoreDistance", m.group(1)), "no wave phase may depend on shoreDistance"
