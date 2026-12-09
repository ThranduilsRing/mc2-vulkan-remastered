"""Run one of the generator's commands with the right import paths.

Usage (from a Command Prompt, repository checkout of MC2 Vulkan Remaster at --repo):
    py -3 rebuild.py --repo <mc2 checkout> bake smallfueltank --output-root <dir>
Everything after the options is passed to tools/scifi_kit/art/intent_run.py (bake | check | ...).
"""
import argparse
import os
import subprocess
import sys
from pathlib import Path

here = Path(__file__).resolve().parent
ap = argparse.ArgumentParser(add_help=False)
ap.add_argument("--repo", required=True, help="MC2 Vulkan Remaster source checkout (provides console_child, blender_runner, content_pipeline)")
ap.add_argument("--script", default="tools/scifi_kit/art/intent_run.py")
args, rest = ap.parse_known_args()
repo = Path(args.repo).resolve()
paths = [here / "shim", here, repo, repo / "scripts", repo / "tools" / "blender_pipeline", here / "tools" / "scifi_kit" / "art", here / "tools" / "scifi_kit"]
env = dict(os.environ, MC2_REPO=str(repo), PYTHONPATH=os.pathsep.join(str(p) for p in paths))
sys.exit(subprocess.call([sys.executable, str(here / args.script), *rest], env=env))
