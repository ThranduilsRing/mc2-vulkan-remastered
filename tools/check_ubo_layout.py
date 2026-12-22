#!/usr/bin/env python3
"""check_ubo_layout.py — VK-OFFLINE-PROOFS-1 UBO LAYOUT LOCK.

Cross-checks the C++ island UBO mirror structs (the registry rows below) against the
GLSL std140 uniform block each shader declares, by:
  1. Computing std140 offsets from the GLSL block field list (independent
     recomputation, not trusting the shader's own `// off N` comments).
  2. Parsing the `// off N` comments the C++ struct ALREADY carries at every
     field (LOCKSTEP convention already used throughout this codebase).
  3. Diffing computed-GLSL-offset vs stated-C++-offset per matching field name.
     A field that only one side has fails (padding excepted), and so does a row that compared nothing.

This is intentionally "parse-lite": it does not build a full GLSL AST. It
understands the small set of std140-relevant types used in these shaders
(float, int, uint, vec2/3/4, mat4, and arrays of those). Anything else is
reported as UNKNOWN-TYPE (treated as a failure) rather than silently skipped.

Usage:
    py -3 tools/check_ubo_layout.py
    py -3 tools/check_ubo_layout.py --pair terrain

Exit 0 = all pairs' offsets match. Exit 1 = at least one mismatch (printed).
Exit 2 = parse/registry error.
"""
import argparse
import re
import sys

# (label, cpp_file, cpp_struct_name, glsl_file, glsl_block_name[, names[, tail]]); see check_pair for the last two.
REGISTRY = [
    # The terrain, color-prop, mech and legacy-shape frame blocks are not listed:
    # RenderCore/gpu_abi/Gpu*FrameUBO.h generates both the C++ offset asserts and the GLSL
    # block (tools/gpu_abi_gen.py --check).
    # Water island FS params (grew for the reflection port).
    ("waterfs", "GameOS/gameos/vulkan_water_island.h", "WaterFsParams",
     "shaders/vulkan/water_geom.frag.slang", "WaterFsParams"),
    ("waterfs_vert", "GameOS/gameos/vulkan_water_island.h", "WaterFsParams",
     "shaders/vulkan/water_geom.vert.slang", "WaterFsParams", None,
     # Only the fragment stage reads the haze inputs; the vertex stage declares the block up to `foam`.
     ("hazeColor", "hazeRange", "hazeHorizon", "hazeAtmoParams", "hazeAtmoSun", "hazeAtmoColor")),
    # The native fog pair reuses the subgraph's
    # shaders verbatim; its UBO PODs must stay byte-identical to those blocks.
    # The header is the one edge_fog.frag.slang includes.
    ("postfog_edge", "GameOS/gameos/gos_postprocess.h", "EdgeFogParams",
     "shaders/vulkan/include/fog_policy.slang", "EdgeFogParams"),
    ("postfog_oob", "GameOS/gameos/vulkan_post_fog_native.cpp", "FogOobParams",
     "shaders/vulkan/fog_oob.frag.slang", "FogOobParams"),
    ("postfog_valley", "GameOS/gameos/vulkan_post_fog_native.cpp", "ValleyFogParams",
     "shaders/vulkan/valley_fog.frag.slang", "ValleyFogParams"),
    # Native cloud-shadow + shoreline UBOs.
    ("screenfx_cloud", "GameOS/gameos/vulkan_post_screenfx_native.cpp", "ScreenFxCloudParams",
     "shaders/vulkan/cloud_shadow.frag.slang", "CloudFxParams"),
    ("screenfx_shore", "GameOS/gameos/vulkan_post_screenfx_native.cpp", "ScreenFxShoreParams",
     "shaders/vulkan/shoreline.frag.slang", "ShorelineFxParams", {"screenSize": "fxScreenSize", "timeSec": "fxTime"}),
    # UBO mirrors that previously had neither static_asserts
    # nor a registry row.
    ("watervs", "GameOS/gameos/vulkan_water_island.h", "WaterVsParams",
     "shaders/vulkan/water_geom.vert.slang", "WaterVsParams"),
    ("vfxvs", "GameOS/gameos/vulkan_vfx_island.cpp", "VfxVsParams",
     "shaders/vulkan/vfx_particle.vert.slang", "VfxVsParams"),
    ("shadow_live", "GameOS/gameos/vulkan_shadow_island_live.cpp", "ShadowFrameUBO",
     "shaders/vulkan/shadow_prop.vert.slang", "ShadowFrameUBO"),
]

STD140_BASE_ALIGN = {
    "float": 4, "int": 4, "int32_t": 4, "uint": 4, "uint32_t": 4, "bool": 4,
    "vec2": 8,
    "vec3": 16, "vec4": 16,
    "mat4": 16,
    # Native Slang spellings of the vec/mat types above (SLANG-CONVERT batch 04:
    # fog_oob/cloud_shadow declare plain Slang structs for ConstantBuffer).
    "float2": 8, "float3": 16, "float4": 16, "float4x4": 16,
}
STD140_BASE_SIZE = {
    "float": 4, "int": 4, "int32_t": 4, "uint": 4, "uint32_t": 4, "bool": 4,
    "vec2": 8,
    "vec3": 12, "vec4": 16,
    "mat4": 64,  # 4 columns * vec4(16B each), column-aligned to 16
    "float2": 8, "float3": 12, "float4": 16, "float4x4": 64,
}
# std140 array/struct rule: base alignment rounds up to 16B multiple. Arrays of
# scalars/vec2/vec3 also get element stride rounded to 16.
GLSL_DECL_RE = re.compile(r"^(mat4|vec4|vec3|vec2|float|int|uint|bool)\s+(.+)$")
# Slang struct members: HLSL types, with an optional `row_major` storage
# modifier (emits the same ColMajor SPIR-V storage/offsets as GLSL mat4).
SLANG_DECL_RE = re.compile(r"^(float4x4|float4|float3|float2|float|int|uint|bool)\s+(.+)$")
GLSL_DECLARATOR_RE = re.compile(r"^(\w+)(\[(\d+)\])?$")
CPP_FIELD_RE = re.compile(
    r"^\s*(float|int|int32_t|uint32_t|uint64_t)\s+(\w+)(\[(\d+)\])?(\[(\d+)\])?\s*;\s*(//.*)?$")
CPP_OFFSET_IN_COMMENT_RE = re.compile(r"off\s*(\d+)")
# `int32_t _pad0, _pad1, _pad2;`: a line that declares padding only needs no stated offset.
CPP_PAD_LINE_RE = re.compile(r"^\w+\s+\w*pad\w*(\[\d+\])*(\s*,\s*\w*pad\w*(\[\d+\])*)*\s*;$", re.I)


def is_pad(name):
    return "pad" in name.lower()


def round_up(x, align):
    return ((x + align - 1) // align) * align


def parse_glsl_block(path, block_name):
    with open(path, "r", encoding="utf-8") as f:
        text = f.read()
    m = re.search(r"uniform\s+" + re.escape(block_name) + r"\s*\{", text)
    decl_re = GLSL_DECL_RE
    strict_types = True
    if not m:
        # Native Slang form (SLANG-CONVERT): `struct <Block> { ... };` feeding a
        # ConstantBuffer<>. Same std140 member list, HLSL type spellings.
        m = re.search(r"struct\s+" + re.escape(block_name) + r"\s*\{", text)
        decl_re = SLANG_DECL_RE
        strict_types = False
    if not m:
        return None
    start = m.end()
    depth = 1
    i = start
    while depth > 0 and i < len(text):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
        i += 1
    body = text[start:i - 1]

    # Statement-based, not line-based: a line may declare several members
    # (`float tintRockR; float tintRockG;`) or a comma list (`float a, b, c;`), and
    # std140 offsets advance for every one of them.
    body = re.sub(r"/\*.*?\*/", "", body, flags=re.S)
    body = re.sub(r"//.*", "", body)
    body = "\n".join(l for l in body.splitlines() if not l.lstrip().startswith("#"))
    fields = []
    offset = 0
    for stmt in body.split(";"):
        stmt = " ".join(stmt.split())
        if not stmt:
            continue
        if not strict_types and stmt.startswith("row_major "):
            stmt = stmt[len("row_major "):]
        mm = decl_re.match(stmt)
        if not mm:
            raise ValueError(f"UNKNOWN-TYPE/unparsed std140 member {stmt!r} in {block_name} ({path})")
        typ, declarators = mm.groups()
        for decl in declarators.split(","):
            dm = GLSL_DECLARATOR_RE.match(decl.strip())
            if not dm:
                raise ValueError(f"unparsed declarator {decl.strip()!r} in {block_name} ({path})")
            name, _, arrcount = dm.groups()
            align = STD140_BASE_ALIGN[typ]
            size = STD140_BASE_SIZE[typ]
            if arrcount:
                # array element stride rounds up to 16B in std140
                align = 16
                size = round_up(size, 16) * int(arrcount)
            offset = round_up(offset, align)
            fields.append((name, offset))
            offset += size
    return fields


def parse_cpp_struct(path, struct_name):
    with open(path, "r", encoding="utf-8") as f:
        text = f.read()
    m = re.search(r"struct\s+(?:alignas\([^)]*\)\s+)?" + re.escape(struct_name) + r"\s*\{", text)
    if not m:
        return None
    start = m.end()
    depth = 1
    i = start
    while depth > 0 and i < len(text):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
        i += 1
    body = text[start:i - 1]

    body = re.sub(r"/\*.*?\*/", "", body, flags=re.S)

    fields = []
    for line in body.splitlines():
        line = line.strip()
        code = line.partition("//")[0].strip()
        if not code or (CPP_PAD_LINE_RE.match(code) and not CPP_OFFSET_IN_COMMENT_RE.search(line)):
            continue
        mm = CPP_FIELD_RE.match(line)
        offm = CPP_OFFSET_IN_COMMENT_RE.search(mm.group(7) or "") if mm else None
        if not offm:   # skipping it would leave the field out of the check without a word
            raise ValueError(f"C++ member {code!r} of {struct_name} ({path}) cannot be cross-checked: one known type and one name "
                             "per line, with its `// off N`")
        fields.append((mm.group(2), int(offm.group(1))))
    return fields


def check_pair(label, cpp_file, cpp_struct, glsl_file, glsl_block, names=None, tail=()):
    """-> (exit code, lines). Every field of either side is compared or named as a problem; only padding may be on one side.

    names: {C++ field: shader member} where the two are spelled differently. tail: C++ fields behind the last member that this shader stage
    declares (it reads a prefix of the block). An entry that no longer fits the struct or the shader is a problem too."""
    names = names or {}
    try:
        glsl_fields = parse_glsl_block(glsl_file, glsl_block)
        cpp_fields = parse_cpp_struct(cpp_file, cpp_struct)
    except ValueError as e:
        return 2, [f"[{label}] {e}"]
    if glsl_fields is None:
        return 2, [f"[{label}] GLSL block '{glsl_block}' not found in {glsl_file}"]
    if cpp_fields is None:
        return 2, [f"[{label}] C++ struct '{cpp_struct}' not found in {cpp_file}"]

    glsl_map = dict(glsl_fields)
    cpp_map = dict(cpp_fields)
    shader_name = {name: names.get(name, name) for name in cpp_map}
    shader_end = max(glsl_map.values(), default=-1)
    compared, problems = [], []
    for name, cpp_off in cpp_map.items():
        glsl_off = glsl_map.get(shader_name[name])
        if glsl_off is not None:
            compared.append(name)
            if glsl_off != cpp_off:
                problems.append(f"  {name}: GLSL(computed)={glsl_off} C++(stated)={cpp_off}")
            if name in tail:
                problems.append(f"  {name}: the row calls it a field that the shader does not declare, but the shader declares it")
        elif not is_pad(name) and not (name in tail and cpp_off > shader_end):
            problems.append(f"  {name}: C++(stated)={cpp_off}, not in the shader block")
    problems += [f"  {name}: GLSL(computed)={off}, not in the C++ struct" for name, off in glsl_map.items()
                 if name not in shader_name.values() and not is_pad(name)]
    problems += [f"  {name}: the registry row names it, the C++ struct has no such field" for name in (*names, *tail) if name not in cpp_map]
    if all(is_pad(name) for name in compared):
        problems.append("  the row compared nothing")
    if problems:
        return 1, [f"[{label}] LAYOUT MISMATCH:"] + problems
    return 0, [f"[{label}] OK ({len(compared)} cross-checked fields, "
               f"{cpp_file}::{cpp_struct} vs {glsl_file}::{glsl_block})"]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pair", help="restrict to one registry label (e.g. terrain)")
    args = ap.parse_args()

    entries = [e for e in REGISTRY if not args.pair or e[0] == args.pair]
    if not entries:
        print(f"no registry entry named {args.pair!r}", file=sys.stderr)
        sys.exit(2)

    worst = 0
    for entry in entries:
        code, lines = check_pair(*entry)
        for l in lines:
            print(l)
        worst = max(worst, code)
    sys.exit(worst)


if __name__ == "__main__":
    main()
