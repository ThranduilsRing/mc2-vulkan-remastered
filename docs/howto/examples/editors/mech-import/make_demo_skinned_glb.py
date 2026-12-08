"""Write a tiny skinned GLB (a torso box and an arm box on a two-bone skeleton) for the mech_import walkthrough.

The parts are modelled around the origin and only the skeleton moves them, the way the ripped mech assets are built.
Usage: py -3 make_demo_skinned_glb.py out.glb
"""
import json
import struct
import sys

import numpy as np


def box(cx, cy, cz, sx, sy, sz):
    """Eight corners and twelve triangles of an axis-aligned box."""
    corners = np.array([[x, y, z] for x in (-1, 1) for y in (-1, 1) for z in (-1, 1)], dtype=np.float32)
    corners = corners * np.array([sx, sy, sz], dtype=np.float32) / 2 + np.array([cx, cy, cz], dtype=np.float32)
    faces = [(0, 1, 3), (0, 3, 2), (4, 6, 7), (4, 7, 5), (0, 4, 5), (0, 5, 1),
             (2, 3, 7), (2, 7, 6), (0, 2, 6), (0, 6, 4), (1, 5, 7), (1, 7, 3)]
    return corners, np.array(faces, dtype=np.uint32)


def main(out):
    torso_v, torso_f = box(0, 0, 0, 2.0, 3.0, 1.2)      # torso: bone 0
    arm_v, arm_f = box(0, 0, 0, 0.6, 2.0, 0.6)           # arm: bone 1, piled at the origin
    pos = np.vstack([torso_v, arm_v]).astype("<f4")
    idx = np.vstack([torso_f, arm_f + len(torso_v)]).astype("<u4").ravel()
    joints = np.zeros((len(pos), 4), dtype="<u2")
    joints[len(torso_v):, 0] = 1
    weights = np.zeros((len(pos), 4), dtype="<f4")
    weights[:, 0] = 1.0
    uv = (pos[:, :2] * 0.25 + 0.5).astype("<f4")
    ibm = np.stack([np.eye(4, dtype="<f4")] * 2)         # identity: the skeleton alone places the parts
    blobs = [pos.tobytes(), joints.tobytes(), weights.tobytes(), uv.tobytes(), idx.tobytes(), ibm.tobytes()]
    blob, views = b"", []
    for b in blobs:
        views.append({"buffer": 0, "byteOffset": len(blob), "byteLength": len(b)})
        blob += b + b"\x00" * ((4 - len(b) % 4) % 4)
    n = len(pos)
    acc = [
        {"bufferView": 0, "componentType": 5126, "count": n, "type": "VEC3", "min": pos.min(0).tolist(), "max": pos.max(0).tolist()},
        {"bufferView": 1, "componentType": 5123, "count": n, "type": "VEC4"},
        {"bufferView": 2, "componentType": 5126, "count": n, "type": "VEC4"},
        {"bufferView": 3, "componentType": 5126, "count": n, "type": "VEC2"},
        {"bufferView": 4, "componentType": 5125, "count": int(idx.size), "type": "SCALAR"},
        {"bufferView": 5, "componentType": 5126, "count": 2, "type": "MAT4"},
    ]
    doc = {
        "asset": {"version": "2.0", "generator": "howto demo"},
        "scene": 0, "scenes": [{"nodes": [0, 2]}],
        "nodes": [
            {"name": "bone_torso", "children": [1]},
            {"name": "bone_arm", "translation": [1.6, 0.5, 0.0]},
            {"name": "demo_mech", "mesh": 0, "skin": 0},
        ],
        "meshes": [{"name": "demo_body", "primitives": [{"attributes": {"POSITION": 0, "JOINTS_0": 1, "WEIGHTS_0": 2, "TEXCOORD_0": 3}, "indices": 4}]}],
        "skins": [{"joints": [0, 1], "inverseBindMatrices": 5}],
        "buffers": [{"byteLength": len(blob)}], "bufferViews": views, "accessors": acc,
    }
    j = json.dumps(doc).encode()
    j += b" " * ((4 - len(j) % 4) % 4)
    glb = struct.pack("<III", 0x46546C67, 2, 12 + 8 + len(j) + 8 + len(blob))
    glb += struct.pack("<II", len(j), 0x4E4F534A) + j + struct.pack("<II", len(blob), 0x004E4942) + blob
    open(out, "wb").write(glb)
    print("wrote", out)


if __name__ == "__main__":
    main(sys.argv[1])
