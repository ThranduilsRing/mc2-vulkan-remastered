"""Open an interactive console at the install root with gosFX tools on PATH."""
import os
from pathlib import Path
import subprocess
import sys

if __name__ == "__main__":
    root = Path(__file__).resolve().parent
    env = dict(os.environ, PATH=str(root) + os.pathsep + os.environ.get("PATH", ""))
    print("MC2 gosFX tools: mc2fx dump --full data/effects/mc2.fx", flush=True)
    shell = [os.environ.get("COMSPEC", "cmd.exe"), "/k"] if sys.platform == "win32" else [os.environ.get("SHELL", "/bin/sh")]
    # background-launch: allow owner-requested interactive shell
    raise SystemExit(subprocess.call(shell, cwd=root.parent, env=env))
