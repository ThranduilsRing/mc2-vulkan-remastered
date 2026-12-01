"""Import a community campaign beside this launcher."""
from pathlib import Path
import subprocess
import sys


def main():
    root = Path(__file__).resolve().parent
    args = sys.argv[1:] or [input("Paste the campaign ZIP or folder path: ").strip('"')]
    # background-launch: allow interactive importer; retains the owner's console
    return subprocess.call([sys.executable, str(root / "tools/import_campaign.py"), *args, "--deploy", str(root)])


if __name__ == "__main__":
    raise SystemExit(main())
