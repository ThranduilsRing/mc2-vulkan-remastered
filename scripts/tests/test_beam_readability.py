import importlib.util
import json
from pathlib import Path

import numpy as np
from PIL import Image


SCRIPT = Path(__file__).resolve().parents[2] / 'tools' / 'toy_scene' / 'beam_readability.py'
SPEC = importlib.util.spec_from_file_location('beam_readability', SCRIPT)
beam_readability = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(beam_readability)

SIGMA_PER_FWHM = 1.0 / 2.3548


def _segment_distance(xs, ys, a, b):
    ax, ay = a
    bx, by = b
    dx, dy = bx - ax, by - ay
    t = np.clip(((xs - ax) * dx + (ys - ay) * dy) / (dx * dx + dy * dy), 0.0, 1.0)
    return np.hypot(xs - (ax + t * dx), ys - (ay + t * dy))


def _scene(tmp_path, beams, size=(480, 320), background=20):
    """beams: [(muzzle, hit, beam_fwhm, beam_amp, flash_fwhm, flash_amp)] -> (fire.png, bg.png). Gaussian beam + gaussian hit flash."""
    w, h = size
    ys, xs = np.mgrid[0:h, 0:w].astype(np.float64)
    bg = np.full((h, w), float(background))
    fire = bg.copy()
    for muzzle, hit, beam_fwhm, beam_amp, flash_fwhm, flash_amp in beams:
        d = _segment_distance(xs, ys, muzzle, hit)
        fire += beam_amp * np.exp(-d * d / (2 * (beam_fwhm * SIGMA_PER_FWHM) ** 2))
        r = np.hypot(xs - hit[0], ys - hit[1])
        fire += flash_amp * np.exp(-r * r / (2 * (flash_fwhm * SIGMA_PER_FWHM) ** 2))
    paths = []
    for name, img in (('fire.png', fire), ('bg.png', bg)):
        rgb = np.repeat(np.clip(np.rint(img), 0, 255).astype(np.uint8)[..., None], 3, axis=2)
        Image.fromarray(rgb).save(tmp_path / name)
        paths.append(str(tmp_path / name))
    return paths


def test_beam_width_flash_and_hierarchy_are_measured(tmp_path):
    fire, bg = _scene(tmp_path, [((40, 260), (400, 90), 3.0, 90.0, 30.0, 140.0)])
    result = beam_readability.measure(fire, [bg])
    assert result['size'] == [480, 320]
    assert len(result['beams']) == 1
    beam = result['beams'][0]
    assert abs(beam['beam_px'] - 3.0) < 0.5
    assert abs(beam['length_px'] - np.hypot(360, 170)) < 40          # the flash extends the visible length past the hit point
    assert beam['flash_px'][0] is None or beam['flash_px'][0] < 6       # the muzzle end has no flash in this scene
    assert abs(beam['flash_px'][1] - 30.0) < 3.0
    assert abs(beam['hierarchy'] - 10.0) < 1.5
    assert abs(beam['beam_frac_h'] - 3.0 / 320) < 0.5 / 320


def test_two_beams_are_separate_components_sorted_by_length(tmp_path):
    fire, bg = _scene(tmp_path, [((30, 60), (450, 60), 2.0, 80.0, 14.0, 120.0), ((60, 250), (300, 250), 5.0, 70.0, 22.0, 120.0)])
    beams = beam_readability.measure(fire, [bg])['beams']
    assert len(beams) == 2
    assert beams[0]['length_px'] > beams[1]['length_px']
    assert abs(beams[0]['beam_px'] - 2.0) < 0.5 and abs(beams[1]['beam_px'] - 5.0) < 0.6
    assert abs(beams[0]['flash_px'][1] - 14.0) < 2.5 and abs(beams[1]['flash_px'][1] - 22.0) < 2.5


def test_cli_exit_codes_and_reference_table(tmp_path, capsys):
    fire, bg = _scene(tmp_path, [((40, 260), (400, 90), 3.0, 90.0, 30.0, 140.0)])
    out = tmp_path / 'm.json'
    assert beam_readability.main(['measure', '--fire', fire, '--bg', bg, '--json', str(out)]) == 0
    doc = json.loads(out.read_text())
    assert doc['beams'][0]['beam_px'] > 0
    assert beam_readability.main(['measure', '--fire', bg, '--bg', bg]) == 1            # no effect pixels: nothing to measure
    capsys.readouterr()
    assert beam_readability.main(['table', str(out), '--sha', 'abc1234', '--log', 'run/x.log']) == 0
    table = capsys.readouterr().out
    assert '[abc1234, run/x.log, MEASURED]' in table
    assert '13 red beam / white impact' in table and '10.7x' in table


def test_reference_hierarchy_comes_from_the_review_measurements():
    refs = {r['ref']: r for r in beam_readability.REFERENCES}
    assert refs['13']['flash_px'] / refs['13']['beam_px'] > 10
    assert refs['10']['beam_px'] == 1.8 and refs['10']['height'] == 960


def test_muzzle_orb_and_impact_flash_are_measured_per_end(tmp_path):
    # Reference 02's pattern: a muzzle orb at the left end as well as the impact flash at the right end.
    fire, bg = _scene(tmp_path, [((60, 160), (420, 160), 3.0, 80.0, 30.0, 120.0), ((50, 160), (60, 160), 1.0, 0.0, 13.0, 100.0)])
    beam = beam_readability.measure(fire, [bg])['beams'][0]
    assert abs(beam['flash_px'][0] - 13.0) < 1.5
    assert abs(beam['flash_px'][1] - 30.0) < 1.5
    assert abs(beam['hierarchy'] - 10.0) < 0.6


def test_batch_pairs_fire_and_bg_shots_and_writes_the_table(tmp_path, capsys):
    for shot in ('day_game_1920x1080', 'day_low_1920x1080'):
        d = tmp_path / shot
        d.mkdir()
        fire, bg = _scene(d, [((40, 260), (400, 90), 3.0, 90.0, 30.0, 140.0)])
        Path(fire).rename(tmp_path / f'{shot}_fire.png')
        Path(bg).rename(tmp_path / f'{shot}_bg.png')
    assert beam_readability.main(['batch', str(tmp_path)]) == 0
    assert sorted(p.name for p in tmp_path.glob('*.beam.json')) == ['day_game_1920x1080.beam.json', 'day_low_1920x1080.beam.json']
    assert (tmp_path / 'beam_table.md').read_text().count('_fire.png') == 2
    capsys.readouterr()
    assert beam_readability.main(['batch', str(tmp_path / 'day_game_1920x1080')]) == 1   # no pair there


def _rgb(path, arr):
    Image.fromarray(arr).save(path)
    return str(path)


def test_darkened_rectangle_is_not_a_beam(tmp_path):
    bg = np.full((120, 200, 3), 100, np.uint8)
    fire = bg.copy()
    fire[50:53, 30:130] = 50                                             # 100x3 darkened, zero light
    doc = beam_readability.measure(_rgb(tmp_path / 'f.png', fire), [_rgb(tmp_path / 'b.png', bg)])
    assert doc['beams'] == []
    assert beam_readability.main(['measure', '--fire', str(tmp_path / 'f.png'), '--bg', str(tmp_path / 'b.png')]) == 1


def test_long_dark_component_does_not_displace_the_bright_beam(tmp_path):
    fire, bg = _scene(tmp_path, [((40, 260), (400, 90), 3.0, 90.0, 30.0, 140.0)])
    f = np.asarray(Image.open(fire).convert('RGB')).copy()
    f[300:306, 5:470] = 0                                                # longer than the beam, darker than its background (200)
    b = np.asarray(Image.open(bg).convert('RGB')).copy()
    b[300:306, 5:470] = 200
    beams = beam_readability.measure(_rgb(tmp_path / 'f2.png', f), [_rgb(tmp_path / 'b2.png', b)])['beams']
    assert len(beams) == 1 and abs(beams[0]['beam_px'] - 3.0) < 0.5


def _batch_dir(tmp_path):
    d = tmp_path / 'good'
    d.mkdir()
    fire, bg = _scene(d, [((40, 260), (400, 90), 3.0, 90.0, 30.0, 140.0)])
    Path(fire).rename(tmp_path / 'day_fire.png')
    Path(bg).rename(tmp_path / 'day_bg.png')
    return tmp_path


def test_batch_fails_when_a_shot_has_no_measurement(tmp_path, capsys):
    root = _batch_dir(tmp_path)
    flat = np.full((320, 480, 3), 20, np.uint8)
    _rgb(root / 'night_fire.png', flat)
    _rgb(root / 'night_bg.png', flat)
    assert beam_readability.main(['batch', str(root)]) == 1
    out = capsys.readouterr().out
    assert 'night_fire.png' in out and 'NO MEASUREMENT' in out and 'day_fire.png' in out


def test_batch_fails_and_names_a_shot_with_no_background(tmp_path, capsys):
    root = _batch_dir(tmp_path)
    (root / 'lonely_fire.png').write_bytes((root / 'day_fire.png').read_bytes())
    assert beam_readability.main(['batch', str(root)]) == 1
    out = capsys.readouterr().out
    assert 'lonely_fire.png' in out and 'MISSING BACKGROUND' in out
