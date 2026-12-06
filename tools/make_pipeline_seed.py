#!/usr/bin/env python3
"""Turn a recorded run's pipeline recipe manifest into the seed shipped with the install.

WHAT: copies <cache>/vulkan/pipeline_recipes.bin (written by the game at shutdown) to <install>/shaders/vulkan/pipeline_recipes.seed after
checking it belongs to this exact build. WHY: a first-ever launch has no user manifest; the seed lets the background pipeline warm-up start
compiling at device creation instead of the first mission load paying the whole driver-cold compile. The game validates every recipe
against the player's device before replay (shader capabilities, formats, layout limits, features) and drops what it cannot run.

Release recipe (run on a machine with the release build installed; the manifest accumulates across runs, so play both a dry and a water map):
  1. MC2_USER_DIR=<empty dir> MC2_DIAG_VERBOSE=1 ./mc2 --profile stock --mission mc2_01 --duration 40 2> run1.log
     MC2_USER_DIR=<same dir>   MC2_DIAG_VERBOSE=1 ./mc2 --profile stock --mission mc2_10 --duration 40 2> run2.log
     (smoke mode needs MC2_SMOKE_MODE=1 MC2_DEV=1; record on a GPU with RT so the RT recipes are in the seed: other GPUs drop them)
  2. py -3 tools/make_pipeline_seed.py --manifest <dir>/cache/mechcommander2/cache/vulkan/pipeline_recipes.bin --log run2.log --install <install>/shaders/vulkan
A release cut calls step 2 after the install is staged (hook: see the comment block in this file's header; scripts/build_release.sh is not edited by this lane).
The seed is tied to the build: its build id must equal exe_def in the run's [VK_PIPECACHE] line, or this script refuses.
"""
import argparse, re, struct, sys, pathlib

MAGIC, VERSION = 0x57324D43, 2


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--manifest', required=True, type=pathlib.Path)
    ap.add_argument('--log', required=True, type=pathlib.Path, help='stderr of the recording run (has the [VK_PIPECACHE] exe_def= line)')
    ap.add_argument('--force-validate', action='store_true', help='clear the recorded device hash so every recipe is validated on every device (a seed is shipped like this)')
    ap.add_argument('--install', required=True, type=pathlib.Path, help='<install>/shaders/vulkan')
    a = ap.parse_args()
    data = a.manifest.read_bytes()
    if len(data) < 32:
        sys.exit('manifest too small')
    magic, ver, build, caps, n_shaders, n_entries = struct.unpack_from('<IIQQII', data, 0)
    if magic != MAGIC or ver != VERSION:
        sys.exit('not a version-%d recipe manifest' % VERSION)
    m = re.findall(r'exe_def=([0-9a-f]{16})', a.log.read_text(errors='replace'))
    if not m or int(m[-1], 16) != build:
        sys.exit('manifest build id %016x does not match the run log exe_def %s: record the seed with the build being released' % (build, m[-1] if m else 'missing'))
    if not a.install.is_dir():
        sys.exit('install shader dir not found: %s' % a.install)
    out = a.install / 'pipeline_recipes.seed'
    if a.force_validate:
        data = data[:16] + struct.pack('<Q', 0) + data[24:]
    out.write_bytes(data)
    print('seed written: %s (%d entries, %d shaders, %d bytes, build %016x)' % (out, n_entries, n_shaders, len(data), build))


if __name__ == '__main__':
    main()
