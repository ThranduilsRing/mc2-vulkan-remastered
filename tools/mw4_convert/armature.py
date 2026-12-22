"""Mech joint tree and sites from core.mw4 `<mech>.contents*` entries.

`{armature}` entry = u16 tag + n fixed 280-byte records. A record holds the child's
3x4 local matrix (row-major, translation in the last column) at record offset 28 and the
child's name (NUL-terminated) at offset 152; the bytes after the name are not interpreted.
The record list belongs to the PARENT joint named in the entry key.
`{sites}` entry = records of 6 floats (3 stored angles, 3 position), u32 name length, name, NUL.
"""
import re
import struct
from dataclasses import dataclass, field

from .vbd import Encrypted

REC = 280
MATRIX_AT = 28
NAME_AT = 152
TAG = 2


class ArmatureError(ValueError):
    pass


@dataclass
class Joint:
    name: str
    parent: str  # "" for the root
    matrix: tuple  # 12 floats, row-major 3x4 (translation = indices 3, 7, 11)


@dataclass
class Site:
    name: str
    angles: tuple
    position: tuple


@dataclass
class Armature:
    mech: str
    root: str
    joints: dict = field(default_factory=dict)
    sites: dict = field(default_factory=dict)  # joint name -> [Site]
    site_links: dict = field(default_factory=dict)  # joint name -> [site names in its armature entry]

    def validate(self):
        """One root, every joint reaches the root, no cycle."""
        roots = [j for j in self.joints.values() if not j.parent]
        if len(roots) != 1 or roots[0].name != self.root:
            raise ArmatureError("expected exactly one root %r, found %r" % (self.root, [j.name for j in roots]))
        for j in self.joints.values():
            seen = set()
            cur = j
            while cur.parent:
                if cur.name in seen:
                    raise ArmatureError("cycle through %s" % cur.name)
                seen.add(cur.name)
                if cur.parent not in self.joints:
                    raise ArmatureError("%s has unknown parent %s" % (cur.name, cur.parent))
                cur = self.joints[cur.parent]
            if cur.name != self.root:
                raise ArmatureError("%s does not reach the root" % j.name)

    def match_part(self, part):
        """Joint for a mesh part name such as m3_lbtoe, m3_lbtoe_dam or argus_cage; else None."""
        base = part.lower()
        if base.endswith("_dam"):
            base = base[:-4]
        tail = base.split("_", 1)[1] if "_" in base else base
        for cand in ("joint_" + tail,):
            if cand in self.joints:
                return cand
        return None


def parse_records(data):
    """[(name, 12-tuple)] from an {armature} entry; strict size."""
    if len(data) < TAG + REC or (len(data) - TAG) % REC:
        raise ArmatureError("armature entry size %d is not %d + n*%d" % (len(data), TAG, REC))
    out = []
    for at in range(TAG, len(data), REC):
        rec = data[at:at + REC]
        m = struct.unpack_from("<12f", rec, MATRIX_AT)
        if any(x != x or abs(x) > 1e6 for x in m):
            raise ArmatureError("bad matrix at %d" % at)
        end = rec.find(b"\0", NAME_AT)
        name = rec[NAME_AT:end].decode("ascii", "replace") if end > NAME_AT else ""
        if not re.fullmatch(r"(joint|site)_[a-z0-9_]+", name):
            raise ArmatureError("bad record name %r at %d" % (name, at))
        out.append((name, m))
    return out


def parse_sites(data):
    out = []
    p = 0
    while p < len(data):
        if p + 28 > len(data):
            raise ArmatureError("truncated site record")
        f = struct.unpack_from("<6f", data, p)
        n = struct.unpack_from("<I", data, p + 24)[0]
        p += 28
        if n < 1 or n > 128 or p + n + 1 > len(data) or data[p + n] != 0:
            raise ArmatureError("bad site name length %d" % n)
        name = data[p:p + n].decode("ascii", "replace")
        if not re.fullmatch(r"site_[a-z0-9_]+", name):
            raise ArmatureError("bad site name %r" % name)
        out.append(Site(name, f[:3], f[3:]))
        p += n + 1
    return out


def read_armature(vbd, mech):
    """Armature of `mech` from an opened core.mw4. Raises on any mismatch or an Encrypted entry."""
    sep = chr(92)
    prefix = ("mechs%s%s%s%s.contents" % (sep, mech, sep, mech)).lower()
    base = vbd.read(vbd.by_name[prefix].name if prefix in vbd.by_name else prefix)
    if isinstance(base, Encrypted):
        raise ArmatureError("encrypted")
    top = parse_records(base)
    if len(top) != 1 or not top[0][0].startswith("joint_"):
        raise ArmatureError("unexpected base .contents records")
    arm = Armature(mech, top[0][0])
    arm.joints[arm.root] = Joint(arm.root, "", top[0][1])
    for e in vbd.entries:
        low = e.name.lower()
        if not low.startswith(prefix + "[joint_"):
            continue
        m = re.fullmatch(re.escape(prefix) + r"\[(joint_[a-z0-9_]+)\]\{(armature|sites)\}", low)
        if not m:
            raise ArmatureError("unrecognised entry %r" % e.name)
        owner, kind = m.group(1), m.group(2)
        data = vbd.read(e)
        if isinstance(data, Encrypted):
            raise ArmatureError("encrypted %s" % e.name)
        if kind == "sites":
            arm.sites[owner] = parse_sites(data)
            continue
        for name, mat in parse_records(data):
            if name.startswith("site_"):
                arm.site_links.setdefault(owner, []).append(name)
            elif name in arm.joints:
                raise ArmatureError("joint %s listed twice" % name)
            else:
                arm.joints[name] = Joint(name, owner, mat)
    arm.validate()
    return arm
