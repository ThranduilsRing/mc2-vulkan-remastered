"""Terrain packet (packet 0 of a mission .pak): one PostcompVertex per lattice vertex.

Taken from the MC1 converter (branch claude/mc1-port-play-1222, tools/mc1_convert/emit.py
terrain_packet and _template_pak_vertex), which writes any height. tools/mapgen's writer does not:
it refuses hills outside its biome. Three changes: normals come from the height slope instead of
straight up, water is set where the ground lies at or below the map's water level, and no vertex carries an overlay texture (texture 0xFFFF0000).
"""
import numpy as np

from . import heights as hts


WATER_SLACK_WU = 0.5  # MW4 maps lay their water surface at the level itself: the ground there reads the level to the float


class PacketError(ValueError):
    pass


def vertex_sample(template_pak):
    """A plain stock vertex (no overlay texture, no water) of the template mission's packet 0."""
    from tools.mapgen.extract import VERTEX
    from tools.mission_codec import packet
    source = np.frombuffer(packet(template_pak, 0), VERTEX)
    choices = source[(source["type"] == 2) & ((source["texture"] >> 16) == 65535) & ((source["water"] & 1) == 0)]
    if not len(choices):
        raise PacketError("stock mission has no plain vertex")
    return choices[0]


def terrain_packet(heights, types, sample, water_wu=None):
    """bytes of packet 0. heights: float32 [n, n] world units, row 0 north; types: uint32 [n, n].
    `water_wu`: the water level; a vertex at or below it gets the water bit (bit 1)."""
    from tools.mapgen.extract import VERTEX
    h = np.asarray(heights, np.float32)
    if h.ndim != 2 or h.shape[0] != h.shape[1] or not np.isfinite(h).all():
        raise PacketError("bad height grid")
    v = np.empty(h.shape, VERTEX)
    v[:] = sample
    dr, dc = np.gradient(h.astype(np.float64), hts.SPACING)
    nrm = np.stack((-dc, dr, np.ones_like(dr)), -1)  # row grows south, so north is -row
    v["normal"] = nrm / np.linalg.norm(nrm, axis=-1, keepdims=True)
    v["height"] = h
    v["type"] = types
    v["texture"] = 0xFFFF0000
    for f in ("selected", "shadow", "highlight", "water"):
        v[f] = 0
    if water_wu is not None:
        v["water"] = (h <= water_wu + WATER_SLACK_WU).astype(np.uint8)
    return v.tobytes()


def read_heights(pak):
    """float32 [n, n] heights of a mission .pak's packet 0."""
    from tools.mapgen.extract import VERTEX
    from tools.mission_codec import packet
    v = np.frombuffer(packet(pak, 0), VERTEX)
    n = int(round(len(v) ** 0.5))
    if n * n != len(v):
        raise PacketError("packet 0 is not square: %d vertices" % len(v))
    return v["height"].reshape(n, n).copy()
