#!/usr/bin/env python3
"""Build claudewatch.exe with PyInstaller into A:/Games/mc2-ops/claudewatch/ (one exe + claudewatch.json naming the python the box tools run under).

  py -3 tools/claudewatch/build.py [--out DIR]
"""
import argparse, json, os, shutil, subprocess, sys, tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
OUT = "A:/Games/mc2-ops/claudewatch"  # drive-path: ok


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=OUT)
    a = ap.parse_args()
    work = tempfile.mkdtemp(prefix="claudewatch-build-")
    try:
        cmd = [sys.executable, "-m", "PyInstaller", "--noconfirm", "--onefile", "--console", "--name", "claudewatch", "--distpath", work + "/dist",
               "--workpath", work + "/work", "--specpath", work, "--paths", str(HERE.parent / "ops"), "--hidden-import", "win32timezone",
               "--hidden-import", "servicemanager", "--hidden-import", "win32ts", str(HERE / "claudewatch.py")]
        subprocess.run(cmd, check=True, stdin=subprocess.DEVNULL)  # background-launch: allow operator-run offline PyInstaller build; never launches the game
        os.makedirs(a.out, exist_ok=True)
        shutil.copy2(work + "/dist/claudewatch.exe", Path(a.out) / "claudewatch.exe")
        (Path(a.out) / "claudewatch.json").write_text(json.dumps({"python": sys.executable}, indent=1), encoding="utf-8")
        print(f"built {a.out}/claudewatch.exe (python for box tools: {sys.executable})")
    finally:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    main()
