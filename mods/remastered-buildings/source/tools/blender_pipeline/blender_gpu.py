"""Cycles device choice for the generator, standalone.

blend.py calls apply(scene) inside Blender. Default: render on the CPU, which works on every machine (the slowest
step is the texture bake; plan on minutes per building, not seconds).
  BLENDER_CYCLES_DEVICE=GPU   use whatever GPU Cycles preferences already enable
  MC2_USE_REPO_GPU=1 + MC2_REPO=<checkout>  delegate to that checkout's tools/blender_pipeline/blender_gpu.py (the project's own
                              "second GPU only" routing; rebuild.py sets this when --repo is given)
"""
import importlib.util
import os
from pathlib import Path


def apply(scene=None):
    repo = os.environ.get("MC2_REPO") if os.environ.get("MC2_USE_REPO_GPU") == "1" else None
    real = Path(repo) / "tools" / "blender_pipeline" / "blender_gpu.py" if repo else None
    if real and real.is_file():
        spec = importlib.util.spec_from_file_location("mc2_repo_blender_gpu", real)
        mod = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(mod)
        return mod.apply(scene)
    if scene is not None:
        scene.cycles.device = "GPU" if os.environ.get("BLENDER_CYCLES_DEVICE", "CPU").upper() == "GPU" else "CPU"
    return "shim"
