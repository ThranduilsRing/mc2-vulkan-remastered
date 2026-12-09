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
  2. py -3 tools/make_pipeline_seed.py --manifest <dir>/cache/mechcommander2/cache/vulkan/pipeline_recipes.bin --log run2.log --force-validate --install <install>/shaders/vulkan
A release cut does this itself: scripts/build_release.sh takes MC2_RELEASE_SEED_MANIFEST=<recorded pipeline_recipes.bin> (or MC2_RELEASE_NO_SEED=1 to ship
without a seed), calls this script with --exe/--shaders and fails the cut when the manifest does not belong to the staged exe.
The seed is tied to the build: its build id must equal the build's exe_def. exe_def comes from the run's [VK_PIPECACHE] line (--log) or is recomputed
offline from the staged build (--exe + --shaders): an FNV fingerprint of every shipped .spv (name and bytes, name order) combined with the
pipeline-source hash embedded in the exe (MC2_PIPELINE_SRC_HASH, a 64-hex string). Either way a mismatch is refused.
"""
import argparse, re, struct, sys, pathlib

MAGIC, VERSION = 0x57324D43, 2
FNV_OFFSET, FNV_PRIME, MASK = 14695981039346656037, 1099511628211, (1 << 64) - 1


def _fnv(data, h=FNV_OFFSET):
    for b in data:
        h = ((h ^ b) * FNV_PRIME) & MASK
    return h


def shipped_spv(shader_dir):
    """The .spv files that define a build: those SPV-MANIFEST.txt lists when the folder has one (a release install: an update extracted
    over an older install cannot delete the shaders this build dropped), else every .spv in the folder (a dev install)."""
    root = pathlib.Path(shader_dir)
    manifest = root / 'SPV-MANIFEST.txt'
    if not manifest.is_file():
        return sorted(root.glob('*.spv'), key=lambda q: q.name)
    listed = (re.fullmatch(r'[0-9a-fA-F]{64} [ *](.+)', line.rstrip()) for line in manifest.read_text(encoding='utf-8').splitlines())
    return sorted((root / m[1] for m in listed if m and m[1].endswith('.spv') and (root / m[1]).is_file()), key=lambda q: q.name)


def spirv_digest(shader_dir):
    """Mirror of spirvDigest() in GameOS/gameos/vk_render_infra.cpp."""
    d = FNV_OFFSET
    for f in shipped_spv(shader_dir):
        d = ((d ^ _fnv(f.name.encode())) * FNV_PRIME) & MASK
        d = ((d ^ _fnv(f.read_bytes())) * FNV_PRIME) & MASK
    return d


def definition_fingerprint(digest, source_hash):
    """Mirror of pipelineDefinitionFingerprint() in GameOS/gameos/vk_device_profile.h."""
    h = _fnv(source_hash.encode(), ((FNV_OFFSET ^ digest) * FNV_PRIME) & MASK)
    return h or 1


def exe_def_candidates(exe, shader_dir):
    """Every exe_def the exe could report: one per 64-hex string in it (the pipeline-source hash is one of them)."""
    digest = spirv_digest(shader_dir)
    hashes = set(re.findall(rb'(?<![0-9a-f])[0-9a-f]{64}(?![0-9a-f])', pathlib.Path(exe).read_bytes()))
    return {definition_fingerprint(digest, h.decode()) for h in hashes}


def read_manifest(path):
    data = pathlib.Path(path).read_bytes()
    if len(data) < 32:
        raise ValueError('manifest too small')
    magic, ver, build, caps, n_shaders, n_entries = struct.unpack_from('<IIQQII', data, 0)
    if magic != MAGIC or ver != VERSION:
        raise ValueError('not a version-%d recipe manifest' % VERSION)
    if n_entries == 0 or len(data) <= 32:
        raise ValueError('recipe manifest has no recipes (empty or truncated after the header): record a longer run')
    return data, build, n_shaders, n_entries


def make_seed(manifest, install, force_validate, log=None, exe=None, shaders=None):
    """Check the manifest belongs to the build, then write <install>/pipeline_recipes.seed. Raises ValueError on any mismatch."""
    data, build, n_shaders, n_entries = read_manifest(manifest)
    if (log is None) == (exe is None):
        raise ValueError('give exactly one of the run log or the staged exe')
    if log is not None:
        m = re.findall(r'exe_def=([0-9a-f]{16})', pathlib.Path(log).read_text(errors='replace'))
        if not m or int(m[-1], 16) != build:
            raise ValueError('manifest build id %016x does not match the run log exe_def %s: record the seed with the build being released' % (build, m[-1] if m else 'missing'))
    else:
        if shaders is None or not pathlib.Path(shaders).is_dir():
            raise ValueError('staged shader dir not found: %s' % shaders)
        if build not in exe_def_candidates(exe, shaders):
            raise ValueError('manifest build id %016x does not match the staged exe %s plus its shaders: record the seed with the build being released' % (build, exe))
    if not pathlib.Path(install).is_dir():
        raise ValueError('install shader dir not found: %s' % install)
    out = pathlib.Path(install) / 'pipeline_recipes.seed'
    if force_validate:
        data = data[:16] + struct.pack('<Q', 0) + data[24:]
    out.write_bytes(data)
    return out, n_entries, n_shaders, len(data), build


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('--manifest', required=True, type=pathlib.Path)
    ap.add_argument('--log', type=pathlib.Path, help='stderr of the recording run (has the [VK_PIPECACHE] exe_def= line)')
    ap.add_argument('--exe', type=pathlib.Path, help='the staged mc2.exe (alternative to --log; needs --shaders)')
    ap.add_argument('--shaders', type=pathlib.Path, help='the staged <install>/shaders/vulkan the exe will load (with --exe)')
    ap.add_argument('--force-validate', action='store_true', help='clear the recorded device hash so every recipe is validated on every device (a seed is shipped like this)')
    ap.add_argument('--install', required=True, type=pathlib.Path, help='<install>/shaders/vulkan')
    a = ap.parse_args()
    try:
        out, n_entries, n_shaders, size, build = make_seed(a.manifest, a.install, a.force_validate, a.log, a.exe, a.shaders)
    except ValueError as e:
        sys.exit(str(e))
    print('seed written: %s (%d entries, %d shaders, %d bytes, build %016x)' % (out, n_entries, n_shaders, size, build))


if __name__ == '__main__':
    main()
