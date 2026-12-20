#!/usr/bin/env python3
"""ktx2_valid contract row: `ktx validate` over a fresh cook fixture (tracked tests/fixtures ktx2 are deliberately malformed, so not swept).

  py -3 tools/mc2texcook/check_ktx2_valid.py [--install DIR]   (DIR: sweep every *.ktx2 under it)

Fails closed when the ktx tool (KTX-Software 4.4.2) is missing.
"""
from __future__ import annotations

import argparse
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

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


ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools" / "mc2texcook"))
DEFAULT_KTX = "A:/Games/mc2-tools/ktx/ktx.exe"
INSTALL_HELP = ("ktx (KTX-Software v4.4.2) not found. Install the release from "
                "https://github.com/KhronosGroup/KTX-Software/releases/tag/v4.4.2 to "
                f"{DEFAULT_KTX} (Windows) or put `ktx` on PATH / set KTX_TOOL (Linux: KTX-Software-4.4.2-Linux-x86_64).")


def find_ktx() -> str | None:
    for c in (os.environ.get("KTX_TOOL"), DEFAULT_KTX):
        if c and Path(c).is_file():
            return c
    return shutil.which("ktx")


def fixture_files(tmp: Path) -> list[Path]:
    import mc2texcook
    from PIL import Image
    out = []
    for preset in ("albedo", "normal", "orm", "mask"):
        rgba, vk = mc2texcook._apply_preset(Image.new("RGBA", (16, 8), (200, 100, 50, 255)), preset)
        p = tmp / f"fixture_{preset}.ktx2"
        mc2texcook.write_ktx2(p, mc2texcook._generate_mips(rgba), vk)
        out.append(p)
    return out


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("--install", help="also validate every *.ktx2 under this directory")
    args = ap.parse_args()
    ktx = find_ktx()
    if not ktx:
        # 77 = HOST_INFRA: check-contracts.sh fails it on the PC and reports it INFRA (never PASS) only under MC2_HOST_INFRA_OK=1
        print("HOST_INFRA ktx2_valid: " + INSTALL_HELP)
        return 77
    files: list[Path] = []
    n_install = 0
    if args.install:
        root = Path(args.install)
        if not root.is_dir():
            print(f"ktx2_valid: --install {root} does not exist or is not a directory")
            return 1
        files += sorted(root.rglob("*.ktx2"))
        n_install = len(files)
        if not n_install:
            print(f"ktx2_valid: --install {root} contains no *.ktx2 files")
            return 1
    bad = 0
    bad_install = 0
    with tempfile.TemporaryDirectory(dir=os.environ.get("TMP") or None) as td:
        files += fixture_files(Path(td))
        for i, f in enumerate(files):
            r = subprocess.run([ktx, "validate", "--format", "mini-json", str(f)], capture_output=True, text=True, **_cc_kw(True))
            if r.returncode != 0:
                bad += 1
                bad_install += i < n_install
                print(f"INVALID {f}: {(r.stdout or r.stderr).strip()[:300]}")
    n_fix = len(files) - n_install
    print(f"ktx2_valid: install {n_install - bad_install}/{n_install}, fixtures {n_fix - (bad - bad_install)}/{n_fix}"
          f" ({len(files) - bad}/{len(files)} valid)")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
