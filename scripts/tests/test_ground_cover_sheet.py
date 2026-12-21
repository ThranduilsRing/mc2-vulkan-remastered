import importlib.util
import json
from pathlib import Path

from PIL import Image


SCRIPT = Path(__file__).resolve().parents[2] / 'tools' / 'ground_cover_sheet.py'
SPEC = importlib.util.spec_from_file_location('ground_cover_sheet', SCRIPT)
gcs = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(gcs)
REPO = Path(__file__).resolve().parents[2]


def test_census_reads_every_shipped_preset():
    text = gcs.census(REPO / 'data' / 'vegetation' / 'presets')
    for name in ('meadow-mixed', 'savanna-dry', 'boulders-slopes', 'knee-field', 'pebbles'):
        assert f'| {name} |' in text
    assert 'per100' in text and 'spacing' in text


def test_rows_are_stock_plus_one_long_settle_launch_per_preset_on_the_same_bookmarks():
    rows = gcs.build_rows(['meadow-mixed', 'knee-field'], ['mc2_01'], '4096x2160')
    assert len(rows) == 3
    stock, meadow, knee = rows
    for row in rows:   # one game launch each: the PNGs and the pose-tagged GPU windows come from the same frames
        assert row.startswith('gpu:') and 'scripts/run_visual_capture.py --mission mc2_01' in row
        assert '--bookmarks tests/visual/bookmarks/mc2_01_ab_obl.json' in row
        assert f'--settle {gcs.SETTLE} ' in row and '--env-declare MC2_WIDTH=4096 --env-declare MC2_HEIGHT=2160' in row
        assert '--env-declare MC2_DIAG_TAGS=VEG_GPU' in row
    assert 'MC2_GROUND_COVER' not in stock and stock.endswith('--out-dir $OUT/gc_mc2_01_stock')
    assert meadow.startswith('gpu:MC2_GROUND_COVER=meadow-mixed MC2_DIAG_TAGS=VEG_GPU python3 ')
    assert '--env-declare MC2_GROUND_COVER=meadow-mixed' in meadow and meadow.endswith('--out-dir $OUT/gc_mc2_01_meadow-mixed')
    assert knee.endswith('--out-dir $OUT/gc_mc2_01_knee-field')


def _window(frame, n, span, veg, pose):
    return (f'[VK_GPU_PASSES v1] frame={frame} n={n} span_ms={span:.3f} sum_ms={span:.3f} unattributed_ms=0.000 scopes=3 dropped=0 '
            f'overflow=0 pose={pose} max_frame_ms=9.000 max_scope=x:1.000 | VKIsl.Terrain=1.000(x1.0) VKIsl.Vegetation={veg:.3f}(x1.0)'
            f' VKIsl.VegCull=0.050(x1.0)\n')


def _capture_dir(run, name, poses, veg_ms, instances, windows=True):
    d = run / name
    d.mkdir(parents=True)
    log = []
    frame = 0
    for pose in poses:
        Image.new('RGB', (64, 34), (40, 90, 40)).save(d / f'mc2_01_{pose}.png')
        if windows:
            for _ in range(3):
                frame += 120
                log.append(_window(frame, 120, 6.0 + veg_ms, veg_ms, '-'))
        frame += 40
        log.append(_window(frame, 40, 6.0, veg_ms, pose))
    if instances is not None:
        log.append(f'[VEG_GPU] population identity: cache=miss reason=new key=0 instances={instances} regions=12 inst_hash=0 region_hash=0 '
                   'hs_hash=0 max_inst=0 place_ms=1.000 build_ms=1.000 key_ms=0.000 read_ms=0.000 write_ms=0.000 upload_ms=0.000\n')
    (d / 'mc2_01_capture.log').write_text(''.join(log))


def test_assemble_writes_sheets_and_a_tagged_cost_table(tmp_path):
    run = tmp_path / 'run'
    poses = ['ab_oblique12', 'ab_oblique25', 'ab_pulled12']
    _capture_dir(run, 'gc_mc2_01_stock', poses, 0.0, None, windows=False)
    _capture_dir(run, 'gc_mc2_01_meadow-mixed', poses, 0.31, 81234)
    _capture_dir(run, 'gc_mc2_01_knee-field', poses, 0.52, 150000)
    out = tmp_path / 'out'
    sheets = gcs.assemble([run], out, 'abc1234', presets=['meadow-mixed', 'knee-field'], missions=['mc2_01'])
    assert [p.name for p in sheets] == [f'sheet_mc2_01_{p}.png' for p in poses]
    im = Image.open(sheets[0])
    assert im.width == 3 * gcs.THUMB_W                                  # stock | meadow-mixed | knee-field
    table = (out / 'ms_table.md').read_text()
    assert 'NOT MEASURED [abc1234' in table                             # the stock run had no full GPU windows
    assert '0.36 ms [abc1234, gc_mc2_01_meadow-mixed/mc2_01_capture.log, MEASURED]' in table
    assert '| 150000 |' in table
    doc = json.loads((out / 'ms_table.json').read_text())
    assert doc['mc2_01/ab_oblique12']['knee-field']['veg_ms'] == 0.57      # Vegetation + VegCull
    assert doc['mc2_01/ab_oblique12']['stock']['png'].endswith('mc2_01_ab_oblique12.png')
    assert doc['mc2_01/ab_oblique12']['meadow-mixed']['instances'] == 81234


def test_tuned_variants_exist_for_every_default_preset_and_cut_the_blade_count():
    base = REPO / 'data' / 'vegetation' / 'presets'
    for name in gcs.DEFAULT_PRESETS:
        orig = json.loads((base / f'{name}.json').read_text(encoding='utf-8'))
        for suffix in ('b', 'c'):
            tuned = json.loads((base / f'{name}-{suffix}.json').read_text(encoding='utf-8'))
            assert tuned['name'] == f'{name}-{suffix}' and tuned['plain']
            assert tuned['field']['spacing'] > orig['field']['spacing']   # the cost lever: fewer blades
        lean = json.loads((base / f'{name}-b.json').read_text(encoding='utf-8'))
        mid = json.loads((base / f'{name}-c.json').read_text(encoding='utf-8'))
        assert lean['field']['spacing'] > mid['field']['spacing']


def _w(scopes, n=120, span=7.0):
    return {'frame': 0, 'n': n, 'span': span, 'scopes': scopes}


def test_pose_ms_uses_only_windows_with_both_veg_scopes():
    # Astra HIGH 12-19: a missing scope counted as 0 ms and one window with Vegetation was enough to report MEASURED
    both = {'VKIsl.Vegetation': 1.0, 'VKIsl.VegCull': 0.5}
    hitch = _w({'VKIsl.Vegetation': 9.0, 'VKIsl.VegCull': 9.0})
    # partially missing Vegetation: one window of three usable has it -> NOT MEASURED, the span still is
    r = gcs.pose_ms([hitch, _w(both), _w({'VKIsl.VegCull': 0.5}), _w({'VKIsl.Terrain': 1.0})])
    assert r['veg_ms'] is None and r['span_ms'] == 7.0
    # missing VegCull everywhere -> NOT MEASURED, not Vegetation alone
    r = gcs.pose_ms([hitch, _w({'VKIsl.Vegetation': 1.0}), _w({'VKIsl.Vegetation': 1.2}), _w({'VKIsl.Vegetation': 1.1})])
    assert r['veg_ms'] is None
    # two complete windows -> measured over those only (the window without VegCull is not counted as 0)
    r = gcs.pose_ms([hitch, _w(both), _w({'VKIsl.Vegetation': 0.2}), _w({'VKIsl.Vegetation': 2.0, 'VKIsl.VegCull': 0.5})])
    assert r['veg_ms'] == 2.0


def test_close_set_forces_lod0_uses_close_bookmarks_and_all_12_presets():
    rows = gcs.build_rows(list(gcs.ALL_PRESETS), ['mc2_01'], '4096x2160', close=True)
    assert len(gcs.ALL_PRESETS) == 12 and len(rows) == 13
    for row in rows:
        assert '--bookmarks tests/visual/bookmarks/mc2_01_gc_close.json' in row
        assert '--env-declare MC2_TERRAIN_LOD_CHUNK_FORCE_LOD=0' in row
    assert rows[0].endswith('--out-dir $OUT/gcc_mc2_01_stock')
    assert gcs.poses('mc2_01', close=True) == ['gc_close_low', 'gc_close_above']
    marks = json.loads((REPO / 'tests' / 'visual' / 'bookmarks' / 'mc2_01_gc_close.json').read_text())['bookmarks']
    assert [(m['proj'], m['alt']) for m in marks] == [(7.0, 150.0), (60.0, 100.0)]


def test_close_sheet_is_two_panels_per_row(tmp_path):
    run = tmp_path / 'run'
    run.mkdir()
    for v in ('stock', 'knee-field', 'pebbles'):
        d = run / f'gcc_mc2_01_{v}'
        d.mkdir()
        for p in gcs.poses('mc2_01', close=True):
            Image.new('RGB', (64, 34), (40, 90, 40)).save(d / f'mc2_01_{p}.png')
    sheets = gcs.assemble([run], tmp_path / 'out', 'abc', ['knee-field', 'pebbles'], ['mc2_01'], close=True, cols_per_row=2)
    assert len(sheets) == 2
    im = Image.open(sheets[0])
    assert im.width == 2 * gcs.THUMB_W and im.height == 2 * (gcs.CAPTION_H + round(gcs.THUMB_W * 34 / 64))


def test_gap_rows_do_not_overwrite_the_pass_scope():
    # the window line lists "gap:VKIsl.Vegetation=0.000" after "VKIsl.Vegetation=6.8": it read as 0 ms (860)
    line = (b'[VK_GPU_PASSES v1] frame=122 n=120 span_ms=14.0 sum_ms=1 unattributed_ms=0 scopes=3 dropped=0 overflow=0 pose=- max_frame_ms=1 '
            b'max_scope=x:1 | VKIsl.VegCull=0.050(x1.0) VKIsl.Vegetation=6.810(x1.0) gap:VKIsl.VegCull=0.001(x1.0) gap:VKIsl.Vegetation=0.000(x1.0)')
    m = gcs.WINDOW.search(line)
    scopes = {k.decode(): float(v) for k, v in gcs.SCOPE.findall(m.group(5))}
    assert scopes == {'VKIsl.VegCull': 0.05, 'VKIsl.Vegetation': 6.81}
