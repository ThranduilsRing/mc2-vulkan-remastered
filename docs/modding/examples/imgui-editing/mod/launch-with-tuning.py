"""Interactive launcher for an installed imgui-tuning-demo mod."""
import os
from pathlib import Path
import subprocess
import sys

if __name__ == "__main__":
    root = Path(__file__).resolve().parent
    os.environ["MC2_ACTIVE_MOD"] = "imgui-tuning-demo"
    os.environ["MC2_VISUAL_TUNING_FILE"] = str(root / "data/visual_tuning.json")
    exe = root.parents[1] / ("mc2.exe" if sys.platform == "win32" else "mc2")
    # background-launch: allow interactive mod example; agents use run_smoke.py
    raise SystemExit(subprocess.call([str(exe), *sys.argv[1:]]))
