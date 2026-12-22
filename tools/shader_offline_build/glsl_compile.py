"""Compile GLSL or HLSL to SPIR-V with the cache shared by CMake and the gate."""

import argparse
from pathlib import Path
import subprocess
import sys

import slang_compile  # shares the conservative include resolver
import shader_cache


def compiler_id(exe):
    return shader_cache.tool_id(exe, "--version", sidecars=(
        "glslang.dll", "glslang-default-resource-limits.dll", "SPIRV.dll",
        "libglslang.so", "libshaderc_shared.so",
    ))


def compile_glsl(exe, src, out, flags, include_dirs=(), *, source_name=None):
    src, out = Path(src), Path(out)
    include_dirs = tuple(Path(d).resolve() for d in include_dirs)
    key = None
    if shader_cache.cache_dir() is not None:
        try:
            key = shader_cache.digest("glsl-compile", compiler_id(exe), slang_compile.source_key(src, include_dirs, source_name=source_name), flags)
        except (OSError, ValueError, subprocess.SubprocessError):
            pass
    includes = ["-I" + str(directory) for directory in include_dirs]
    return shader_cache.compile_spirv("glsl-compile", key, [exe, *flags, *includes, str(src), "-o", str(out)], out,
                                      portable_paths=(src, out))


def compile_hlsl(exe, src, out, flags):
    src, out = Path(src), Path(out)
    key = None
    if shader_cache.cache_dir() is not None:
        try:
            tool = shader_cache.tool_id(exe, "--version", sidecars=("dxcompiler.dll", "dxil.dll", "libdxcompiler.so"))
            # CMAA2's VA-framework header is behind an opt-in define absent from the standalone bake.
            inactive = ("MagicMacrosMagicFile.h",) if src.name == "CMAA2.hlsl" and not any(
                "VA_COMPILED_AS_SHADER_CODE" in flag for flag in flags) else ()
            source = slang_compile.source_key(src, inactive_includes=inactive)
            key = shader_cache.digest("dxc-spirv", tool, source, flags)
        except (OSError, ValueError, subprocess.SubprocessError):
            pass
    return shader_cache.compile_spirv("dxc-spirv", key, [exe, *flags, str(src), "-Fo", str(out)], out,
                                      portable_paths=(src, out))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dxc", action="store_true")
    parser.add_argument("exe")
    parser.add_argument("src")
    parser.add_argument("out")
    parser.add_argument("flags", nargs=argparse.REMAINDER)
    args = parser.parse_args()
    try:
        compile_shader = compile_hlsl if args.dxc else compile_glsl
        ok, diagnostic = compile_shader(args.exe, args.src, args.out, args.flags)
    except (OSError, subprocess.SubprocessError) as error:
        ok, diagnostic = False, str(error)
    if diagnostic:
        print(diagnostic)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
