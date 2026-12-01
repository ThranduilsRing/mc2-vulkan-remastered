"""Interactive tool launcher from the install's tools directory."""
from pathlib import Path
import subprocess
import sys

if __name__ == "__main__":
    root = Path(__file__).resolve().parent
    exe = root / ("mc2fx_preview.exe" if sys.platform == "win32" else "mc2fx_preview")
    # background-launch: allow interactive authoring tool; never run by unattended agents
    raise SystemExit(subprocess.call([str(exe), *["data/effects/mc2.fx", *sys.argv[1:]]], cwd=root.parent))
