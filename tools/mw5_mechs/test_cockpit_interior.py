"""Trigger paths: tools/mw5_mechs/** and tools/mw5_kit/extract/**.

Attach maths and eye placement of the first-person cockpit interior. Synthetic skeletons plus recorded NUMBERS only (bone bind positions,
mesh and head extents in metres); no MW5 bytes. Fixture-gated test reads the C# --fixture output (MW5_SYNTHETIC_FIXTURE).
"""
import json
import math
import os
import struct
import tempfile
import unittest
from pathlib import Path

import numpy as np

from tools.mw5_mechs import cockpit_interior as ci
from tools.mw5_mechs.from_native import read_statics

RECIPES = Path(__file__).parent / "recipes"


def rot_y(a):
    return [0, math.sin(a / 2), 0, math.cos(a / 2)]


def rot_z(a):
    return [0, 0, math.sin(a / 2), math.cos(a / 2)]


def chain(bone_t, twist=0.0, pitch=0.0):
    """mw5_forward > Root > Torso_Twist > Torso_Pitch (at the torso pivot) > j_COCKPIT; bind translations sum to bone_t.

    The real bone's bind frame is the body frame turned -90 degrees about the vertical: bone -Z (the interior's forward) is the mech's +X."""
    pivot = [0.0, bone_t[1] - 1.0, 0.0]
    return [
        {"name": "mw5_forward", "rotation": rot_y(-math.pi / 2), "children": [1]},
        {"name": "Root", "children": [2]},
        {"name": "Torso_Twist", "translation": pivot, "rotation": rot_y(twist), "children": [3]},
        {"name": "Torso_Pitch", "rotation": rot_z(pitch), "children": [4]},
        {"name": ci.BONE, "translation": [bone_t[0], 1.0, bone_t[2]], "rotation": rot_y(-math.pi / 2)},
    ]


# Recorded from the imported body GLBs (bone bind world in the stored X-forward frame) and the pak interior meshes.
# interior mesh bounds (glTF basis, m, before scale/offset); hull = bounds of body vertices within 3 m of the eye.
RECORDED = {
    "javelin": dict(bone=[0.804, 11.437, 0.0], eye=[0.504, 11.55, 0.012], mesh=([-1.907, -1.554, -1.281], [1.907, 1.746, 1.446]),
                    hull=([-1.97, 8.64, -2.77], [1.83, 12.23, 2.79])),
    "hunchback": dict(bone=[1.652, 12.761, -0.002], eye=[1.094, 12.475, -0.001], mesh=([-1.132, -1.395, -1.333], [1.264, 1.272, 1.031]),
                      hull=([-1.81, 9.73, -2.8], [3.44, 13.88, 2.77])),
    "atlas": dict(bone=[1.837, 16.667, -0.692], eye=[1.837, 16.671, -0.87], mesh=([-1.363, -1.418, -1.191], [2.165, 1.037, 1.359]),
                  hull=([-1.06, 13.86, -3.61], [2.74, 18.26, 1.79])),
}


def recipe(name):
    return json.loads((RECIPES / f"{name}.json").read_text())


class AttachTests(unittest.TestCase):
    def test_attach_matrix_is_scale_then_offset_in_gltf_basis(self):
        cfg = {"scale": .35, "offset_cm": [100, 200, 300], "camera_cm": [0, 0, 1]}
        m = ci.attach_matrix(cfg)
        self.assertTrue(np.allclose(m[:3, 3], [1, 3, 2]))        # (x, z, y) * 0.01
        self.assertTrue(np.allclose(m[:3, :3], np.eye(3) * .35))
        eye = ci.eye_in_bone(cfg)
        self.assertTrue(np.allclose(eye, [1, 3 + .0035, 2]))

    def test_config_requires_every_key_and_a_sane_scale(self):
        base = {"mesh": "a", "glass": "b", "scale": .35, "offset_cm": [0, 0, 0], "camera_cm": [0, 0, 1]}
        self.assertEqual(ci.config({"cockpit_interior": base}), base)
        self.assertIsNone(ci.config({}))
        for key in base:
            with self.assertRaises(ValueError):
                ci.config({"cockpit_interior": {k: v for k, v in base.items() if k != key}})
        with self.assertRaises(ValueError):
            ci.config({"cockpit_interior": {**base, "scale": 9}})

    def test_every_recipe_with_an_interior_is_complete(self):
        found = 0
        for path in sorted(RECIPES.glob("*.json")):
            cfg = ci.config(json.loads(path.read_text()))
            if cfg is not None:
                found += 1
                self.assertTrue(cfg["mesh"].endswith("_Cockpit_SKM." + cfg["mesh"].rsplit(".", 1)[-1]), path.name)
                self.assertIn("Glass", cfg["glass"], path.name)
        self.assertGreaterEqual(found, 40)

    def test_interior_follows_torso_twist_and_pitch(self):
        cfg = recipe("javelin")["cockpit_interior"]
        bind = chain([.804, 11.437, 0.0])
        pts = np.array([[0, 0, 0], [0, 0, -1.0]])                # mesh origin and 1 m along the mesh's forward (-Z)
        rest = ci.to_world(pts, cfg, ci.bone_world(bind))
        # Twist 30 degrees about the vertical axis through the torso pivot: every point rotates with the torso.
        a = math.radians(30)
        twisted = ci.to_world(pts, cfg, ci.bone_world(chain([.804, 11.437, 0.0], twist=a)))
        pivot = np.array([0, 10.437, 0])
        c, s = math.cos(a), math.sin(a)
        ry = np.array([[c, 0, s], [0, 1, 0], [-s, 0, c]])
        self.assertTrue(np.allclose(twisted, (rest - pivot) @ ry.T + pivot, atol=1e-6))
        # Pitch 10 degrees about the torso lateral axis (Z) through the pivot.
        b = math.radians(10)
        pitched = ci.to_world(pts, cfg, ci.bone_world(chain([.804, 11.437, 0.0], pitch=b)))
        c, s = math.cos(b), math.sin(b)
        rz = np.array([[c, -s, 0], [s, c, 0], [0, 0, 1]])
        self.assertTrue(np.allclose(pitched, (rest - pivot) @ rz.T + pivot, atol=1e-6))
        self.assertFalse(np.allclose(pitched, rest))
        # The eye follows too, and keeps its distance from the pivot.
        e0, e1 = ci.eye_world(bind, cfg), ci.eye_world(chain([.804, 11.437, 0.0], twist=a), cfg)
        self.assertAlmostEqual(np.linalg.norm(e0 - pivot), np.linalg.norm(e1 - pivot), places=6)
        self.assertFalse(np.allclose(e0, e1))

    def test_bind_world_skips_the_forward_node_and_bone_forward_is_mech_forward(self):
        w = ci.bone_world(chain([.804, 11.437, 0.0]))
        self.assertTrue(np.allclose(w[:3, 3], [.804, 11.437, 0.0]))
        self.assertTrue(np.allclose(w[:3, :3] @ [0, 0, -1], [1, 0, 0]))      # recorded: bone -Z -> mech +X, +Y stays up
        self.assertTrue(np.allclose(w[:3, :3] @ [0, 1, 0], [0, 1, 0]))


class ForwardYawTests(unittest.TestCase):
    """The Atlas interior ships facing +X, the Javelin and Hunchback facing -Y; the attach turns every mesh onto -Y."""

    ROOT = {"javelin": [-2.16e-17, 2.16e-17, -0.7071046, 0.7071089], "hunchback": [-2.16e-17, 2.16e-17, -0.7071046, 0.7071089],
            "atlas": [-3.06e-17, -2.68e-24, 8.74e-08, 1.0]}     # recorded pak Root_bone reference rotations (x, y, z, w)

    def test_yaw_from_the_root_bone(self):
        got = {n: ci.forward_yaw_deg({"bones": [{"rotation": q}]}) for n, q in self.ROOT.items()}
        self.assertEqual(got, {"javelin": 0.0, "hunchback": 0.0, "atlas": -90.0})
        self.assertEqual({n: recipe(n)["cockpit_interior"].get("yaw_deg", 0.0) for n in self.ROOT}, got)

    def test_atlas_forward_x_lands_on_mech_forward(self):
        cfg = recipe("atlas")["cockpit_interior"]
        d = ci.attach_matrix(cfg)[:3, :3] @ np.array([1.0, 0, 0])      # mesh +X, scaled
        self.assertTrue(np.allclose(d / np.linalg.norm(d), [0, 0, -1], atol=1e-9))
        up = ci.attach_matrix(cfg)[:3, :3] @ np.array([0, 1.0, 0])
        self.assertTrue(np.allclose(up / np.linalg.norm(up), [0, 1, 0], atol=1e-9))   # stays level
        j = ci.attach_matrix(recipe("javelin")["cockpit_interior"])[:3, :3] @ np.array([0, 0, -1.0])
        self.assertTrue(np.allclose(j / np.linalg.norm(j), [0, 0, -1], atol=1e-9))     # a -Y mesh is untouched


class EyeInHeadTests(unittest.TestCase):
    """The eye lands where the body hull has a head around it, and the whole interior sits inside the local hull."""

    def check(self, name):
        rec = RECORDED[name]
        cfg = recipe(name)["cockpit_interior"]
        nodes = chain(rec["bone"])
        eye = ci.eye_world(nodes, cfg)
        self.assertTrue(np.allclose(eye, rec["eye"], atol=2e-3), (name, eye))
        lo, hi = map(np.array, rec["mesh"])
        corners = np.array([[x, y, z] for x in (lo[0], hi[0]) for y in (lo[1], hi[1]) for z in (lo[2], hi[2])])
        world = ci.to_world(corners, cfg, ci.bone_world(nodes))
        wlo, whi = world.min(0), world.max(0)
        hlo, hhi = map(np.array, rec["hull"])
        self.assertTrue((wlo > hlo).all() and (whi < hhi).all(), (name, wlo, whi))     # interior inside the head hull
        self.assertTrue((eye > wlo).all() and (eye < whi).all(), (name, eye))          # eye inside the interior
        self.assertLess(np.linalg.norm(eye - np.array(rec["bone"])), 1.0)              # a seat's distance from the bone

    def test_javelin(self):
        self.check("javelin")

    def test_hunchback(self):
        self.check("hunchback")

    def test_atlas(self):
        self.check("atlas")

    def test_scale_035_is_javelin_only(self):
        scales = {n: recipe(n)["cockpit_interior"]["scale"] for n in RECORDED}
        self.assertEqual(scales, {"javelin": .35, "hunchback": .6, "atlas": .4})

    def test_interior_height_fits_the_hull_at_blueprint_scale(self):
        # Javelin: interior 1.16 m tall at 0.35; the head hull is 3.6 m tall here, a 0.44 scale would still fit but 0.35 is the blueprint's.
        lo, hi = map(np.array, RECORDED["javelin"]["mesh"])
        self.assertLess((hi - lo)[1] * .35, 1.5)


@unittest.skipUnless(os.environ.get("MW5_SYNTHETIC_FIXTURE"), "requires C# --fixture output; see tools/mw5_kit/README.md")
class StaticFixtureTests(unittest.TestCase):
    def test_static_mesh_is_read_with_sections_and_winding(self):
        statics = read_statics(Path(os.environ["MW5_SYNTHETIC_FIXTURE"]))
        glass = statics["/Game/Fixture/Glass_STM.Glass_STM"]
        self.assertEqual(len(glass["positions"]), 4)
        self.assertEqual(len(glass["indices"]), 6)
        self.assertEqual([s["indexCount"] for s in glass["sections"]], [3, 3])


class GlbTests(unittest.TestCase):
    def test_glb_container_roundtrip_and_skin(self):
        g = ci.Glb()
        a = g.accessor(np.array([[0, 0, 0], [1, 2, 3]], np.float32), 5126, "VEC3", 34962, True)
        g.doc["nodes"] = [{"name": "n"}]
        g.doc["scenes"] = [{"nodes": [0]}]
        with tempfile.TemporaryDirectory() as d:
            out = Path(d) / "x.glb"
            g.write(out)
            data = out.read_bytes()
        magic, version, length = struct.unpack("<4sII", data[:12])
        self.assertEqual((magic, version, length), (b"glTF", 2, len(data)))
        jl = struct.unpack("<I", data[12:16])[0]
        doc = json.loads(data[20:20 + jl])
        self.assertEqual(doc["accessors"][a]["max"], [1, 2, 3])
        self.assertEqual(len(data) % 4, 0)

    def test_masked_parents_get_alpha_mask(self):
        with tempfile.TemporaryDirectory() as d:
            n = Path(d)
            (n / "mesh_materials.json").write_text(json.dumps(["MaterialInstanceConstant'a/b.b'", "Material'a/c.c'"]))
            (n / "materials.json").write_text(json.dumps([
                {"asset": "a/b.b", "parent": "Basemech_Cockpit_Alpha_MTL", "scalars": [], "textures": [{"name": "BaseColor", "asset": "x.t_clr"}]},
                {"asset": "a/c.c", "parent": None, "baseMaterial": True, "scalars": [], "textures": [{"name": "ORM", "asset": "x.t_orm"}]}]))
            (n / "textures.json").write_text(json.dumps([{"asset": "x.T_CLR", "file": "t/clr.png"}, {"asset": "x.T_ORM", "file": "t/orm.png"}]))
            slots = ci.slot_materials(n)
        self.assertEqual([s["alpha"] for s in slots], ["MASK", "OPAQUE"])
        self.assertEqual(slots[0]["textures"], {"alb": "t/clr.png"})
        self.assertEqual(slots[1]["textures"], {"orm": "t/orm.png"})


if __name__ == "__main__":
    unittest.main()
