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
