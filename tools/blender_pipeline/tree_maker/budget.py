"""Check a tree package against its preset, measuring the GLBs and PNGs on disk."""
import argparse
import hashlib
import json
import re
import struct
import zlib
from pathlib import Path

HERE = Path(__file__).resolve().parent


def check_schema(value, schema, path):
    # Only the keywords used by preset.schema.json are needed; works in stock Python.
    types = {"integer": (int,), "number": (float, int), "object": (dict,), "array": (list,), "string": (str,)}
    if "type" in schema and type(value) not in types[schema["type"]]:
        raise ValueError(f"{path}: expected {schema['type']}")
    if "enum" in schema and value not in schema["enum"]:
        raise ValueError(f"{path}: expected one of {schema['enum']}")
    if "minimum" in schema and not schema["minimum"] <= value <= schema["maximum"]:
        raise ValueError(f"{path}: outside allowed range")
    if "pattern" in schema and not re.fullmatch(schema["pattern"], value):
        raise ValueError(f"{path}: invalid identifier")
    if "properties" in schema:
        if set(value) != set(schema["properties"]):
            raise ValueError(f"{path}: expected exactly {list(schema['properties'])}")
        for key, item in value.items():
            check_schema(item, schema["properties"][key], f"{path}.{key}")
    if "items" in schema:
        if not schema["minItems"] <= len(value) <= schema["maxItems"]:
            raise ValueError(f"{path}: wrong array length")
        for i, item in enumerate(value):
            check_schema(item, schema["items"], f"{path}[{i}]")


def validate_preset(cfg):
    check_schema(cfg, json.loads((HERE/"preset.schema.json").read_text()), "preset")
    counts = cfg["target_triangles"]
    if counts[-1] != 4 or any(b >= a for a, b in zip(counts, counts[1:])):
        raise ValueError("Specify descending triangle budgets ending with 4 for the crossed cards")


def png_size(data):
    if len(data) < 33 or data[:8] != b"\x89PNG\r\n\x1a\n" or data[12:16] != b"IHDR":
        raise ValueError("Expected PNG IHDR")
    dims = list(struct.unpack_from(">II", data, 16))
    i = 8
    while i+12 <= len(data):
        length, kind = struct.unpack_from(">I4s", data, i)
        end = i+8+length
        if end+4 > len(data) or zlib.crc32(data[i+4:end]) != struct.unpack_from(">I", data, end)[0]:
            raise ValueError("Corrupt PNG chunk")
        i = end+4
        if kind == b"IEND" and length == 0 and i == len(data):
            return dims
    raise ValueError("Incomplete PNG")


def glb_stats(data, allowed_sizes):
    if len(data) < 28 or struct.unpack_from("<4sII", data) != (b"glTF", 2, len(data)):
        raise ValueError("Invalid GLB header")
    jl, jt = struct.unpack_from("<I4s", data, 12)
    if jt != b"JSON" or 28+jl > len(data):
        raise ValueError("Invalid GLB JSON")
    doc = json.loads(data[20:20+jl])
    n, bt = struct.unpack_from("<I4s", data, 20+jl)
    binary = memoryview(data)[28+jl:]
    if bt != b"BIN\x00" or len(binary) != n:
        raise ValueError("Invalid embedded GLB buffer")
    if len(doc["buffers"]) != 1 or "uri" in doc["buffers"][0]:
        raise ValueError("Expected one embedded buffer")

    def view(i):
        v = doc["bufferViews"][i]
        start = v.get("byteOffset", 0)
        end = start+v["byteLength"]
        if v["buffer"] != 0 or not 0 <= start < end <= n:
            raise ValueError("GLB buffer view out of bounds")
        return binary[start:end]
    tris = 0
    for node in doc["nodes"]:
        if "mesh" not in node:
            continue
        for p in doc["meshes"][node["mesh"]]["primitives"]:
            ix = doc["accessors"][p["indices"]]
            count = ix["count"]
            component_size = {5121: 1, 5123: 2, 5125: 4}.get(ix["componentType"], 0)
            if (p.get("mode", 4) != 4 or ix["type"] != "SCALAR" or count <= 0 or count % 3
                    or not component_size or ix.get("byteOffset", 0)+count*component_size > len(view(ix["bufferView"]))):
                raise ValueError("Invalid indexed triangle primitive")
            tris += count//3
    embedded = []
    for img in doc.get("images", []):
        dims = png_size(view(img["bufferView"]))
        if dims[0] != dims[1] or dims[0] not in allowed_sizes:
            raise ValueError(f"Embedded texture dimensions {dims} exceed preset")
        embedded.append(dims)
    if not embedded or not tris:
        raise ValueError("GLB has no textured triangles")
    return tris, embedded


def inspect_package(root, cfg):
    validate_preset(cfg)
    root = Path(root).resolve()
    textures, lods = [], []
    expected = set()

    def read(relative):
        path = (root/relative).resolve()
        if not path.is_relative_to(root):
            raise ValueError(f"Path escapes package: {relative}")
        data = path.read_bytes()
        expected.add(relative)
        return data, dict(path=relative, bytes=len(data), sha256=hashlib.sha256(data).hexdigest())
    sizes = cfg["texture_sizes"]
    maps = []
    for group in ("bark", "leaf"):
        size = sizes[group]
        while size:
            maps.extend((f"textures/{group}_{channel}_{size}.png", size)
                        for channel in ("albedo", "normal", "opacity"))
            size //= 2
    for i in range(2):
        size = sizes["far"]
        while size:
            stem = f"textures/far_view{i}"
            maps.append((f"{stem}.png" if size == sizes["far"] else f"{stem}_{size}.png", size))
            maps.append((f"{stem}_opacity_{size}.png", size))
            size //= 2
    for name, size in maps:
        data, info = read(name)
        if png_size(data) != [size, size]:
            raise ValueError(f"{name}: expected {size} square pixels")
        textures.append(dict(**info, width=size, height=size))
    for i, budget in enumerate(cfg["target_triangles"]):
        data, info = read(f"lod{i}.glb")
        allowed = {sizes["far"]} if i == 3 else {sizes["bark"] >> i, sizes["leaf"] >> i}
        tris, embedded = glb_stats(data, allowed)
        if tris > budget or (i == 3 and tris != 4) or (i and tris >= lods[-1]["triangles"]):
            raise ValueError(f"lod{i} has {tris} triangles, expected descending LODs within budget {budget}")
        lods.append(dict(**info, triangles=tris, budget=budget, embedded_textures=embedded))
    actual = {p.relative_to(root).as_posix() for p in root.rglob("*") if p.is_file()}
    extra = actual - expected - {"manifest.json"}
    if extra:
        raise ValueError(f"Unexpected package assets: {sorted(extra)}")
    total = sum(a["bytes"] for a in [*textures, *lods])
    if total > cfg["max_bytes"]:
        raise ValueError(f"{total} asset bytes exceed budget {cfg['max_bytes']}")
    return dict(schema_version=1, preset=cfg, lods=lods, textures=textures, asset_bytes=total)


def verify(root, preset=None):
    manifest = json.loads((root/"manifest.json").read_text(encoding="utf-8"))
    actual = inspect_package(root, preset if preset is not None else manifest["preset"])
    if actual != manifest:
        raise ValueError("Manifest differs from measured asset files or supplied preset")
    return actual


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("package", type=Path)
    ap.add_argument("--preset", type=Path)
    args = ap.parse_args()
    try:
        m = verify(args.package, json.loads(args.preset.read_text()) if args.preset else None)
    except (KeyError, ValueError, OSError, IndexError, struct.error) as exc:
        ap.exit(1, f"FAIL: {exc}\n")
    print(f"PASS {m['preset']['species']}: {[a['triangles'] for a in m['lods']]}, {m['asset_bytes']} asset bytes")
