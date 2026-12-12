"""Make `from smoke_lib.paths import SCIFI_OUTPUT_ROOT` resolve inside the game repository.

The generator was moved here from the game repo with its own `source/shim/smoke_lib` (rebuild.py puts it on the path).
Inside the repo, `scripts/smoke_lib` is the package that wins and no longer defines SCIFI_OUTPUT_ROOT, so the art modules
failed to import. Outputs go to the lane scratch (or the OS temp dir), never to the home folder.
"""
import os
import sys
import tempfile
from pathlib import Path

SOURCE = Path(__file__).resolve().parents[3]
os.environ.setdefault("MC2_SCIFI_OUTPUT_ROOT",
                      str(Path(os.environ.get("MC2_LANE_SCRATCH") or tempfile.gettempdir()) / "mc2-scifi-kit-out"))

REPO_SCRIPTS = SOURCE.parents[2] / "scripts"   # console_child, smoke_lib (only when inside the game repository)
if (REPO_SCRIPTS / "console_child.py").is_file() and str(REPO_SCRIPTS) not in sys.path:
    sys.path.insert(0, str(REPO_SCRIPTS))

try:
    import smoke_lib.paths as _paths
except ImportError:
    sys.path.insert(0, str(SOURCE / "shim"))
    import smoke_lib.paths as _paths
if not hasattr(_paths, "SCIFI_OUTPUT_ROOT"):
    _paths.SCIFI_OUTPUT_ROOT = os.environ["MC2_SCIFI_OUTPUT_ROOT"].replace("\\", "/")
