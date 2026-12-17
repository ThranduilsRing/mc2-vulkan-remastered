"""New-chassis mod path (docs/howto/add-a-mech.md): the .tgl node reader, the rigged glb generator and
the chassis-mod writer, on a tiny synthetic host rig. Offline; stock data is not needed.

The engine side (a glb with flagged empty nodes imports as helper + shape nodes in parent-first order) is
mclib/assimp_importer.cpp HasRigHelperNodes; this file pins the data the engine reads.
"""
from __future__ import annotations

import struct
import sys
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
CHASSIS = REPO / "docs" / "howto" / "examples" / "add-a-mech" / "chassis"
sys.path.insert(0, str(REPO / "tools" / "mech_import"))
sys.path.insert(0, str(CHASSIS))

import tgl_nodes  # noqa: E402
import generate_rigged_box_mech as gen  # noqa: E402
import make_chassis_mod as mk  # noqa: E402


def _id(s):
    return s.encode().ljust(tgl_nodes.TG_NODE_ID, b"\0")


def helper(nid, parent, rel, absolute=None):
    return (struct.pack("<i", 0) + struct.pack("<3f", *(absolute or rel)) + struct.pack("<3f", *rel) + _id(nid) + _id(parent))


def shape(nid, parent, absolute):
    verts = struct.pack("<i", 0)
    tris = struct.pack("<i", 0)
    tex = struct.pack("<i", 0)
    return (struct.pack("<i", 1) + verts + tris + tex + struct.pack("<3f", *absolute) + struct.pack("<3f", 0, 0, 0)
            + _id(nid) + _id(parent))


def host_tgl():
    nodes = [
        helper("joint_root", "None", (0, 0, 0), (0, 19, 0)),
        helper("joint_hip", "joint_root", (0, 0, 0), (0, 19, 0)),
        helper("joint_torso", "joint_root", (0, 3, 0), (0, 22, 0)),
        helper("joint_ruarm", "joint_torso", (7, 7, 2), (7, 29, 2)),
        helper("joint_luarm", "joint_torso", (-7, 7, 2), (-7, 29, 2)),
        helper("joint_rgun", "joint_ruarm", (1, 1, -14), (8, 30, -12)),
        helper("joint_lgun", "joint_luarm", (-1, 0, -6), (-8, 29, -4)),
        helper("weapon_rightarm", "ww_rarm", (1, 1, -16), (8, 30, -14)),
        shape("ww_hips", "joint_hip", (0, 19, 0)),
        shape("ww_torso", "joint_torso", (0, 22, 0)),
        shape("ww_rarm", "joint_ruarm", (7, 29, 2)),
        shape("ww_larm", "joint_luarm", (-7, 29, 2)),
        helper("Spot_WW", "ww_torso", (0, 2, -6)),
    ]
    return struct.pack("<iii", 1, len(nodes), 0) + b"".join(nodes)


def test_tgl_reader_names_parents_and_kinds():
    parsed = tgl_nodes.parse_tgl(host_tgl())
    by = {n["id"]: n for n in parsed["nodes"]}
    assert by["joint_root"]["parent"] == "None" and by["joint_root"]["kind"] == "helper"
    assert by["ww_torso"]["kind"] == "shape" and by["ww_torso"]["parent"] == "joint_torso"
    assert by["joint_ruarm"]["relative_pivot"] == [7.0, 7.0, 2.0]


def test_rigged_glb_keeps_stock_node_names_parents_and_flags(tmp_path):
    src = tmp_path / "host.tgl"
    src.write_bytes(host_tgl())
    doc, blob, nnodes, nmeshes = gen.build(src, 0)
    out = tmp_path / "box.glb"
    gen.write_glb(out, doc, blob)
    data = out.read_bytes()
    assert data[:4] == b"glTF"
    names = [n["name"] for n in doc["nodes"]]
    assert "Spot_WW" not in names                                    # the stock headlight rig is dropped
    assert {"joint_root", "weapon_rightarm", "ww_torso", "ww_rarm"} <= set(names)
    assert nmeshes == 4 and nnodes == len(names) == 12
    by = {n["name"]: i for i, n in enumerate(doc["nodes"])}
    kids = lambda parent: [doc["nodes"][c]["name"] for c in doc["nodes"][by[parent]].get("children", [])]
    assert "ww_rarm" in kids("joint_ruarm") and "weapon_rightarm" in kids("ww_rarm")
    assert doc["scenes"][0]["nodes"] == [by["joint_root"]]
    for n in doc["nodes"]:
        assert ("mesh" in n) != bool(n.get("extras", {}).get("mc2_helper"))   # shape nodes have a mesh, empties are flagged
    # MC2 (x, y up, z) -> glTF (-x, -y, z); the root centre is absolute, others relative.
    assert doc["nodes"][by["joint_root"]]["translation"] == [-0.0, -19.0, 0.0]
    assert doc["nodes"][by["joint_ruarm"]]["translation"] == [-7.0, -7.0, 2.0]


def test_box_winding_faces_outward():
    verts, norms, idx = gen.oriented_box([0, 0, 0], [[1, 0, 0], [0, 1, 0], [0, 0, 1]], [1, 2, 3])
    for t in range(0, len(idx), 3):
        a, b, c = (verts[i] for i in idx[t:t + 3])
        n = gen.cross(gen.sub(b, a), gen.sub(c, a))
        assert gen.dot(n, norms[idx[t]]) > 0


def test_lod1_is_not_larger_than_lod0(tmp_path):
    src = tmp_path / "host.tgl"
    src.write_bytes(host_tgl())
    _, b0, _, _ = gen.build(src, 0)
    _, b1, _, _ = gen.build(src, 1)
    assert len(b1) < len(b0)


def test_ini_import_block_and_lod_names():
    stock = ('FITini \r\n\r\n[TGLData]\r\nst FileName0 = "Werewolf"\r\nf Distance0 = 0.0\r\n\r\n'
             'st FileName1 = "WerewolfL1"\r\nf Distance1 = 1500.0\r\n\r\nst ShadowName="WerewolfX"\r\n\r\n[Nodes]\r\n')
    ini = mk.make_ini(stock, "werewolf")
    assert '[Import]\r\nst Source = "howto_box"\r\nst AnimHost = "werewolf"' in ini
    assert 'FileName0 = "howto_box"' in ini and 'FileName1 = "howto_box_lod1"' in ini
    assert "ShadowName" not in ini and ini.index("[Import]") < ini.index("[TGLData]")


def test_ini_walk_clip_line_only_when_asked():
    stock = 'FITini \r\n\r\n[TGLData]\r\nst FileName0 = "Werewolf"\r\n'
    assert "WalkClip" not in mk.make_ini(stock, "werewolf")
    assert 'st AnimHost = "werewolf"\r\nst WalkClip = "howto_walk"\r\n\r\n' in mk.make_ini(stock, "werewolf", "howto_walk")


def test_csv_rename_and_unhide():
    raw = ("MechName,Werewolf\r\nVariantInfo\r\nIdentification,Hidden\r\nVariantID,0000\r\nVariantName,Razorback Prime\r\n").encode()
    out = mk.make_csv(raw, "Box Walker").decode().splitlines()
    assert out[0] == "MechName,Box Walker" and out[2].startswith("Identification") and "Hidden" not in out[2] and out[4] == "VariantName,Box Walker Prime"


def test_chassisdef_is_a_valid_package_chassis():
    text = mk.CHASSISDEF
    for key in ('ChassisId = "howto:boxwalker"', 'Stem = "howto_boxwalker"', "Payload = 18.0", "RegionCount = 5", "HardpointCount = 5"):
        assert key in text
    # Every Hardpoint names a socket that the host rig has.
    for socket in ("weapon_leftarm", "weapon_rightarm", "weapon_lefttorso", "weapon_righttorso", "weapon_centertorso"):
        assert f'Socket = "{socket}"' in text


def test_rig_lint_accepts_generated_glb_and_catches_a_broken_one(tmp_path):
    import lint_rig
    src = tmp_path / "host.tgl"
    src.write_bytes(host_tgl())
    doc, blob, _, _ = gen.build(src, 0)
    good = tmp_path / "box.glb"
    gen.write_glb(good, doc, blob)
    doc1, blob1, _, _ = gen.build(src, 1)
    gen.write_glb(tmp_path / "box_lod1.glb", doc1, blob1)
    errors, _ = lint_rig.lint(good, src)
    assert errors == []
    # Rename one node: the host node goes missing and the LOD sibling no longer matches.
    for n in doc["nodes"]:
        if n.get("name") == "ww_larm":
            n["name"] = "left_arm_renamed"
    bad = tmp_path / "bad.glb"
    gen.write_glb(bad, doc, blob)
    errors, warnings = lint_rig.lint(bad, src)
    assert any("ww_larm" in e for e in errors) and any("left_arm_renamed" in w for w in warnings)


def test_rig_lint_flags_overlong_and_duplicate_names(tmp_path):
    import lint_rig
    src = tmp_path / "host.tgl"
    src.write_bytes(host_tgl())
    doc, blob, _, _ = gen.build(src, 0)
    doc["nodes"][1]["name"] = "x" * 30
    doc["nodes"][2]["name"] = doc["nodes"][3]["name"]
    out = tmp_path / "long.glb"
    gen.write_glb(out, doc, blob)
    errors, _ = lint_rig.lint(out)
    assert any("longer than" in e for e in errors) and any("duplicate" in e for e in errors)


def test_fk_bake_glb_write_accepts_a_bare_filename(tmp_path, monkeypatch):
    """fk_bake --out_glb crashed on a path with no directory part (makedirs('')); and needed PIL with no textures."""
    import numpy as np
    import fk_bake
    monkeypatch.chdir(tmp_path)
    v = np.array([[0, 0, 0], [1, 0, 0], [0, 1, 0]], np.float32)
    fk_bake.write_glb("out.glb", v, np.zeros((3, 2), np.float32), np.array([[0, 1, 2]], np.uint32), None, None, None, 512)
    assert (tmp_path / "out.glb").read_bytes()[:4] == b"glTF"


def _walk_agl(tmp_path):
    import gltf_to_agl
    import make_walk_clip
    src = tmp_path / "host.tgl"
    src.write_bytes(host_tgl())
    doc, blob, _, _ = gen.build(src, 0)
    rig = tmp_path / "rig.glb"
    gen.write_glb(rig, doc, blob)
    d2, b2 = make_walk_clip.read_glb(rig)
    d2, b2 = make_walk_clip.add_animation(d2, b2)
    anim = tmp_path / "rig_anim.glb"
    make_walk_clip.write_glb(anim, d2, b2)
    d3, b3 = gltf_to_agl.load_glb(anim)
    return gltf_to_agl, gltf_to_agl.build_agl(d3, b3, "Walk", 30.0, 31)


def test_gltf_animation_exports_a_stock_format_clip(tmp_path):
    gltf_to_agl, (data, n, names, warnings) = _walk_agl(tmp_path)
    assert n == 31 and "joint_luarm" in names and "joint_torso" in names
    # The stock reader in tgl_nodes (the engine's layout) sees the same node tracks.
    frames, driven = tgl_nodes.parse_agl_nodes(data)
    assert frames == 31 and set(driven) == set(names)
    tracks = gltf_to_agl.read_agl(data)
    assert set(tracks) == set(names)
    for t in tracks.values():
        assert t["frames"] == 31 and len(t["quats"]) == 31
        for q in t["quats"]:
            assert abs(sum(c * c for c in q) - 1.0) < 1e-4          # unit quaternions
    assert tracks["joint_root"]["pos"] is not None and len(tracks["joint_root"]["pos"]) == 31
    assert tracks["joint_luarm"]["pos"] is None                      # only the root is positioned, as in stock clips
    assert tracks["joint_luarm"]["quats"][0] == (0.0, 0.0, 0.0, 1.0) or abs(tracks["joint_luarm"]["quats"][0][3] - 1.0) < 1e-6
    assert tracks["joint_luarm"]["quats"][0] == tracks["joint_luarm"]["quats"][-1] or \
        max(abs(a - b) for a, b in zip(tracks["joint_luarm"]["quats"][0], tracks["joint_luarm"]["quats"][-1])) < 1e-4   # a loop


def test_clip_axis_map_negates_x_and_y(tmp_path):
    gltf_to_agl, (data, _n, _names, _w) = _walk_agl(tmp_path)
    q = gltf_to_agl.read_agl(data)["joint_luarm"]["quats"][8]
    import make_walk_clip as mw
    gx, gy, gz, gw = mw.qx(-0.35 * __import__("math").sin(2 * 3.141592653589793 * 8 / 30))
    assert all(abs(a - b) < 1e-5 for a, b in zip(q, (-gx, -gy, gz, gw)))


def test_clip_export_refuses_a_non_identity_rest_rotation_and_cubicspline(tmp_path):
    import gltf_to_agl
    import make_walk_clip
    src = tmp_path / "host.tgl"
    src.write_bytes(host_tgl())
    doc, blob, _, _ = gen.build(src, 0)
    doc, blob = make_walk_clip.add_animation(doc, blob)
    for nd in doc["nodes"]:
        if nd.get("name") == "joint_luarm":
            nd["rotation"] = [0.7071, 0, 0, 0.7071]
    try:
        gltf_to_agl.build_agl(doc, blob, "Walk")
        raise AssertionError("expected a refusal")
    except gltf_to_agl.ClipError as e:
        assert "joint_luarm" in str(e)
    doc["nodes"] = [dict(n) for n in doc["nodes"]]
    for nd in doc["nodes"]:
        nd.pop("rotation", None)
    doc["animations"][0]["samplers"][0]["interpolation"] = "CUBICSPLINE"
    try:
        gltf_to_agl.build_agl(doc, blob, "Walk")
        raise AssertionError("expected a refusal")
    except gltf_to_agl.ClipError as e:
        assert "CUBICSPLINE" in str(e)


# MODDING-12.3: the [ModelCredit] block the mech lab shows at the preview top (code/model_credit.h).
def test_model_credit_block_before_fitend_and_replaced_not_duplicated():
    stock = 'FITini \r\n\r\n[TGLData]\r\nst FileName0 = "Atlas"\r\n\r\nFITend\r\n'
    once = mk.add_model_credit(stock, "Jane Doe", "example.org")
    assert '[ModelCredit]\r\nst Author = "Jane Doe"\r\nst Source = "example.org"\r\n' in once
    assert once.index("[ModelCredit]") < once.index("FITend") and once.rstrip().endswith("FITend")
    twice = mk.add_model_credit(once, "Other", "elsewhere")
    assert twice.count("[ModelCredit]") == 1 and 'st Author = "Other"' in twice and "Jane Doe" not in twice
    assert '[TGLData]\r\nst FileName0 = "Atlas"' in twice
    no_end = mk.add_model_credit('FITini\r\n[TGLData]\r\nst FileName0 = "Atlas"\r\n', "A", "B")
    assert no_end.endswith('st Source = "B"\r\n')


def test_model_credit_refuses_empty_or_quoted_fields():
    for author, source in (("", "x"), ("x", ""), ("  ", "x"), ('a"b', "x"), ("x", "line\nbreak")):
        try:
            mk.add_model_credit("FITini\r\nFITend\r\n", author, source)
            raise AssertionError(f"expected a refusal for {author!r}/{source!r}")
        except ValueError:
            pass


def test_credit_mod_writes_plain_and_enc_ini_from_the_pack_only(tmp_path):
    import zipfile
    sys.path.insert(0, str(CHASSIS.parent / "credit"))
    import make_credit_mod as cm
    pak = tmp_path / "stock.mc2pak"
    with zipfile.ZipFile(pak, "w") as z:
        z.writestr("data/tgl/atlas.ini", 'FITini\r\n[TGLData]\r\nst FileName0 = "Atlas"\r\nFITend\r\n')
        z.writestr("data/tgl/atlasenc.ini", 'FITini\r\n[TGLData]\r\nst FileName0 = "AtlasEnc"\r\nFITend\r\n')
        z.writestr("data/tgl/jenner.ini", 'FITini\r\nFITend\r\n')
    before = pak.read_bytes()
    files = cm.credited_inis(pak, "atlas", "Jane Doe", "example.org")
    assert sorted(files) == ["data/tgl/atlas.ini", "data/tgl/atlasenc.ini"]
    assert all(b'st Author = "Jane Doe"' in v for v in files.values())
    assert pak.read_bytes() == before  # the stock pack is only read
    only_plain = cm.credited_inis(pak, "jenner", "A", "B")
    assert list(only_plain) == ["data/tgl/jenner.ini"]
    try:
        cm.credited_inis(pak, "nosuchmech", "A", "B")
        raise AssertionError("expected a refusal")
    except SystemExit as e:
        assert "nosuchmech" in str(e)
