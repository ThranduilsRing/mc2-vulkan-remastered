"""Lint a mech glb against the node rules the engine importer needs.

A rigid-import mech is a glb whose node names are the TG shape ids that
animation clips (.agl) bind to. This checks the things that otherwise fail
silently in game (a part that never moves, a weapon with no socket):

  * node names are unique and fit the 24 usable bytes of a TG node id
  * every mesh node and every helper (extras {"mc2_helper": true}) has a name
  * with --host <stock>.tgl: every host node is present with the same parent
    (so the host's animation clips drive the new mesh), and extra nodes are
    reported as warnings
  * LOD siblings (<stem>_lod1.glb ...) next to the file carry the same nodes

Usage: py -3 tools/mech_import/lint_rig.py mech.glb [--host werewolf.tgl]
Exit status 0 = clean, 1 = errors (warnings never fail).
"""
import argparse
import json
import struct
import sys
from pathlib import Path

NAME_MAX = 24  # TG_NODE_ID is 25 bytes including the terminator
# Stock headlight rig: unanimated, so a new mech may leave it out.
OPTIONAL_HOST_NODES = {"Spot_WW", "SLCircle_anubis", "Spotlight_WW"}


def load_glb_json(path):
    data = Path(path).read_bytes()
    if data[:4] != b"glTF":
        raise ValueError(f"{path}: not a binary glTF (.glb)")
    ln, kind = struct.unpack_from("<II", data, 12)
    if kind != 0x4E4F534A:
        raise ValueError(f"{path}: first chunk is not JSON")
    return json.loads(data[20:20 + ln].decode("utf-8"))


def rig_nodes(doc):
    """name -> (parent name or None, is_mesh, is_helper) for every named node."""
    nodes = doc.get("nodes", [])
    parent = {}
    for i, nd in enumerate(nodes):
        for c in nd.get("children", []):
            parent[c] = i
    out, problems = {}, []
    for i, nd in enumerate(nodes):
        is_mesh = "mesh" in nd
        is_helper = bool((nd.get("extras") or {}).get("mc2_helper"))
        if not (is_mesh or is_helper):
            continue  # plain grouping node, not a TG node
        name = nd.get("name", "")
        if not name:
            problems.append(f"node {i}: mesh/helper node without a name")
            continue
        p = parent.get(i)
        # skip unflagged, mesh-less grouping parents when naming the parent
        while p is not None and not ("mesh" in nodes[p] or (nodes[p].get("extras") or {}).get("mc2_helper")):
            p = parent.get(p)
        if name in out:
            problems.append(f"duplicate node name '{name}'")
        out[name] = (nodes[p].get("name") if p is not None else None, is_mesh, is_helper)
    return out, problems


def lint(glb, host_tgl=None):
    errors, warnings = [], []
    doc = load_glb_json(glb)
    nodes, problems = rig_nodes(doc)
    errors += problems
    if not nodes:
        errors.append("no mesh or helper nodes")
    for name in nodes:
        if len(name.encode("utf-8")) > NAME_MAX:
            errors.append(f"node name '{name}' is longer than {NAME_MAX} bytes")
    if host_tgl:
        sys.path.insert(0, str(Path(__file__).resolve().parent))
        import tgl_nodes
        host = tgl_nodes.parse_tgl(Path(host_tgl).read_bytes())
        hnodes = {n["id"]: n["parent"] for n in host["nodes"]}
        for hid, hparent in hnodes.items():
            if hid not in nodes:
                if hid in OPTIONAL_HOST_NODES:
                    continue
                errors.append(f"host node '{hid}' missing (clips for it will not move anything)")
            else:
                got = nodes[hid][0]
                want = None if hparent in ("", "None") else hparent
                if got != want:
                    errors.append(f"node '{hid}' parent is {got!r}, host has {want!r}")
        for name in nodes:
            if name not in hnodes:
                warnings.append(f"node '{name}' is not in the host skeleton (static, never animated)")
    base = Path(glb)
    for sib in sorted(base.parent.glob(base.stem + "_lod*.glb")):
        snodes, sprob = rig_nodes(load_glb_json(sib))
        errors += [f"{sib.name}: {p}" for p in sprob]
        if set(snodes) != set(nodes):
            errors.append(f"{sib.name}: node set differs from {base.name}: "
                          f"{sorted(set(snodes) ^ set(nodes))}")
    return errors, warnings


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("glb")
    ap.add_argument("--host", help="stock .tgl whose skeleton and animations are borrowed (AnimHost)")
    a = ap.parse_args(argv)
    errors, warnings = lint(a.glb, a.host)
    for w in warnings:
        print("warning:", w)
    for e in errors:
        print("error:", e)
    print(f"[LINT_RIG] {a.glb}: {len(errors)} error(s), {len(warnings)} warning(s)")
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
