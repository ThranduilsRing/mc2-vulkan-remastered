#!/usr/bin/env python3
"""Record the pipeline recipe manifest of an install by playing it, for tools/make_pipeline_seed.py (the release cut calls this when it is given no manifest).

WHAT: runs the install's own mc2 through the smoke harness on the chosen missions and player option profiles with an empty recipe manifest, then copies the manifest the game wrote
(<install>/cache/vulkan/pipeline_recipes.bin) to --out. WHY: the seed shipped with a release is the list of pipelines the background warm-up compiles at
device init; recording it is part of every cut, never a step someone remembers. Each run loads the manifest the previous run saved, so the
recorded seed is the union of every mission and profile played. --options plays the missions once per named player preset (low, medium, high,
deck: the values of GuiRuntime/GraphicsPanelModel.h kPresets and the Steam Deck tier of GuiRuntime/AutoQuality.h, sent as MC2_OPTIONS_OVERRIDE)
and --pilot starts a mission in pilot view (F8 through MC2_INPUT_SCRIPT). A mission may pin its own profile with MISSION:PROFILE. Files the
runs added under <install>/cache are removed again.
"""
import argparse, os, pathlib, shutil, subprocess, sys, tempfile

REPO = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / 'scripts'))
import console_child  # noqa: E402

# The render-option values of the Low / Medium / High presets (GuiRuntime/GraphicsPanelModel.h kPresets) and the Steam Deck tier
# (GuiRuntime/AutoQuality.h pickPreset: Medium at 75% render scale, ray-traced shadows off). Every key a preset writes is named so the
# profile is the same whatever the install's options.cfg holds. Ray-traced tree shadows follow ray-traced sun shadows: the tree path
# keys on rtSunShadows (vk_rt_scene.cpp sunMoversDemanded) and every preset that turns the sun path off has no tree ray tracing.
PRESETS = {
    'low': {
        'ShadowQuality': '0', 'BaseQuality': '1', 'SpatialAA': '1', 'TextureQuality': '0',
        'ReflectionQuality': '1', 'WaterDetail': '0', 'AtmosphereQuality': '1', 'ValleyFog': '0',
        'ImpactDecals': '1', 'RtSunShadows': '0', 'RtTreeShadows': '0', 'GroundAo': '0',
        'VfxSoftParticles': '0', 'VfxLitParticles': '0', 'PostCAS': '0', 'RenderScale': '0.75',
    },
    'medium': {
        'ShadowQuality': '1', 'BaseQuality': '2', 'SpatialAA': '1', 'TextureQuality': '1',
        'ReflectionQuality': '2', 'WaterDetail': '1', 'AtmosphereQuality': '2', 'ValleyFog': '1',
        'ImpactDecals': '1', 'RtSunShadows': '0', 'RtTreeShadows': '0', 'GroundAo': '1',
        'VfxSoftParticles': '0', 'VfxLitParticles': '0', 'PostCAS': '0', 'RenderScale': '1',
    },
    'high': {
        'ShadowQuality': '2', 'BaseQuality': '2', 'SpatialAA': '1', 'TextureQuality': '-1',
        'ReflectionQuality': '3', 'WaterDetail': '1', 'AtmosphereQuality': '2', 'ValleyFog': '2',
        'ImpactDecals': '2', 'RtSunShadows': '1', 'RtTreeShadows': '1', 'GroundAo': '1',
        'VfxSoftParticles': '0', 'VfxLitParticles': '0', 'PostCAS': '0', 'RenderScale': '1',
    },
}
PRESETS['deck'] = dict(PRESETS['medium'], RenderScale='0.75')

# Pilot-view start: wait for the mission to be loaded, take the mech with F8 (pilot mode, chase view), then keep playing.
PILOT_SCRIPT = 'wait 480\nkey F8\nwait 900\n'


def snapshot(root):
    return {p for p in root.rglob('*') if p.is_file()} if root.is_dir() else set()


def option_override(profile):
    """The MC2_OPTIONS_OVERRIDE value of one named player preset. Raises ValueError for an unknown name."""
    key = str(profile).strip().lower()
    if key not in PRESETS:
        raise ValueError('unknown option profile %r (known: %s)' % (profile, ', '.join(PRESETS)))
    return ','.join('%s=%s' % (name, PRESETS[key][name]) for name in PRESETS[key])


def parse_plan(missions, options='', pilots=''):
    """The runs to play, as [(mission, profile_or_None, pilot_flag)]. A MISSION:PROFILE entry plays only that profile; a plain
    mission plays once per --options profile (once with the install's own options when --options is empty). --pilot entries play the
    same way with the pilot-view input script. Raises ValueError for an unknown profile or an empty plan."""
    profiles = []
    for name in (options or '').split(','):
        name = name.strip().lower()
        if not name:
            continue
        if name not in PRESETS:
            raise ValueError('unknown option profile %r (known: %s)' % (name, ', '.join(PRESETS)))
        if name not in profiles:
            profiles.append(name)
    runs = []
    for text, pilot in ((missions, False), (pilots, True)):
        for item in (text or '').split(','):
            item = item.strip()
            if not item:
                continue
            mission, sep, profile = item.partition(':')
            mission = mission.strip()
            if not mission:
                raise ValueError('empty mission name in %r' % item)
            if sep:
                profile = profile.strip().lower()
                if profile not in PRESETS:
                    raise ValueError('unknown option profile %r (known: %s)' % (profile, ', '.join(PRESETS)))
                runs.append((mission, profile, pilot))
            elif profiles:
                runs.extend((mission, p, pilot) for p in profiles)
            else:
                runs.append((mission, None, pilot))
    if not runs:
        raise ValueError('no missions to play')
    return runs


def run_label(run):
    mission, profile, pilot = run
    return '%s%s%s' % (mission, ' pilot' if pilot else '', ' [%s]' % profile if profile else '')


def plan_lines(runs):
    for mission, profile, pilot in runs:
        spec = option_override(profile) if profile else '-'
        print('run: mission=%s profile=%s pilot=%s options=%s' % (mission, profile or 'install', 'yes' if pilot else 'no', spec))


def run_env(base, profile, pilot_script=None):
    """Child environment of one run_smoke.py invocation: ambient MC2_OPTIONS_OVERRIDE / MC2_INPUT_SCRIPT never leak into it; the
    profile sets the options and a pilot run points MC2_INPUT_SCRIPT at the generated script."""
    env = dict(base)
    env['MC2_DIAG_VERBOSE'] = '1'
    env.pop('MC2_OPTIONS_OVERRIDE', None)
    env.pop('MC2_INPUT_SCRIPT', None)
    if profile:
        env['MC2_OPTIONS_OVERRIDE'] = option_override(profile)
    if pilot_script is not None:
        env['MC2_INPUT_SCRIPT'] = str(pilot_script)
    return env


def record(install, out, missions, duration, gpu, options='', pilots=''):
    install = pathlib.Path(install)
    out = pathlib.Path(out)
    exe = install / 'mc2.exe'
    if not exe.is_file():
        raise SystemExit('record_pipeline_seed: no mc2.exe in %s' % install)
    try:
        runs = parse_plan(missions, options, pilots)
    except ValueError as err:
        raise SystemExit('record_pipeline_seed: %s' % err)
    cache = install / 'cache'
    before = snapshot(cache)
    manifest = cache / 'vulkan' / 'pipeline_recipes.bin'
    if manifest.exists():
        manifest.unlink()   # the recording must start empty: a manifest from another build is not this build's seed
    pilot_dir = None
    pilot_script = None
    if any(pilot for _, _, pilot in runs):
        pilot_dir = pathlib.Path(tempfile.mkdtemp(prefix='mc2-seed-pilot-'))
        pilot_script = pilot_dir / 'pilot.script'
        pilot_script.write_text(PILOT_SCRIPT, encoding='utf-8')
    try:
        for run in runs:
            mission, profile, pilot = run
            cmd = [sys.executable, str(REPO / 'scripts' / 'run_smoke.py'), '--mission', mission, '--duration', str(duration), '--exe', str(exe), '--keep-logs']
            if gpu:
                cmd += ['--gpu', gpu]
            env = run_env(os.environ, profile, pilot_script if pilot else None)
            rc = console_child.run_console(subprocess.run, cmd, cwd=REPO, env=env).returncode
            if rc:
                raise SystemExit('record_pipeline_seed: %s failed (rc=%d)' % (run_label(run), rc))
        if not manifest.is_file():
            raise SystemExit('record_pipeline_seed: the game wrote no %s (is MC2_BG_PIPELINE_COMPILE or the Vulkan backend off?)' % manifest)
        out.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(manifest, out)
    finally:
        if pilot_dir is not None:
            shutil.rmtree(pilot_dir, ignore_errors=True)
        for p in snapshot(cache) - before:   # leave the install as it was found
            try:
                p.unlink()
            except OSError:
                pass
    print('recorded %s (%d bytes) from %d run(s): %s' % (out, out.stat().st_size, len(runs), ', '.join(run_label(r) for r in runs)))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--install', required=True, type=pathlib.Path, help='an install with mc2.exe and shaders/vulkan (the build being released)')
    ap.add_argument('--out', required=True, type=pathlib.Path)
    ap.add_argument('--missions', default='mc2_01,mc2_10', help='comma list of MISSION or MISSION:PROFILE runs (a dry map and a water map by default so both families are in the seed)')
    ap.add_argument('--options', default='', help='comma list of player option profiles (low, medium, high, deck) for missions without :PROFILE')
    ap.add_argument('--pilot', default='', help='comma list of MISSION[:PROFILE] runs started in pilot view (F8 through MC2_INPUT_SCRIPT)')
    ap.add_argument('--duration', type=int, default=30)  # run_smoke caps a run at 30 s
    ap.add_argument('--gpu', default=None, choices=(None, 'auto', 'xtx', '2070'))
    ap.add_argument('--dry-run', action='store_true', help='print the planned runs and exit without launching the game')
    a = ap.parse_args()
    try:
        runs = parse_plan(a.missions, a.options, a.pilot)
    except ValueError as err:
        ap.error(str(err))
    if a.dry_run:
        plan_lines(runs)
        return
    record(a.install, a.out, a.missions, a.duration, a.gpu, a.options, a.pilot)


if __name__ == '__main__':
    main()
