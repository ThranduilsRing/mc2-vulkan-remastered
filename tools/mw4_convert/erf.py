"""ERF shape reader: prim classes 0x66 (mech part) and 0x68 (terrain tile).

All counts and offsets are untrusted: every read is bounds-checked and a mismatch
raises ErfError. Class 0x67 reads like 0x68.
"""
import struct
from dataclasses import dataclass, field

MAX_COUNT = 1 << 22
CLS_MECH = 0x66
CLS_TERRAIN = 0x68
CLS_PATCH = 0x67  # read like 0x68 (colsm02 aa.erf: 25 vertices, then the same fields)
SHAPE_LIST = 0x4B
RLM = b"#RLM"
NODE_LEVELS = 0x90  # node class whose shape starts with a near/far level header


class ErfError(ValueError):
    pass


@dataclass
class Prim:
    cls: int
    verts: tuple  # flat x,y,z floats
    uvs: tuple  # flat u,v floats (empty or nv pairs)
    texture: str
    indices: bytes
    planes: tuple  # flat a,b,c,d floats, 4 per triangle
    normals: tuple = ()  # class 0x66 only, flat
    detail_texture: str = ""  # class 0x68 only


@dataclass
class Shape:
    levels: list = field(default_factory=list)  # [(near, far, [Prim])]; terrain has one (0, 0)
    end: int = 0


class _R:
    def __init__(self, d, pos=0):
        self.d = d
        self.p = pos

    def need(self, n):
        if n < 0 or self.p + n > len(self.d):
            raise ErfError("read of %d bytes at %d past end %d" % (n, self.p, len(self.d)))

    def u8(self):
        self.need(1)
        v = self.d[self.p]
        self.p += 1
        return v

    def u32(self):
        self.need(4)
        v = struct.unpack_from("<I", self.d, self.p)[0]
        self.p += 4
        return v

    def f32(self):
        self.need(4)
        v = struct.unpack_from("<f", self.d, self.p)[0]
        self.p += 4
        return v

    def floats(self, n):
        self.need(4 * n)
        v = struct.unpack_from("<%df" % n, self.d, self.p)
        self.p += 4 * n
        return v

    def raw(self, n):
        self.need(n)
        v = self.d[self.p:self.p + n]
        self.p += n
        return v

    def count(self, limit=MAX_COUNT):
        n = self.u32()
        if n > limit:
            raise ErfError("count %d too large at %d" % (n, self.p - 4))
        return n

    def name(self):
        n = self.count(512)
        raw = self.raw(n)
        try:
            return raw.decode("ascii")
        except UnicodeDecodeError:
            raise ErfError("non-ascii name at %d" % (self.p - n))


def _prim(r):
    cls = r.u32()
    if cls not in (CLS_MECH, CLS_TERRAIN, CLS_PATCH):
        raise ErfError("unsupported prim class 0x%x at %d" % (cls, r.p - 4))
    nv = r.count()
    verts = r.floats(3 * nv)
    nuv = r.count()
    if nuv not in (0, nv):
        raise ErfError("uv count %d != vertex count %d" % (nuv, nv))
    uvs = r.floats(2 * nuv)
    r.raw(25)
    tex = r.name()
    r.raw(5)
    ni = r.count()
    idx = r.raw(ni)
    if ni % 3 or (nv and ni and max(idx) >= nv):
        raise ErfError("bad index list (ni=%d nv=%d)" % (ni, nv))
    ntri = r.count()
    if ntri != ni // 3:
        raise ErfError("plane count %d != triangles %d" % (ntri, ni // 3))
    planes = r.floats(4 * ntri)
    normals = ()
    detail = ""
    if cls == CLS_MECH:
        if r.u32() != 0:
            raise ErfError("nonzero word before normals at %d" % (r.p - 4))
        nn = r.count()
        if nn != nv:
            raise ErfError("normal count %d != vertex count %d" % (nn, nv))
        normals = r.floats(3 * nn)
    return Prim(cls, verts, uvs, tex, idx, planes, normals, detail), r


def _prims(r):
    if r.u32() != SHAPE_LIST:
        raise ErfError("shape list tag missing at %d" % (r.p - 4))
    n = r.u8()
    out = []
    for _ in range(n):
        p, r = _prim(r)
        out.append(p)
        if p.cls in (CLS_TERRAIN, CLS_PATCH):
            break  # terrain tail is skipped by the caller using the shape size
    return out, n


def parse_mech_part(data):
    """A mech part: header node, one #RLM shape with detail levels, exact last byte or raise."""
    if data[:4] != b"#FRE":
        raise ErfError("not #FRE")
    at = data.find(RLM)
    if at < 0:
        raise ErfError("no #RLM")
    r = _R(data, at + 4)
    if r.u32() != 18:
        raise ErfError("unexpected #RLM version")
    shape = Shape()
    near = far = 0.0
    node = struct.unpack_from("<I", data, 8)[0] if len(data) >= 12 else 0
    if node == NODE_LEVELS:
        near, far = r.f32(), r.f32()
    r.u32()  # shape size field, not trusted
    while True:
        prims, n = _prims(r)
        if len(prims) != n:
            raise ErfError("short prim list")
        shape.levels.append((near, far, prims))
        if len(r.d) - r.p < 12:
            break
        near, far = r.f32(), r.f32()
        r.u32()  # size of the next level, not trusted
        if not (near == near and far == far):
            raise ErfError("NaN level range")
    if r.p != len(data):
        raise ErfError("part ends at %d, file is %d bytes" % (r.p, len(data)))
    shape.end = r.p
    return shape


@dataclass
class Terrain:
    shapes: list  # one Prim per shape
    covered: int  # bytes inside shapes (from the shape list tag to the size-field end)
    total: int

    @property
    def uncovered(self):
        return self.total - self.covered


def parse_terrain_tile(data):
    """Terrain tile: every `#RLM` 18 shape found by its marker; each shape's own size field
    bounds the skipped tail (second state, detail texture, bounds, corner points).
    The bytes outside the shapes are reported, not interpreted."""
    if data[:4] != b"#FRE":
        raise ErfError("not #FRE")
    shapes = []
    covered = 0
    at = 0
    while True:
        at = data.find(RLM + struct.pack("<I", 18), at)
        if at < 0:
            break
        r = _R(data, at + 8)
        size = r.u32()
        start = r.p
        end = start + size
        if data[start:start + 4] != struct.pack("<I", SHAPE_LIST):
            at += 8  # an #RLM block without a shape list (a header node): left uncovered
            continue
        if end > len(data):
            raise ErfError("shape at %d overruns file" % at)
        prims, n = _prims(r)
        if n != 1 or len(prims) != 1 or prims[0].cls not in (CLS_TERRAIN, CLS_PATCH):
            raise ErfError("terrain shape at %d is not one 0x67 or 0x68 prim" % at)
        if r.p > end:
            raise ErfError("prim at %d overruns its shape size" % at)
        shapes.append(prims[0])
        covered += end - at
        at = end
    if not shapes:
        raise ErfError("no terrain shapes")
    return Terrain(shapes, covered, len(data))
