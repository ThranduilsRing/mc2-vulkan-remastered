#!/usr/bin/env python3
"""KTX2-INFRA-1: cook imported BT mech albedos to FULL-RES BC7 .ktx2 (homogeneous
texture format). Replaces the per-mech .tga albedos. The engine decodes the BC7
sidecar via txmmgr KTX_PRIMARY (default mode 1) when the .tga is absent; mech3d
resetPaintScheme now gates on textureOrKtxSidecarExists so .ktx2-only works.

Per mech GLB, for every non-blip albedo image (base + skin variants):
  GLB-embedded PNG  --ktx create --encode uastc-->  UASTC  --transcode bc7-->  .ktx2
Output name = derived runtime tga stem + ".ktx2" (the sidecar name txmmgr derives by
stripping .tga and appending .ktx2). Deployed to data/tgl/ AND data/tgl/128/ (the
KTX_PRIMARY sidecar lookup does NOT strip the size subdir, and resetPaintScheme builds
data/tgl/<ObjectTextureSize>/<name>).

Full resolution preserved (2048^2, single mip level). Concern is format homogeneity,
not space. .tga albedos are removed after a successful cook (--keep-tga to retain).

Usage:
  py -3 cook_ktx2_textures.py --manifest MC2Conversions/conversions_manifest.json \
      --conversions MC2Conversions --deploy <release>/data/tgl \
      [--ktx A:/Games/mc2-tools/ktx/ktx.exe] [--only marauder,warhammer] [--keep-tga]
"""
import argparse, glob, io, json, os, subprocess, sys
from pygltflib import GLTF2

def _cc_kw(redirected=False):
    """Console-child rule (scripts/console_child.py): no console window from a consoleless parent."""
    try:
        import os as _os, sys as _sys
        from pathlib import Path as _P
        for _d in [_P(__file__).resolve().parent, *_P(__file__).resolve().parents, _P("A:/Games/mc2-maintools")]:  # drive-path: ok PC-only maintools fallback
            if (_d / "scripts" / "console_child.py").is_file():
                _sys.path.insert(0, str(_d / "scripts")); break
        import console_child
        return console_child.child_kwargs(redirected=redirected)
    except Exception:
        return {"creationflags": 0x08000000} if __import__("os").name == "nt" else {}


DEFAULT_KTX = r"A:/Games/mc2-tools/ktx/ktx.exe"


def safe_stem(name):
    """Lowercased stem of an embedded image name, or None if the name is not a plain file name
    (separators, drive prefix, absolute or traversal components)."""
    if not name or "/" in name or "\\" in name or ":" in name or name in (".", ".."):
        return None
    stem = os.path.splitext(name)[0].lower()
    if not stem or stem in (".", "..") or os.path.basename(stem) != stem:
        return None
    return stem


def _inside(root, path):
    root = os.path.realpath(root)
    p = os.path.realpath(path)
    return os.path.commonpath([root, p]) == root and p != root


def img_png_bytes(g, im):
    bv = g.bufferViews[im.bufferView]
    blob = g.binary_blob()
    off = bv.byteOffset or 0
    return blob[off:off + bv.byteLength]


def cook_one_png(ktx, png_path, out_ktx2, tmp_uastc):
    r1 = subprocess.run([ktx, "create", "--encode", "uastc",
                         "--format", "R8G8B8A8_UNORM", "--assign-tf", "linear",
                         "--levels", "1", png_path, tmp_uastc],
                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, **_cc_kw(True))
    if r1.returncode != 0:
        print(f"   ktx create FAIL: {r1.stdout.strip()[:160]}"); return False
    r2 = subprocess.run([ktx, "transcode", "--target", "bc7", tmp_uastc, out_ktx2],
                        stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, **_cc_kw(True))
    if r2.returncode != 0:
        print(f"   ktx transcode FAIL: {r2.stdout.strip()[:160]}"); return False
    return True


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--manifest", required=True)
    ap.add_argument("--conversions", required=True)
    ap.add_argument("--deploy", required=True)
    ap.add_argument("--ktx", default=DEFAULT_KTX)
    ap.add_argument("--only", default="")
    ap.add_argument("--keep-tga", action="store_true")
    args = ap.parse_args()
    if not os.path.isfile(args.ktx):
        sys.exit(f"FATAL: ktx.exe not found: {args.ktx}")
    only = {s.strip().lower() for s in args.only.split(",") if s.strip()}
    with open(args.manifest, encoding="utf-8") as f:
        mechs = [r["btname"] for r in json.load(f)]

    tmp = os.path.join(args.conversions, "_ktxtmp")
    os.makedirs(tmp, exist_ok=True)
    size_dir = os.path.join(args.deploy, "128"); os.makedirs(size_dir, exist_ok=True)
    cooked = 0
    for bt in mechs:
        if only and bt.lower() not in only:
            continue
        glb = os.path.join(args.conversions, f"{bt}.glb")
        if not os.path.isfile(glb):
            continue
        g = GLTF2().load(glb)
        for im in (g.images or []):
            if not im.name:
                continue
            n = im.name.lower()
            # Cook albedo + AO (+ normal). All BC7 (the txmmgr KTX_PRIMARY
            # decoder accepts only BC7 vkFormat 145/146), homogeneous. blip atlas skipped.
            if "blip" in n or not any(k in n for k in ("alb", "amb", "nrm")):
                continue
            stem = safe_stem(im.name)                          # chrtxrmech_<...>-alb
            if stem is None:
                print(f"[ktx2] {bt}: SKIP unsafe image name {im.name!r}")
                continue
            png = os.path.join(tmp, stem + ".png")
            if not _inside(tmp, png):
                print(f"[ktx2] {bt}: SKIP {im.name!r} resolves outside {tmp}")
                continue
            open(png, "wb").write(img_png_bytes(g, im))
            ktx2 = os.path.join(tmp, stem + ".ktx2")
            if not cook_one_png(args.ktx, png, ktx2, os.path.join(tmp, stem + ".uastc.ktx2")):
                continue
            import shutil
            for d in (args.deploy, size_dir):
                dst = os.path.join(d, stem + ".ktx2")
                old_tga = os.path.join(d, stem + ".tga")
                if not (_inside(d, dst) and _inside(d, old_tga)):
                    print(f"[ktx2] {bt}: SKIP deploy of {stem} outside {d}")
                    continue
                shutil.copy2(ktx2, dst)
                if not args.keep_tga:
                    if os.path.isfile(old_tga):
                        os.remove(old_tga)
            cooked += 1
            print(f"[ktx2] {bt}: {stem}.ktx2 (full-res BC7)" + ("" if args.keep_tga else " (+removed .tga)"))
    print(f"\n[ktx2] done: {cooked} albedo(s) cooked to BC7 .ktx2")


if __name__ == "__main__":
    main()
