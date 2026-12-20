"""Dev-only interactive launcher; unattended runs use scripts/run_smoke.py."""
import os
from pathlib import Path
import subprocess
import sys


def main():
    root = Path(__file__).resolve().parent
    exe = root / ("mc2.exe" if sys.platform == "win32" else "mc2")
    if os.environ.get("MC2_WINDOW_OFFSCREEN"):
        os.environ["MC2_NO_CURSOR_GRAB"] = "1"
    if os.environ.get("MC2_LOG") == "1":
        with (root / "stderr.log").open("w") as log:
            # background-launch: allow interactive owner launcher; agents use run_smoke.py
            return subprocess.call([str(exe), *sys.argv[1:]], cwd=root, stderr=log)
    # background-launch: allow interactive owner launcher; agents use run_smoke.py
    return subprocess.call([str(exe), *sys.argv[1:]], cwd=root)


if __name__ == "__main__":
    raise SystemExit(main())
