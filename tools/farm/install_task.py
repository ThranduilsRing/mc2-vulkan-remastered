"""Install and start the Windows farm runner's interactive logon task."""
import argparse
import os
from pathlib import Path
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts"))
import proc


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("python", nargs="?", default=str(Path(os.environ.get("LOCALAPPDATA", "")) / "Python/bin/python.exe"))
    args = parser.parse_args()
    if sys.platform != "win32":
        parser.error("This logon task requires Windows Task Scheduler")
    root = Path(os.environ.get("SystemDrive", "C:")) / "/mc2farm"
    command = f'"{args.python}" "{root / "runner.py"}" --root "{root}"'
    proc.run(["schtasks", "/create", "/f", "/tn", "MC2FarmRunner", "/sc", "ONLOGON",
              "/ru", f'{os.environ["COMPUTERNAME"]}\\{os.environ["USERNAME"]}', "/it", "/rl",
              "LIMITED", "/tr", command], check=True)
    return proc.run(["schtasks", "/run", "/tn", "MC2FarmRunner"]).returncode


if __name__ == "__main__":
    raise SystemExit(main())
