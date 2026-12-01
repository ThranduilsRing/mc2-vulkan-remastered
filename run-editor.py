"""Interactive editor launcher; agent shells must use run_editor_smoke.py."""
import os
from pathlib import Path
import subprocess
import sys


def main():
    if os.environ.get("CLAUDECODE"):
        print("Refusing editor focus from an agent shell; use scripts/run_editor_smoke.py.", file=sys.stderr)
        return 3
    root = Path(__file__).resolve().parent
    os.environ["MC2_EDITOR_TRACE"] = "1"
    exe = "Mission Editor.exe" if sys.platform == "win32" else "Mission Editor"
    with (root / "editor-stderr.log").open("w") as log:
        # background-launch: allow interactive owner editor; agents use run_editor_smoke.py
        return subprocess.call([str(root / exe), *sys.argv[1:]], cwd=root, stderr=log)


if __name__ == "__main__":
    raise SystemExit(main())
