"""Dev-only interactive launcher with stderr.log beside the executable."""
import os
from pathlib import Path
import runpy

if __name__ == "__main__":
    os.environ["MC2_LOG"] = "1"
    runpy.run_path(str(Path(__file__).with_name("run-mc2.py")), run_name="__main__")
