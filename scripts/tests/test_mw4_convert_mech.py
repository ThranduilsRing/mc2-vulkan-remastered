"""mw4_convert mech emitter on a synthetic, asymmetric rig: baked rest rotations, pivots, winding, foot slide."""
from __future__ import annotations

import struct
import sys
from pathlib import Path

import numpy as np
import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT), str(Path(__file__).resolve().parent)]
from test_mw4_convert_readers import build_vbd  # noqa: E402
from tools.mw4_convert import armature, erf, mech, vbd  # noqa: E402

BS = chr(92)
HOST = [("joint_root", "None", (0, 25, 5)), ("joint_hip", "joint_root", (0, 25, 5)), ("ca_hip", "joint_hip", (0, 25, 5)),
        ("joint_luleg", "joint_hip", (-4, 24, 8)), ("ca_luleg", "joint_luleg", (-4, 24, 8)),
        ("joint_ruleg", "joint_hip", (4, 24, 8)), ("dust_lfoot", "ca_luleg", (-4, 1, 8)),
        ("weapon_leftarm", "ca_hip", (-9, 30, 5)), ("sparks_left", "ca_hip", (-2, 26, 5))]


def host_nodes():
    at = {n: np.array(p, float) for n, _, p in HOST}
    return [{"id": n, "parent": p, "pivot": list(at[n]), "relative_pivot": list(at[n] - at.get(p, 0))} for n, p, _ in HOST]


def rig():
    """Left upper leg turned 90 degrees about Y in its rest pose; the site sits left, high and in front."""
    a = armature.Armature("m", "joint_world")

    def add(name, parent, rot, t):
        m = np.c_[np.array(rot, float), np.array(t, float)]
        a.joints[name] = armature.Joint(name, parent, tuple(m.ravel()))
    one = np.eye(3)
    add("joint_world", "", one, (0, 0, 0))
    add("joint_hip", "joint_world", one, (0, 5, -1))
    add("joint_luleg", "joint_hip", [[0, 0, 1], [0, 1, 0], [-1, 0, 0]], (0.5, 0, 0))
    add("joint_ruleg", "joint_hip", one, (-0.5, 0, 0))
    a.sites["joint_hip"] = [armature.Site("site_lmissileport", (0, 0, 0), (2, 3, 4))]
    return a


V = np.array([(1, 0, 0), (0, 1, 0), (0, 0, 3), (0, 0, 0)], float)
F = np.array([(0, 1, 2), (0, 2, 3)])


def shape(texture="@skin"):
    n = np.cross(V[1] - V[0], V[2] - V[0])
    n /= np.linalg.norm(n)
    p = erf.Prim(erf.CLS_MECH, tuple(V.ravel()), tuple(np.zeros(8)), texture, bytes(F.ravel().tolist()), (), tuple(np.tile(n, 4)))
    return erf.Shape(levels=[(0.0, 1.0, [p])])


def test_asymmetric_part_lands_in_place_with_its_rest_rotation_baked():
    arm, nodes = rig(), host_nodes()
    pivots, fit = mech.new_pivots(nodes, arm)
    assert fit.k == pytest.approx(24 / 5)
    assert pivots["joint_luleg"] == pytest.approx((-0.5 * 4.8, 24, 8))  # left is -x in the MC2 shape frame
    assert pivots["joint_root"] == pytest.approx((0, 25, 5))  # the clips place the root
    assert pivots["weapon_leftarm"] == pytest.approx((-2 * 4.8, 24 + 3 * 4.8, 8 - 4 * 4.8))  # front is -z
    assert pivots["sparks_left"] - pivots["ca_hip"] == pytest.approx((-2, 1, 0))
    toe = pivots["dust_lfoot"]
    nodes, pivots, meshes = mech.seat(nodes, pivots, mech.place({"luleg": shape()}, arm, fit, pivots, 0, "@skin"), set())
    assert meshes["ca_luleg"][0][:, 1].min() == 0 and (pivots["dust_lfoot"] == toe).all()  # the importer lifts nothing
    doc, blob = mech.glb(nodes, pivots, meshes, "m", b"png")
    parent = {c: i for i, n in enumerate(doc["nodes"]) for c in n.get("children", [])}
    i = next(k for k, n in enumerate(doc["nodes"]) if n["name"] == "ca_luleg")
    prim = doc["meshes"][doc["nodes"][i]["mesh"]]["primitives"][0]

    def read(ac, dtype, width):
        ac = doc["accessors"][ac]
        return np.frombuffer(blob, dtype, ac["count"], doc["bufferViews"][ac["bufferView"]]["byteOffset"]) if width == 1 else \
            np.frombuffer(blob, dtype, ac["count"] * width, doc["bufferViews"][ac["bufferView"]]["byteOffset"]).reshape(-1, width)
    pos = read(prim["attributes"]["POSITION"], "<f4", 3).astype(float)
    while i is not None:
        pos = pos + doc["nodes"][i].get("translation", (0, 0, 0))
        i = parent.get(i)
    # by hand: rest rotation maps (x, y, z) to (z, y, -x), then the joint sits at (0.5, 5, -1) metres
    want = [mech.turn((z + 0.5, y + 5, -x - 1)) for x, y, z in V]
    want = [(w[0] * 4.8, (w[1] - 5) * 4.8 + 24, (w[2] - 1) * 4.8 + 8) for w in want]
    assert pos * (-1, -1, 1) == pytest.approx(np.array(want), abs=1e-4)
    nrm = read(prim["attributes"]["NORMAL"], "<f4", 3)
    tri = read(prim["indices"], "<u2", 1).reshape(-1, 3)
    face = np.cross(pos[tri[0][1]] - pos[tri[0][0]], pos[tri[0][2]] - pos[tri[0][0]])
    assert face @ nrm[0] > 0
    helpers = {n["name"] for n in doc["nodes"] if n.get("extras", {}).get("mc2_helper")}
    assert helpers == {n for n, _, _ in HOST} - {"ca_luleg"}
    # the game drops the scene's top node, so it must be a plain group above joint_root
    (top,), = [s["nodes"] for s in doc["scenes"]]
    assert "extras" not in doc["nodes"][top] and "mesh" not in doc["nodes"][top] and "translation" not in doc["nodes"][top]
    assert [doc["nodes"][c]["name"] for c in doc["nodes"][top]["children"]] == ["joint_root"]


def test_mesh_of_a_turned_node_moves_to_a_child_and_keeps_its_place_in_every_pose():
    nodes = [{"id": "ca_foot", "parent": "None"}, {"id": "joint_lbtoe", "parent": "ca_foot"}]
    pivots = {"ca_foot": np.array([0, 5.0, 0]), "joint_lbtoe": np.array([0, 2.0, -3])}
    v = np.array([(0, -2.0, 0), (0, 1, -4)])
    mesh = (v, v, v[:, :2], F)
    rig, at, out = mech.seat(nodes, pivots, {"ca_foot": mesh, "joint_lbtoe": mesh}, {"joint_lbtoe"})
    assert set(out) == {"ca_foot", "mw4_lbtoe"} and all(m[0][:, 1].min() == 0 for m in out.values())
    assert rig[-1] == {"id": "mw4_lbtoe", "parent": "joint_lbtoe"} and (at["joint_lbtoe"] == pivots["joint_lbtoe"]).all()
    clip = {"joint_lbtoe": {"frames": 1, "quats": [(0.6, 0, 0, 0.8)], "pos": None}}
    before = mech.posed(clip, nodes, pivots, {"joint_lbtoe": v, "ca_foot": v}, 0)
    after = mech.posed(clip, rig, at, {"mw4_lbtoe": out["mw4_lbtoe"][0], "ca_foot": out["ca_foot"][0]}, 0)
    assert after == pytest.approx(before)


def test_only_faces_with_the_skin_are_taken():
    assert mech.part_mesh(shape("@team"), 0, "@skin") is None
    assert mech.skin_of({"a": shape("@Skin"), "b": shape("@skin")}) == "@skin"


def test_part_with_a_number_that_is_not_finite_refused():
    s = shape()
    s.levels[0][2][0].verts = (float("nan"),) + tuple(s.levels[0][2][0].verts[1:])
    with pytest.raises(mech.MechError, match="not finite"):
        mech.part_mesh(s, 0, "@skin")


def test_skin_paint_comes_through_alpha_and_stays_out_of_the_team_mask():
    px = np.array([[(0, 0, 0, 255), (0, 0, 0, 0), (200, 200, 200, 255), (90, 10, 3, 0), (40, 20, 10, 128)]], np.uint8)
    out = mech.painted(px, (100, 80, 60))
    assert out[0].tolist() == [[100, 80, 60], [0, 0, 0], [255, 255, 255], [90, 31, 31], [90, 60, 40]]
    rng = np.random.default_rng(1).integers(0, 256, (64, 64, 4), np.uint8)
    top = np.sort(mech.painted(rng).astype(int), -1)
    assert not ((top[..., 2] >= 16) & (top[..., 2] >= 3 * top[..., 1])).any()


def test_encrypted_and_missing_parts_refused():
    name = "mechs" + BS + "m" + BS + "m3_hip.erf"
    with pytest.raises(mech.MechError, match="encrypted"):
        mech.read_parts(vbd.Vbd(build_vbd([(name, b"mektek" + bytes(20), 26)])), "m")
    with pytest.raises(mech.MechError, match="lacks parts") as x:
        mech.read_parts(vbd.Vbd(build_vbd([("x", b"y", 1)])), "m")
    assert "luarm" not in str(x.value) and "ruarm" not in str(x.value)  # gun-pod mechs have no arm shells
    hips = "mechs" + BS + "m" + BS + "m3_hips.erf"  # some mechs spell the hip part with an s
    with pytest.raises(mech.MechError, match="encrypted"):
        mech.read_parts(vbd.Vbd(build_vbd([(hips, b"mektek" + bytes(20), 26)])), "m")
    assert "lmleg" not in str(x.value) and "ritoe" not in str(x.value) and "lfoot" in str(x.value)  # legs of two pieces, no toes


def test_foot_slide_is_the_speed_difference_of_the_planted_foot():
    nodes = [{"id": n, "parent": "None", "pivot": [0, 0, 0], "relative_pivot": [0, 0, 0]} for n in ("l", "r")]
    pivots = {"l": np.zeros(3), "r": np.zeros(3)}
    step = 12.0 * 5.01 / 30  # 12 m/s backward
    # the right foot swings back in the air after frame 5
    track = {"l": [(0, 0, step * f) for f in range(11)], "r": [(0, 0 if f <= 5 else 9, step * min(f, 5) * 1.0) for f in range(11)]}
    clip = {k: {"frames": 11, "quats": None, "pos": v} for k, v in track.items()}
    feet = {k: {k: np.array([(0, 0, 0), (0, 1, 2)], float)} for k in "lr"}
    slide, planted, span = mech.foot_slide(clip, nodes, pivots, {"l": feet["l"]}, 12.0)
    assert (slide, planted, span) == pytest.approx((0, 1, 0), abs=1e-9)
    assert mech.foot_slide(clip, nodes, pivots, {"l": feet["l"]}, 9.0)[0] == pytest.approx(3.0)
    assert mech.foot_slide(clip, nodes, pivots, feet, 12.0)[0] > 1  # the lift-off frame counts
    with pytest.raises(mech.MechError):
        mech.foot_slide(clip, nodes, pivots, {"l": {}}, 12.0)


def test_shape_vertices_reads_the_stock_layout():
    def cstr(s):
        return s.encode().ljust(25, b"\0")
    v = struct.pack("<6fI", 1, 2, 3, 0, 1, 0, 0)
    node = struct.pack("<ii", 1, 1) + v + struct.pack("<ii", 0, 0) + bytes(24) + cstr("ca_hip") + cstr("None")
    helper = struct.pack("<i", 0) + bytes(24) + cstr("joint_root") + cstr("None")
    out = mech.shape_vertices(struct.pack("<iii", 7, 2, 0) + helper + node)
    assert list(out) == ["ca_hip"] and out["ca_hip"].tolist() == [[1, 2, 3]]


def record(tons, run, again=None):
    d = bytearray(mech.GAME_MODEL_SIZE)
    for off, v in ((mech.GM_TONS, tons), (mech.GM_TONS_AGAIN, tons if again is None else again), (mech.GM_RUN, run)):
        struct.pack_into("<f", d, off, v)
    name = "mechs" + BS + "m" + BS + "m." + mech.GAME_MODEL
    return vbd.Vbd(build_vbd([(name, bytes(d), len(d))]))


def test_game_model_reads_weight_and_speed_and_refuses_what_is_no_mech():
    assert mech.game_model(record(100, 12.5), "m") == {"tons": 100.0, "run": 12.5}
    for bad in (record(100, 12.5, again=60), record(0, 12.5), record(60, 0)):
        with pytest.raises(mech.MechError, match="not a mech"):
            mech.game_model(bad, "m")
    with pytest.raises(mech.MechError, match="no .*record"):
        mech.game_model(vbd.Vbd(build_vbd([("x", b"y", 1)])), "m")


def test_chassis_table_takes_the_weight_and_whole_run_speed():
    lines = ["a", "b", "MechName,Host,,Tonnage,65", "d", "DescIndex,1", "f", "g,-1,,MaxRunSpeed,19"] + ["x,y"] * 4 + ["BigIcon,5"]
    out = mech.chassis_table(chr(10).join(lines).encode(), "Atlas (MW4)", 100.0, 12.5).decode().splitlines()
    assert (out[2], out[6]) == ("MechName,Host,,Tonnage,100", "g,-1,,MaxRunSpeed,12")


def test_gesture_velocities_scale_so_the_run_gesture_reaches_the_mw4_speed():
    assert mech.speed_scale(30.0, 19.0) == pytest.approx(30 / 19)
    ini = "[Gestures4]\nf StartVel=12.000000\nf EndVel=12.000000\n[Gestures9]\nf StartVel=-12.00000\n[Gestures1]\nf StartVel=0.000000\nst X=1\n"
    out = mech.scale_gestures(ini, 2.0).splitlines()
    assert out[1:7] == ["f StartVel=24.000000", "f EndVel=24.000000", "[Gestures9]", "f StartVel=-24.000000", "[Gestures1]", "f StartVel=0.000000"]
    assert out[-1] == "st X=1"


def test_play_rate_fits_the_planted_foot_to_the_body_and_retimed_scales_every_track():
    nodes = [{"id": "l", "parent": "None", "pivot": [0, 0, 0], "relative_pivot": [0, 0, 0]}]
    pivots = {"l": np.zeros(3)}
    clip = {"l": {"frames": 11, "quats": None, "pos": [(0, 0, 12.0 * 5.01 / 30 * f) for f in range(11)]}}  # foot goes 12 m/s
    feet = {"l": {"l": np.array([(0, 0, 0), (0, 1, 2)], float)}}
    assert mech.fitted_rate(clip, nodes, pivots, feet, 6.0) == pytest.approx(0.5)
    agl = struct.pack("<Ii", 0x100, 2)
    for name in (b"a", b"b"):
        agl += name.ljust(8, b"\0") + struct.pack("<iiffii", -1, 1, 30.0, 160.0, 16, 0) + bytes(16)
    out = mech.retimed(agl, 2.0, 8)
    assert [struct.unpack_from("<f", out, o)[0] for o in (8 + 8 + 8, 8 + 8 + 24 + 16 + 8 + 8)] == [60.0, 60.0]
    assert len(out) == len(agl) and out[:16] == agl[:16]


def test_light_mechs_carry_less_than_half_their_weight_so_empty_mass_stays_above_zero():
    assert [mech.payload_for(t, 32.0) for t in (20.0, 35.0, 100.0)] == [10.0, 17.0, 32.0]


def anim_bytes(duration, chans, streams):
    """A .mw4anim as armature.parse_anim reads it. streams: [(key size, channel, [(time, floats)])]; 72 key bytes and 12 time bytes come before the first stream."""
    names = b"".join(c + b"\0" for c in chans)
    table = b"".join(struct.pack("<II", len(b"".join(c + b"\0" for c in chans[:i])), i) + bytes([2, 0, 0, 0]) for i in range(len(chans)))
    keys, times, recs = bytes(72), bytes(12), b""
    for size, chan, ks in streams:
        recs += struct.pack("<IIIBBBB", size, len(keys), len(times), len(ks), {28: 4, 12: 1, 16: 2, 4: 3}[size], 0, chan)
        keys += b"".join(struct.pack("<%df" % (size // 4), *f) for _, f in ks)
        times += struct.pack("<%df" % len(ks), *[t for t, _ in ks])
    at = [64, 64 + len(table)]
    at += [at[1] + len(names)]
    at += [at[2] + len(keys)]
    at += [at[3] + len(times)]
    body = bytes(64 - 45) + table + names + keys + times + bytes(16) + recs
    head = bytes([0, 2, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0]) + struct.pack("<fII", duration, 45 + len(body) - 1, 0) + struct.pack("<5I", *[a - 1 for a in at])
    return head + body


def swing(theta):
    return (np.sin(theta / 2), 0, 0, np.cos(theta / 2))


def clip_rig():
    a = armature.Armature("m", "joint_world")
    for name, parent, t in (("joint_world", "", (0, 0, 0)), ("joint_vel", "joint_world", (0, 3, 0)), ("joint_root", "joint_vel", (0, 0, -0.3)),
                            ("joint_ruleg", "joint_root", (-0.5, 0, 0)), ("joint_hip", "joint_root", (0, 0, 0)),
                            ("joint_torso", "joint_hip", (0, 0.5, 0))):
        a.joints[name] = armature.Joint(name, parent, tuple(np.c_[np.eye(3), t].ravel()))
    a.sites["joint_ruleg"] = [armature.Site("site_rfoot", (0, 0, 0), (0, -2, 0))]
    return a


def clip_anim():
    """The foot comes down at 0.3 s of a 1 s cycle (joint ids: ad vel, a3 root, a7 ruleg, 84 hip, aa torso)."""
    ids = [b"#\xad", b"#\xa3", b"#\xa7", b"#\x84", b"#\xaa"]
    s = np.sin(np.pi / 4)
    flat = [(0.0, (0, 0, 0, 1)), (1.0, (0, 0, 0, 1))]
    return armature.parse_anim(anim_bytes(1.0, ids, [
        (28, 0, [(0.0, (0,) * 7)]), (12, 1, [(0.0, (0, -0.5, 0.2)), (1.0, (0, -0.5, 0.2))]), (16, 1, flat),
        (16, 2, [(0.0, swing(1.0)), (0.5, swing(0)), (1.0, swing(1.0))]),
        (16, 3, [(0.0, (0, 0, s, s)), (1.0, (0, 0, s, s))]), (16, 4, [(0.0, (s, 0, 0, s)), (1.0, (s, 0, 0, s))])]))


def test_mw4anim_streams_are_read_by_joint_id_and_must_fill_the_blocks():
    a = clip_anim()
    assert list(a.channels) == ["joint_vel", "joint_root", "joint_ruleg", "joint_hip", "joint_torso"]
    assert a.channels["joint_root"]["pos"][1][0].tolist() == pytest.approx([0, -0.5, 0.2]) and a.duration == 1.0
    assert a.channels["joint_ruleg"]["rot"][0] == [0.0, 0.5, 1.0]
    data = anim_bytes(1.0, [b"#\xa3"], [(12, 0, [(0.0, (0, 0, 0))]), (16, 0, [(0.0, swing(0))])])
    assert list(armature.parse_anim(data).channels) == ["joint_root"]
    for bad in (data[:-16], data[:-6] + b"\x02" + data[-5:], anim_bytes(1.0, [b"#\xa3"], [(12, 0, [(0.0, (0, float("nan"), 0))])])):
        with pytest.raises(armature.ArmatureError):
            armature.parse_anim(bad)


def test_the_animscript_names_the_clip_files_even_those_of_another_mech():
    script = "!MECH=hellspawn\n!MC=hs\n!PATH=content\\mechs\n!Walk=$(PATH)\\$(MECH)\\animation\\$(MC)_walk\n!Run=$(PATH)\\$(MECH)\\animation\\$(MC)_run\n"
    assert mech.clip_entries(script, "hunchback") == {"walk": BS.join(["mechs", "hellspawn", "animation", "hs_walk.mw4anim"]),
                                                      "run": BS.join(["mechs", "hellspawn", "animation", "hs_run.mw4anim"])}
    with pytest.raises(mech.MechError):
        mech.clip_entries(script.replace("!Run", "!Jog"), "hunchback")


def test_own_clip_turns_the_host_nodes_from_the_mw4_keys_and_starts_where_the_right_foot_comes_down():
    arm, anim = clip_rig(), clip_anim()
    assert mech.touchdown(arm, anim, "site_rfoot") == pytest.approx(37 / 120)
    at_root = np.array([0, 25, 5.0])
    t = mech.own_tracks(arm, anim, ["joint_root", "joint_ruleg", "joint_torso"], type("F", (), {"k": 2.0})(), at_root, 31, 10)
    assert t["joint_root"]["pos"][5] == pytest.approx(at_root + 2.0 * mech.turn((0, -0.5, 0.2 + 0.3)))  # the key against the rest offset, turned and scaled
    x, y, z, w = armature.sample_keys(*anim.channels["joint_ruleg"]["rot"], 37 / 120, True)
    assert t["joint_ruleg"]["quats"][10] == pytest.approx((-x, y, -z, w))  # frame 10 is the touchdown; the half turn about Y flips x and z
    q = np.array(t["joint_torso"]["quats"][0]) * (-1, 1, -1, 1)  # the hip (90 degrees about z), then the torso (90 degrees about x)
    rz, rx = np.array([[0, -1, 0], [1, 0, 0], [0, 0, 1]]), np.array([[1, 0, 0], [0, 0, -1], [0, 1, 0]])
    got = np.array([[1 - 2 * (q[1] ** 2 + q[2] ** 2), 2 * (q[0] * q[1] - q[2] * q[3]), 2 * (q[0] * q[2] + q[1] * q[3])],
                    [2 * (q[0] * q[1] + q[2] * q[3]), 1 - 2 * (q[0] ** 2 + q[2] ** 2), 2 * (q[1] * q[2] - q[0] * q[3])],
                    [2 * (q[0] * q[2] - q[1] * q[3]), 2 * (q[1] * q[2] + q[0] * q[3]), 1 - 2 * (q[0] ** 2 + q[1] ** 2)]])
    assert got == pytest.approx(rz @ rx, abs=1e-6)
    sys.path.insert(0, str(ROOT / "tools/mech_import"))
    import gltf_to_agl
    back = gltf_to_agl.read_agl(mech.pack_agl(t, gltf_to_agl))
    assert back["joint_root"]["pos"][5] == pytest.approx(t["joint_root"]["pos"][5]) and back["joint_ruleg"]["frames"] == 31
    arm.joints["joint_ruleg"] = armature.Joint("joint_ruleg", "joint_root", tuple(np.c_[[[0, 0, 1], [0, 1, 0], [-1, 0, 0]], (0, 0, 0)].ravel()))
    with pytest.raises(mech.MechError, match="rests rotated"):
        mech.own_tracks(arm, anim, ["joint_ruleg"], None, at_root, 31, 10)


def foot_rig(foot_y):
    """Ankle 1.3 m up, a foot joint `foot_y` up and one toe joint, all unrotated."""
    a = armature.Armature("m", "joint_world")
    for name, parent, t in (("joint_world", "", (0, 0, 0)), ("joint_lbelowankle", "joint_world", (1, 1.3, 0)),
                            ("joint_lfoot", "joint_lbelowankle", (0, foot_y - 1.3, 0.2)), ("joint_ltoe", "joint_lbelowankle", (0, foot_y - 1.3, 0.5))):
        a.joints[name] = armature.Joint(name, parent, tuple(np.c_[np.eye(3), t].ravel()))
    return a


def sole_shape(low, front):
    """A foot shell: three vertices at `low` below its joint, the last at the joint."""
    v = np.array([(-0.2, low, -0.3), (0.2, low, -0.3), (0.0, low, front), (0.0, 0.0, 0.0)], float)
    p = erf.Prim(erf.CLS_MECH, tuple(v.ravel()), tuple(np.zeros(8)), "@skin", bytes(F.ravel().tolist()), (), tuple(np.tile((0, 1, 0), 4)))
    return erf.Shape(levels=[(0.0, 1.0, [p])])


def test_a_foot_shell_goes_to_the_joint_that_puts_its_sole_on_the_ground():
    parts, foot = {"lfoot": sole_shape(-0.8, 0.4)}, ("joint_lfoot", "joint_lfoot")
    assert mech.routes(parts, foot_rig(0.8), "@skin") == {"lfoot": foot}  # sole at 0 on the foot joint, 0.5 on the ankle
    assert mech.routes(parts, foot_rig(0.0), "@skin") == {}  # the foot joint would sink it: the ankle's PARTS entry stays
    assert mech.routes({"lfoot": sole_shape(-1.3, 0.4)}, foot_rig(0.8), "@skin") == {}  # the ankle puts it on the ground
    assert mech.sole_points(parts, foot_rig(0.8), {"lfoot": foot}, "@skin")["dust_lfoot"] == pytest.approx((1.0, 0.0, 0.2 - 0.2 / 3))


def test_one_toe_joint_serves_the_back_toe_piece_and_its_clip_channel():
    arm, anim = foot_rig(0.8), type("A", (), {"channels": {"joint_ltoe": "keys"}})()
    mech.alias_toes(arm, {"walk": anim, "run": "no clip: why"}, {"lbtoe": 1})
    assert arm.joints["joint_lbtoe"] is arm.joints["joint_ltoe"] and anim.channels["joint_lbtoe"] == "keys"
    arm = foot_rig(0.8)
    mech.alias_toes(arm, {}, {"lfoot": 1})  # no toe piece: the toe joint stays the clip's alone
    assert "joint_lbtoe" not in arm.joints
