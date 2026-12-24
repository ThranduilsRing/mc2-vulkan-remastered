"""mw4_convert readers on synthetic bytes only (no game data): VBD/LZW, ERF shapes, armature, heights."""
from __future__ import annotations

import random
import struct
import sys
from pathlib import Path

import numpy as np
import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))
from tools.mw4_convert import armature, erf, heights, vbd  # noqa: E402

BS = chr(92)


def build_vbd(items):
    """items: [(name, raw_bytes, size)]; len(raw) == size means stored."""
    body = b""
    ents = []
    for name, raw, size in items:
        ents.append((name, len(body), len(raw), size))
        body += raw
    d = b""
    for name, off, packed, size in ents:
        nb = name.encode("latin-1")
        d += struct.pack("<QIIIHB", 0, size, packed, off, 1, len(nb)) + nb
    dir_end = 20 + len(d)
    return b"#VBD" + struct.pack("<IIIHH", 4, 0x3F, dir_end, len(items), len(items)) + d + body


def pack_codes(codes):
    acc = nbits = 0
    out = bytearray()
    for code, width in codes:
        acc |= code << nbits
        nbits += width
        while nbits >= 8:
            out.append(acc & 255)
            acc >>= 8
            nbits -= 8
    if nbits:
        out.append(acc & 255)
    return bytes(out)


# ---- VBD / LZW ----

def test_directory_and_stored_entry():
    payload = b"hello world"
    name = "a" + BS + "b.txt"
    v = vbd.Vbd(build_vbd([(name, payload, len(payload))]))
    assert [e.name for e in v.entries] == [name]
    assert v.read(name.upper()) == payload


def test_lzw_clear_midstream():
    # clear, A, B, 258(AB), clear (width resets), C, end
    stream = pack_codes([(256, 9), (65, 9), (66, 9), (258, 9), (256, 9), (67, 9), (257, 9)])
    assert vbd.lzw_decode(stream, 5) == b"ABABC"


@pytest.mark.parametrize("n", [100, 700, 3000, 20000])
def test_lzw_roundtrip_with_width_change(n):
    rnd = random.Random(n)
    data = bytes(rnd.choice(b"abcdefgh") if i % 5 else rnd.randrange(256) for i in range(n))
    enc = vbd.lzw_encode(data)
    assert vbd.lzw_decode(enc, n) == data
    v = vbd.Vbd(build_vbd([("x", enc, n)]))
    assert v.read("x") == data


def test_lzw_nine_to_ten_bit_boundary_is_used():
    # more than 254 table entries force a 10-bit code, so the stream cannot decode at fixed 9 bits
    data = bytes((i * 7 + (i >> 3)) & 255 for i in range(2000))
    enc = vbd.lzw_encode(data)
    assert len(enc) * 8 > 9 * 512
    assert vbd.lzw_decode(enc, len(data)) == data


def test_truncated_and_oversized_refused():
    data = bytes(range(200)) * 5
    enc = vbd.lzw_encode(data)
    with pytest.raises(vbd.VbdError):
        vbd.lzw_decode(enc[: len(enc) // 2], len(data))
    with pytest.raises(vbd.VbdError):
        vbd.lzw_decode(enc, len(data) - 1)  # output exceeds the listed size
    with pytest.raises(vbd.VbdError):
        vbd.lzw_decode(enc, vbd.MAX_ENTRY + 1)
    good = build_vbd([("x", enc, len(data))])
    with pytest.raises(vbd.VbdError):
        vbd.Vbd(good[:-5])  # entry runs past the file
    with pytest.raises(vbd.VbdError):
        vbd.Vbd(good[:30])
    with pytest.raises(vbd.VbdError):
        vbd.lzw_decode(pack_codes([(256, 9), (400, 9), (257, 9)]), 1)  # code beyond the table


@pytest.mark.parametrize("marker", [b"secure", b"mektek"])
def test_encrypted_markers_skipped_before_decompression(marker):
    raw = marker + bytes(range(50))
    v = vbd.Vbd(build_vbd([("m.erf", raw, 5000)]))  # packed < size would otherwise try to decode
    r = v.read("m.erf")
    assert isinstance(r, vbd.Encrypted) and r.marker == marker.decode()


# ---- ERF ----

def prim66(nv=3, tex="tex", tris=((0, 1, 2),)):
    d = struct.pack("<II", erf.CLS_MECH, nv)
    d += b"".join(struct.pack("<3f", i, i * 2, i * 3) for i in range(nv))
    d += struct.pack("<I", nv) + b"".join(struct.pack("<2f", i * 0.25, 0.5) for i in range(nv))
    d += bytes(25) + struct.pack("<I", len(tex)) + tex.encode() + bytes(5)
    idx = bytes(i for t in tris for i in t)
    d += struct.pack("<I", len(idx)) + idx + struct.pack("<I", len(tris))
    d += b"".join(struct.pack("<4f", 0, 1, 0, 0) for _ in tris)
    d += struct.pack("<II", 0, nv) + b"".join(struct.pack("<3f", 0, 1, 0) for _ in range(nv))
    return d


def mech_file(levels, node=erf.NODE_LEVELS, extra=b""):
    out = b"#FRE" + struct.pack("<II", 14, node) + bytes(8) + b"#RLM" + struct.pack("<I", 18)
    for k, (near, far, prims) in enumerate(levels):
        body = struct.pack("<IB", erf.SHAPE_LIST, len(prims)) + b"".join(prims)
        if k > 0 or node == erf.NODE_LEVELS:
            out += struct.pack("<ff", near, far)
        out += struct.pack("<I", len(body)) + body
    return out + extra


def test_class_66_two_detail_levels_exact():
    f = mech_file([(0.0, 400.0, [prim66(4, "a")]), (400.0, 1e6, [prim66(3, "b"), prim66(3, "c")])])
    s = erf.parse_mech_part(f)
    assert [(n, fa, len(p)) for n, fa, p in s.levels] == [(0.0, 400.0, 1), (400.0, 1e6, 2)]
    assert s.levels[0][2][0].texture == "a" and len(s.levels[0][2][0].verts) == 12
    assert s.levels[1][2][1].normals == (0, 1, 0) * 3


def test_class_66_must_end_on_last_byte():
    f = mech_file([(0.0, 1.0, [prim66()])])
    with pytest.raises(erf.ErfError):
        erf.parse_mech_part(f + b"\0\0\0\0")
    with pytest.raises(erf.ErfError):
        erf.parse_mech_part(f[:-1])


def test_class_66_bad_counts_refused():
    bad = bytearray(prim66())
    struct.pack_into("<I", bad, 4, 0x7FFFFFFF)
    with pytest.raises(erf.ErfError):
        erf.parse_mech_part(mech_file([(0.0, 1.0, [bytes(bad)])]))
    with pytest.raises(erf.ErfError):  # triangle index beyond the vertex count
        erf.parse_mech_part(mech_file([(0.0, 1.0, [prim66(3, "t", ((0, 1, 5),))])]))


def prim68(verts, tris, tex="t", cls=erf.CLS_TERRAIN):
    d = struct.pack("<II", cls, len(verts))
    d += b"".join(struct.pack("<3f", *v) for v in verts) + struct.pack("<I", 0)
    d += bytes(25) + struct.pack("<I", len(tex)) + tex.encode() + bytes(5)
    idx = bytes(i for t in tris for i in t)
    return d + struct.pack("<I", len(idx)) + idx + struct.pack("<I", len(tris)) + bytes(16 * len(tris))


def terrain_file(prims, tail=7):
    out = b"#FRE" + struct.pack("<II", 14, 0x84) + b"#RLM" + struct.pack("<II", 18, 0) + bytes(8)
    for p in prims:
        body = struct.pack("<IB", erf.SHAPE_LIST, 1) + p + bytes(tail)
        out += b"#RLM" + struct.pack("<II", 18, len(body)) + body + bytes(5)
    return out


def test_class_68_terrain_shapes_found_and_uncovered_reported():
    f = terrain_file([prim68([(0, 1, 0), (1, 2, 0), (0, 3, 1)], [(0, 1, 2)]),
                      prim68([(5, 1, 5), (6, 1, 5), (5, 1, 6), (6, 1, 6)], [(0, 1, 2), (1, 3, 2)])])
    t = erf.parse_terrain_tile(f)
    assert [len(p.indices) for p in t.shapes] == [3, 6]
    assert t.covered + t.uncovered == len(f) and 0 < t.uncovered < len(f)
    with pytest.raises(erf.ErfError):
        erf.parse_terrain_tile(f[:-12])  # a shape overruns the file


def test_class_67_reads_like_68_in_a_terrain_tile():
    f = terrain_file([prim68([(0, 1, 0), (1, 2, 0), (0, 3, 1)], [(0, 1, 2)], cls=erf.CLS_PATCH),
                      prim68([(5, 1, 5), (6, 1, 5), (5, 1, 6)], [(0, 1, 2)])])
    assert [p.cls for p in erf.parse_terrain_tile(f).shapes] == [erf.CLS_PATCH, erf.CLS_TERRAIN]


# ---- armature ----

def rec(name, m):
    r = bytearray(armature.REC)
    r[:4] = struct.pack("<I", 0x118)
    struct.pack_into("<12f", r, armature.MATRIX_AT, *m)
    r[armature.NAME_AT:armature.NAME_AT + len(name) + 1] = name.encode() + b"\0"
    return bytes(r)


def arm_entry(*recs):
    return struct.pack("<H", 1) + b"".join(recs)


def T(x, y, z):
    return (1, 0, 0, x, 0, 1, 0, y, 0, 0, 1, z)


def mech_archive(extra=()):
    p = "mechs%sm%sm.contents" % (BS, BS)
    items = [(p, arm_entry(rec("joint_world", T(0, 0, 0)))),
             (p + "[joint_world]{armature}", arm_entry(rec("joint_root", T(0, 5.3, 0)))),
             (p + "[joint_root]{armature}", arm_entry(rec("joint_hip", T(0.5, -1.0, 2.0)), rec("joint_torso", T(0, 3, 0.25)))),
             (p + "[joint_torso]{armature}", arm_entry(rec("site_eye", T(9, 9, 9)), rec("joint_gun", T(-1.5, 1, 0.5))))]
    site = struct.pack("<6f", 0, 1.5, 0, 0.5, 2.5, -1.0) + struct.pack("<I", 8) + b"site_eye\0"
    items.append((p + "[joint_torso]{sites}", site))
    items += list(extra)
    return vbd.Vbd(build_vbd([(n, d, len(d)) for n, d in items]))


def test_armature_tree_matrices_and_sites_against_hand_values():
    a = armature.read_armature(mech_archive(), "m")
    assert a.root == "joint_world"
    assert {n: j.parent for n, j in a.joints.items()} == {
        "joint_world": "", "joint_root": "joint_world", "joint_hip": "joint_root",
        "joint_torso": "joint_root", "joint_gun": "joint_torso"}
    assert a.joints["joint_hip"].matrix == pytest.approx(T(0.5, -1.0, 2.0))
    assert a.joints["joint_torso"].matrix[3::4] == pytest.approx((0, 3, 0.25))
    assert a.joints["joint_gun"].matrix[3::4] == pytest.approx((-1.5, 1, 0.5))
    assert a.joints["joint_hip"].matrix != a.joints["joint_torso"].matrix  # not all identity
    s = a.sites["joint_torso"][0]
    assert s.name == "site_eye" and s.angles == pytest.approx((0, 1.5, 0)) and s.position == pytest.approx((0.5, 2.5, -1.0))
    assert a.site_links["joint_torso"] == ["site_eye"]
    assert a.match_part("m3_hip") == "joint_hip" and a.match_part("m3_hip_dam") == "joint_hip"
    assert a.match_part("m3_nothing") is None


def test_armature_cycle_and_orphan_refused():
    p = "mechs%sm%sm.contents" % (BS, BS)
    # A -> B -> A cycle disconnected from the root, next to the valid chain
    cyc = [(p + "[joint_a]{armature}", arm_entry(rec("joint_b", T(1, 0, 0)))),
           (p + "[joint_b]{armature}", arm_entry(rec("joint_a", T(1, 0, 0))))]
    with pytest.raises(armature.ArmatureError):
        armature.read_armature(mech_archive(cyc), "m")
    a = armature.read_armature(mech_archive(), "m")
    a.joints["joint_hip"].parent = "joint_ghost"
    with pytest.raises(armature.ArmatureError):
        a.validate()
    a.joints["joint_hip"].parent = "joint_gun"
    a.joints["joint_gun"].parent = "joint_hip"
    with pytest.raises(armature.ArmatureError):
        a.validate()


def test_armature_bad_sizes_refused():
    with pytest.raises(armature.ArmatureError):
        armature.parse_records(b"\0" * (armature.TAG + armature.REC + 1))
    with pytest.raises(armature.ArmatureError):
        armature.parse_sites(struct.pack("<6f", *range(6)) + struct.pack("<I", 50) + b"site_x\0")


# ---- heights ----

def grid_tris(half_m, step_m, bump_xz, bump_h):
    k = int(round(2 * half_m / step_m))
    xs = [-half_m + i * step_m for i in range(k + 1)]

    def h(x, z):
        return bump_h if abs(x - bump_xz[0]) < 1e-6 and abs(z - bump_xz[1]) < 1e-6 else 0.0

    def p(a, b):
        return (xs[a], h(xs[a], xs[b]), xs[b])

    tris = []
    for j in range(k):
        for i in range(k):
            tris.append([p(i, j), p(i + 1, j), p(i, j + 1)])
            tris.append([p(i + 1, j), p(i + 1, j + 1), p(i, j + 1)])
    return np.array(tris, np.float64)


def test_lattice_sizes_match_plan():
    assert [heights.lattice_n(s) for s in (1280, 2560, 3840, 5120)] == [60, 120, 160, 220]


def test_height_raster_bump_lands_on_right_vertex_and_roundtrips(tmp_path):
    step = heights.SPACING / heights.UNITS_PER_M
    n = heights.lattice_n(1280)
    ix, iz = 40, 25
    bump = ((ix - n // 2) * step, (iz - n // 2) * step)
    # mesh grid at the lattice step so the bump sits exactly on a lattice vertex; a (2k)-cell grid
    # spans +-(k*step) which is about 1280 m wide
    half = 25 * step
    r = heights.rasterise(grid_tris(half, step, bump, 20.0))
    assert r.n == n
    assert np.unravel_index(np.argmax(r.heights), r.heights.shape) == (iz, ix)
    assert r.heights[iz, ix] == pytest.approx(20.0 * heights.UNITS_PER_M, rel=1e-5)
    assert r.heights[iz, ix + 1] < r.heights[iz, ix] and r.heights[iz + 1, ix] < r.heights[iz, ix]
    p = tmp_path / "h.npz"
    heights.save(p, r)
    m = heights.load(p)
    assert (m["heights"] == r.heights).all() and (m["inside"] == r.inside).all()
    assert int(m["n"]) == n and float(m["spacing"]) == 128.0 and float(m["units_per_m"]) == 5.01
    assert heights.vertex_world(ix, m) == (ix - n // 2) * 128.0
    assert str(m["axes"]).startswith("heights[iz, ix]")
    assert not m["inside"][0, 0] and m["inside"][n // 2, n // 2]


def test_height_border_repeats_edge_and_stacked_surfaces_top_wins():
    flat = grid_tris(640.0, 160.0, (1e9, 1e9), 0.0)
    over = flat.copy()
    over[:, :, 1] = 7.0
    r = heights.rasterise(np.concatenate([flat, over]))
    assert r.holes == 0 and r.area_ratio == pytest.approx(2.0, abs=0.01)
    assert r.heights[r.inside] == pytest.approx(7.0 * heights.UNITS_PER_M, rel=1e-5)
    assert r.heights[0, 0] == pytest.approx(7.0 * heights.UNITS_PER_M, rel=1e-5)  # border repeats the edge


def test_height_hole_counted():
    t = grid_tris(640.0, 160.0, (1e9, 1e9), 0.0)
    keep = ~((np.abs(t[:, :, 0].mean(1)) < 100) & (np.abs(t[:, :, 2].mean(1)) < 100))
    r = heights.rasterise(t[keep])
    assert r.holes > 0
