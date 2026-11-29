"""Shore banding check: a luminance profile run from open water across a shore onto land changes smoothly.

Concentric light/dark rings around an island show as repeated reversals of the profile. MC2_SHORE_BANDING_PNG names a
capture and MC2_SHORE_BANDING_LINE its profile "x0,y0,x1,y1" (water end first); without them only the detector is tested.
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
    n = max(abs(x1 - x0), abs(y1 - y0))
    lum = [img.getpixel((round(x0 + (x1 - x0) * i / n), round(y0 + (y1 - y0) * i / n))) for i in range(n + 1)]
    assert reversals(lum) <= 1, f"shore profile bands: {reversals(lum)} reversals"
