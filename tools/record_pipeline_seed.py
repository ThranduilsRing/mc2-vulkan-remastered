#!/usr/bin/env python3
"""Record the pipeline recipe manifest of an install by playing it, for tools/make_pipeline_seed.py (the release cut calls this when it is given no manifest).

WHAT: runs the install's own mc2 through the smoke harness on a dry and a water mission with an empty recipe manifest, then copies the manifest the game wrote
(<install>/cache/vulkan/pipeline_recipes.bin) to --out. WHY: the seed shipped with a release is the list of pipelines the background warm-up compiles at
device init; recording it is part of every cut, never a step someone remembers. Files the runs added under <install>/cache are removed again.
"""
import argparse, os, pathlib, shutil, subprocess, sys

REPO = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(REPO / 'scripts'))
import console_child  # noqa: E402


def snapshot(root):
    return {p for p in root.rglob('*') if p.is_file()} if root.is_dir() else set()


def record(install, out, missions, duration, gpu):
    install = pathlib.Path(install)
    exe = install / 'mc2.exe'
    if not exe.is_file():
        raise SystemExit('record_pipeline_seed: no mc2.exe in %s' % install)
    cache = install / 'cache'
    before = snapshot(cache)
    manifest = cache / 'vulkan' / 'pipeline_recipes.bin'
    if manifest.exists():
        manifest.unlink()   # the recording must start empty: a manifest from another build is not this build's seed
    env = dict(os.environ, MC2_DIAG_VERBOSE='1')
    try:
        for m in missions:
            cmd = [sys.executable, str(REPO / 'scripts' / 'run_smoke.py'), '--mission', m, '--duration', str(duration), '--exe', str(exe), '--keep-logs']
            if gpu:
                cmd += ['--gpu', gpu]
            # background-launch: allow the program is the smoke harness (run_smoke.py), which launches the game off-screen through nofocus itself
            rc = console_child.run_console(subprocess.run, cmd, cwd=REPO, env=env).returncode
            if rc:
                raise SystemExit('record_pipeline_seed: %s run failed (rc=%d)' % (m, rc))
        if not manifest.is_file():
            raise SystemExit('record_pipeline_seed: the game wrote no %s (is MC2_BG_PIPELINE_COMPILE or the Vulkan backend off?)' % manifest)
        out = pathlib.Path(out)
        out.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(manifest, out)
    finally:
        for p in snapshot(cache) - before:   # leave the install as it was found
            try:
                p.unlink()
            except OSError:
                pass
    print('recorded %s (%d bytes) from %s' % (out, out.stat().st_size, ', '.join(missions)))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--install', required=True, type=pathlib.Path, help='an install with mc2.exe and shaders/vulkan (the build being released)')
    ap.add_argument('--out', required=True, type=pathlib.Path)
    ap.add_argument('--missions', default='mc2_01,mc2_10', help='comma list: a dry map and a water map so both families are in the seed')
    ap.add_argument('--duration', type=int, default=40)
    ap.add_argument('--gpu', default=None, choices=(None, 'auto', 'xtx', '2070'))
    a = ap.parse_args()
    record(a.install, a.out, [m for m in a.missions.split(',') if m], a.duration, a.gpu)


if __name__ == '__main__':
    main()
