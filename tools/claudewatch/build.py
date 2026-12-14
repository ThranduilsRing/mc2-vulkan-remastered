#!/usr/bin/env python3
"""Build claudewatch.exe with PyInstaller into A:/Games/mc2-ops/claudewatch/ (one exe + claudewatch.json naming the python the box tools run under).

  py -3 tools/claudewatch/build.py [--out DIR]
"""
import argparse, json, os, shutil, subprocess, sys, tempfile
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


HERE = Path(__file__).resolve().parent
SVC_KEY = "C:/ProgramData/claudewatch/mc2farm_ed25519"  # drive-path: ok system service key location under ProgramData (read-only reference, nothing written)
OUT = "A:/Games/mc2-ops/claudewatch"  # drive-path: ok


#: The service runs as SYSTEM, which does not own the repo checkouts: without these every `git fetch` exits 128 ("dubious ownership") and main_red goes
#: UNVERIFIED. A rebuild used to rewrite claudewatch.json without them (12-10 hand-added, dropped by the next build).
GIT_SAFE_ENV = {"GIT_CONFIG_COUNT": "1", "GIT_CONFIG_KEY_0": "safe.directory", "GIT_CONFIG_VALUE_0": "*"}


def make_config(python, existing=None, key_exists=False):
    """claudewatch.json content: the pinned env (MC2_WD_MAIN, the box key when present, GIT_SAFE_ENV) over whatever the existing file already carried,
    so a hand-added setting survives a rebuild."""
    cfg = dict(existing or {})
    env = dict(cfg.get("env") or {})
    env["MC2_WD_MAIN"] = "A:/Games/mc2-maintools"  # drive-path: ok
    if key_exists:   # the SYSTEM-only key copy: a rebuild must not drop it
        env["MC2_BOX_KEY"] = SVC_KEY
    env.update(GIT_SAFE_ENV)
    cfg.update(python=python, env=env)
    return cfg


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=OUT)
    a = ap.parse_args()
    work = tempfile.mkdtemp(prefix="claudewatch-build-")
    try:
        cmd = [sys.executable, "-m", "PyInstaller", "--noconfirm", "--onefile", "--console", "--name", "claudewatch", "--distpath", work + "/dist",
               "--workpath", work + "/work", "--specpath", work, "--paths", str(HERE.parent / "ops"), "--hidden-import", "win32timezone",
               "--hidden-import", "servicemanager", "--hidden-import", "win32ts", "--hidden-import", "dispatch", "--hidden-import", "farm_feeder", "--hidden-import", "usage_watch", "--hidden-import", "merge_latency", str(HERE / "claudewatch.py")]
        subprocess.run(cmd, check=True, stdin=subprocess.DEVNULL, **_cc_kw(True))  # background-launch: allow operator-run offline PyInstaller build; never launches the game
        os.makedirs(a.out, exist_ok=True)
        shutil.copy2(work + "/dist/claudewatch.exe", Path(a.out) / "claudewatch.exe")
        cfg_path = Path(a.out) / "claudewatch.json"
        try:
            existing = json.loads(cfg_path.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            existing = {}
        cfg = make_config(sys.executable, existing, Path(SVC_KEY).exists())
        cfg_path.write_text(json.dumps(cfg, indent=1), encoding="utf-8")
        print(f"built {a.out}/claudewatch.exe (python for box tools: {sys.executable})")
    finally:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    main()
