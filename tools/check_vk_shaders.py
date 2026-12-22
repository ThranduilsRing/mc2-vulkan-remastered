#!/usr/bin/env python3
"""check_vk_shaders.py — VK-OFFLINE-PROOFS-1 SHADER COMPILE GATE.

Wraps the SAME SPIR-V compiler the build already uses (VULKAN-SHADER-TOOLCHAIN-1
in GameOS/gameos/CMakeLists.txt: glslangValidator -V, or glslc as fallback) over
every shaders/vulkan/*.{vert,frag,comp} file and stage-named Slang file, errors only.
Slang uses the shared bake helper (version, descriptors and GPU ABI checked). No CMake
configure/build needed.

Locates the compiler via (in order): --glslang / --glslc CLI flag, VULKAN_SDK
env var (Bin/bin subdir), PATH.

Usage:
    py -3 tools/check_vk_shaders.py
    py -3 tools/check_vk_shaders.py --shader-dir shaders/vulkan

Exit 0 = all shaders compiled clean. Exit 1 = at least one compile error
(printed verbatim from the compiler, file grouped). Exit 2 = no compiler found.
"""
import argparse
from importlib import metadata
from concurrent.futures import ThreadPoolExecutor
import os
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent / 'shader_offline_build'))
import glsl_compile
import slang_compile
import shader_cache


def default_jobs():
    # check-contracts.sh assigns its own share of the same budget.
    ops_jobs = Path("A:/Games/mc2-ops/JOBS")  # drive-path: ok PC contracts budget
    try:
        return int(os.environ.get("MC2_SHADER_JOBS") or ops_jobs.read_text().strip())
    except (OSError, ValueError):
        return min(6, os.cpu_count() or 1)


def find_compiler(explicit_glslang, explicit_glslc):
    if explicit_glslang:
        return ("glslang", explicit_glslang)
    if explicit_glslc:
        return ("glslc", explicit_glslc)
    sdk = os.environ.get("VULKAN_SDK")
    candidates = []
    if sdk:
        for sub in ("Bin", "bin"):
            candidates.append(os.path.join(sdk, sub, "glslangValidator.exe"))
            candidates.append(os.path.join(sdk, sub, "glslangValidator"))
    for c in candidates:
        if os.path.isfile(c):
            return ("glslang", c)
    p = shutil.which("glslangValidator")
    if p:
        return ("glslang", p)
    p = shutil.which("glslc")
    if p:
        return ("glslc", p)
    return (None, None)


def compile_one(kind, exe, src_path, defines=()):
    with tempfile.TemporaryDirectory() as td:
        spv = Path(td) / "out.spv"
        if src_path.endswith('.slang'):
            return slang_compile.bake(Path(src_path), spv)
        flags = ["-V", "--target-env", "vulkan1.2"] if kind == "glslang" else ["--target-env=vulkan1.2"]
        if Path(src_path).name == "hzb_cull.comp":
            flags.extend(["--target-env", "vulkan1.1"] if kind == "glslang" else ["--target-env=vulkan1.1"])
        flags.extend("-D" + define for define in defines)
        try:
            return glsl_compile.compile_glsl(exe, src_path, spv, flags)
        except (OSError, subprocess.SubprocessError) as error:
            return False, str(error)


def shader_names(shader_dir):
    return sorted(f for f in os.listdir(shader_dir)
                  if f.endswith(('.vert', '.frag', '.comp', '.vert.slang', '.frag.slang', '.comp.slang')))


def row_identity(repo):
    """All inputs outside the row manifest (resolved includes, compilers and pytest tools)."""
    if any(os.environ.get(key) for key in ("PYTEST_ADDOPTS", "PYTEST_PLUGINS")):
        raise ValueError("custom pytest invocation")
    directory = Path(repo) / "shaders/vulkan"
    names = shader_names(directory)
    if not names:
        raise ValueError("no stage shaders")
    tools = []
    if any(not name.endswith(".slang") for name in names):
        kind, exe = find_compiler(None, None)
        tools.append((kind, glsl_compile.compiler_id(exe)))
    if any(name.endswith(".slang") for name in names):
        tools.extend((slang_compile.compiler_id(slang_compile.find_slangc()),
                      shader_cache.tool_id(slang_compile.shader_common.find_tool("spirv-cross"), "--revision")))
    for name in ("spirv-opt", "spirv-dis"):
        tools.append(shader_cache.tool_id(slang_compile.shader_common.find_tool(name), "--version"))
    plugins = sorted((ep.name, ep.value, ep.dist.version) for ep in metadata.entry_points(group="pytest11"))
    return shader_cache.digest("vk-shaders-row", tools, metadata.version("pytest"), plugins,
                               os.environ.get("PYTEST_DISABLE_PLUGIN_AUTOLOAD"),
                               [slang_compile.source_key(directory / name) for name in names])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--shader-dir", default="shaders/vulkan")
    ap.add_argument("--glslang", help="explicit path to glslangValidator")
    ap.add_argument("--glslc", help="explicit path to glslc")
    ap.add_argument("--jobs", type=int, default=default_jobs())
    args = ap.parse_args()
    if args.jobs < 1:
        ap.error("--jobs must be positive")

    kind, exe = find_compiler(args.glslang, args.glslc)
    shader_dir = args.shader_dir
    if not os.path.isdir(shader_dir):
        print(f"check_vk_shaders: shader dir not found: {shader_dir}", file=sys.stderr)
        sys.exit(2)

    files = shader_names(shader_dir)
    if not files:
        print(f"check_vk_shaders: no stage shaders in {shader_dir}", file=sys.stderr)
        sys.exit(2)

    if not exe and any(not f.endswith('.slang') for f in files):
        print('check_vk_shaders: glslangValidator or glslc required', file=sys.stderr)
        sys.exit(2)

    def run_shader(fname):
        src = os.path.join(shader_dir, fname)
        ok, diagnostic = compile_one(kind, exe, src)
        if ok and fname == "water_geom.frag":
            ok, diagnostic = compile_one(kind, exe, src, ("WATER_EARLY_TESTS=1",))
            return fname, ok, diagnostic, 2
        return fname, ok, diagnostic, 1

    hit_kinds = ("slang-validated", "glsl-compile")
    hits_before = sum(shader_cache.hits(k) for k in hit_kinds)
    any_error = False
    checked = 0
    with ThreadPoolExecutor(max_workers=args.jobs) as pool:
        for fname, ok, diagnostic, count in pool.map(run_shader, files):
            checked += count
            if not ok:
                any_error = True
                print(f"FAIL {fname}")
                for line in diagnostic.splitlines():
                    print(f"    {line}")
    cached = sum(shader_cache.hits(k) for k in hit_kinds) - hits_before
    print(f"check_vk_shaders: {checked} shader variant(s), {cached} cache hit(s), "
          f"{checked - cached} cache miss(es), jobs={args.jobs}")

    if any_error:
        sys.exit(1)
    print("check_vk_shaders: PASS")
    sys.exit(0)


if __name__ == "__main__":
    main()
