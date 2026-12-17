#!/usr/bin/env python3
"""cook_sky_tiers.py -- cook the shipped 4K/8K BC6H sky tiers from the 16K masters.

WHY: releases ship each mission sky at 4K or 8K (full mip chain, KTX2 BC6H_UF16) while the 16K masters stay out of the
release (E:/mc2-live/release-inputs/sky-ship-1/masters-16k). The engine loads the highest tier present (RenderCore/IblHdriRegistry.h).

Usage: cook_sky_tiers.py <master_16k.ktx2> <out_dir> [--tiers 4096,8192]
Output name: <stem with _16k replaced by _<N>k>.ktx2 (e.g. pizzo_pernice_puresky_8k.ktx2). Sun metadata is written as
"no sun" (the 16K skies never carried one; the engine then does not sun-sync the sky yaw, matching what the owner sees today).
"""
import os, struct, subprocess, sys, tempfile
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(HERE, '..', 'scripts'))
import cook_bc6h_hdri as cb
import console_child


def read_level0(path):
    d = open(path, 'rb').read()
    fmt = struct.unpack_from('<I', d, 12)[0]
    w, h = struct.unpack_from('<II', d, 20)
    levels, scheme = struct.unpack_from('<II', d, 40)
    if fmt != 143 or scheme != 0:
        raise SystemExit(f"{path}: not BC6H UFLOAT unsupercompressed")
    off, ln = struct.unpack_from('<QQ', d, 80)
    return w, h, d[off:off + ln]


def dds_header(w, h, nbytes):
    hd = bytearray(148)
    hd[0:4] = b'DDS '
    struct.pack_into('<IIIII', hd, 4, 124, 0x1007 | 0x20000 | 0x80000, h, w, nbytes)
    struct.pack_into('<I', hd, 28, 1)
    struct.pack_into('<II', hd, 76, 32, 4)
    hd[84:88] = b'DX10'
    struct.pack_into('<I', hd, 108, 0x1000)
    struct.pack_into('<IIIII', hd, 128, 95, 3, 0, 1, 0)
    return bytes(hd)


def cook_tier(master, out_path, width):
    w, h, blocks = read_level0(master)
    height = width * h // w
    with tempfile.TemporaryDirectory() as tmp:
        src = os.path.join(tmp, 'master.dds')
        open(src, 'wb').write(dds_header(w, h, len(blocks)) + blocks)
        out = os.path.join(tmp, 'o'); os.mkdir(out)
        r = subprocess.run([cb.DEFAULT_TEXCONV_EXE, '-w', str(width), '-h', str(height), '-f', 'BC6H_UF16', '-m', '1', '-y',
                            '-o', out, src], capture_output=True, text=True, **console_child.child_kwargs(redirected=True))
        if r.returncode != 0:
            raise SystemExit(f"texconv failed: {r.stdout}{r.stderr}")
        dds = open(os.path.join(out, 'master.dds'), 'rb').read()
        raw = cb.strip_dds_header(os.path.join(out, 'master.dds'), width, height)
        rawf = os.path.join(tmp, 'b.raw'); open(rawf, 'wb').write(raw)
        r = subprocess.run([cb.DEFAULT_KTX_EXE, 'create', '--format', 'BC6H_UFLOAT_BLOCK', '--raw', '--width', str(width),
                            '--height', str(height), '--assign-tf', 'linear', rawf, out_path],
                           capture_output=True, text=True, **console_child.child_kwargs(redirected=True))
        if r.returncode != 0:
            raise SystemExit(f"ktx create failed: {r.stderr}")
    cb.write_sun_metadata(out_path, None)
    cb.add_mips(out_path, cb.DEFAULT_TEXCONV_EXE)
    return os.path.getsize(out_path)


def main():
    a = sys.argv[1:]
    tiers = [4096, 8192]
    if '--tiers' in a:
        i = a.index('--tiers'); tiers = [int(x) for x in a[i + 1].split(',')]; del a[i:i + 2]
    master, outdir = a
    os.makedirs(outdir, exist_ok=True)
    stem = os.path.basename(master)
    if '_16k.ktx2' not in stem:
        raise SystemExit("master must be named *_16k.ktx2")
    for t in tiers:
        name = stem.replace('_16k.ktx2', f'_{t // 1024}k.ktx2')
        size = cook_tier(master, os.path.join(outdir, name), t)
        print(f"[cook_sky_tiers] {name}: {size} bytes ({size / 2**20:.1f} MiB)", flush=True)


if __name__ == '__main__':
    main()
