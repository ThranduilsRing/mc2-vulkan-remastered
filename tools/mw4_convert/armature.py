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

import numpy as np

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


# `.mw4anim` (props.mw4 `mechs\<m>\animation\<x>_walk.mw4anim`), little-endian, every offset in the header is one less than the file offset:
#   u8 0, u32 2, u32 1, u32 0, f32 duration s, u32 file size - 1, u32 0, then u32 offsets of: channel table, names, keys, key times, stream table.
#   Channel (12 bytes): u32 name offset, u32 slot, u8 kind, 3 bytes not read. A name is a NUL-terminated `site_x`/`joint_x`, or `#` and one id byte (ANIM_JOINTS).
#   Stream table: 16 bytes not read (u32 24 or 28, ...), then records of 16 bytes to the end of the file: u32 key size, u32 key offset, u32 time offset (both from the
#   start of their block), u8 key count, u8 type, u8 type tag, u8 channel. The k-th channel owns the streams whose last byte is k (a stream of key size 28 belongs
#   to channel 0, joint_vel, which holds no motion). Size 12: position x y z; 16: rotation x y z w (unit quaternion);
#   4: one float of a site (not read). Key times are f32 seconds, one per key. The key and time bytes before the first stream belong to no stream (72 and 12 on madcat).
# Proof of the layout: every stream ends where the next begins and the last ends at the block end (madcat walk and run: 25 streams);
# the planted foot of site_lfoot and site_rfoot stands at the ground (|y| < 0.05 m) and moves 0.67 m a frame backward at a steady speed.
ANIM_JOINTS = (
    "cage", "centertorsofront", "centertorsorear", "head", "hip", "hipabove", "hipbelow", "lankle", "lbelowankle", "lbtoe", "ldleg",
    "lefttorsofront", "lfoot", "lftoe", "lgun", "lgunabove", "litoe", "lmissile", "lmleg", "lotoe", "ltoe", "luarm", "luleg", "rankle",
    "rbelowankle", "rbtoe", "rdleg", "rfoot", "rftoe", "rgun", "rgunabove", "righttorsofront", "ritoe", "rmissile", "rmleg", "root", "rotoe",
    "rtoe", "ruarm", "ruleg", "specialone", "specialtwo", "torso", "torsoabove", "torsobelow", "vel", "world")
# The id of a joint is 0x80 + its place in this list: the joint names of 119 armatures, in alphabetical order, without luarmabove, ruarmabove,
# rdtorsoport and missile. Proof: 13 joints that every mech animates (hip, lankle, ldleg, lgun, luarm, luleg, rankle, rdleg, rgun, root, ruarm,
# ruleg, torso, vel) take the ids 84 87 8a 8e 95 96 97 9a 9d a3 a6 a7 aa ad the table gives, and 3111 clips name no joint a mech's armature lacks
# (26 exceptions in 5 non-mech clips, madcat_mkii's 91 and a1 (lmissile, rmissile) and a few toes of unreadable skeletons).
ANIM_ID_BASE = 0x80
ANIM_STREAM = {12: 1, 16: 2, 4: 3}  # key size -> type tag in the stream record: position, rotation, one float


@dataclass
class Anim:
    duration: float
    channels: dict = field(default_factory=dict)  # joint or site name -> {"pos": (times, [x y z]), "rot": (times, [x y z w])}


def anim_joint(code):
    return "joint_" + ANIM_JOINTS[code - ANIM_ID_BASE] if 0 <= code - ANIM_ID_BASE < len(ANIM_JOINTS) else "unknown_%02x" % code


def parse_anim(data):
    """Anim of a `.mw4anim` entry. Strict: every offset, size and stream end must fit, else ArmatureError."""
    if len(data) < 64 or data[:13] != bytes([0, 2, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0]):
        raise ArmatureError("not a mw4anim header")
    duration, size = struct.unpack_from("<fI", data, 13)
    if size != len(data) - 1 or not 0 < duration < 60:
        raise ArmatureError("animation size %d or duration %g does not fit the file" % (size, duration))
    table, names, keys, times, end = (v + 1 for v in struct.unpack_from("<5I", data, 25))
    if not 45 < table <= names <= keys <= times <= end <= len(data) - 16 or (names - table) % 12:
        raise ArmatureError("animation offsets do not rise")
    chans = []
    for at in range(table, names, 12):
        n, slot = struct.unpack_from("<II", data, at)
        stop = data.find(b"\0", names + n)
        if not names + n < stop < keys:
            raise ArmatureError("channel name outside the name block")
        raw = data[names + n:stop]
        chans.append(anim_joint(raw[1]) if len(raw) == 2 and raw[0] == 0x23 else raw.decode("ascii", "replace"))
    count = (len(data) - end - 16) // 16
    if count < 1 or (len(data) - end - 16) % 16:
        raise ArmatureError("the stream table does not end the file")
    out = Anim(duration, {c: {} for c in chans})
    key_at, time_at = struct.unpack_from("<II", data, end + 20)  # the first stream starts after a part that no stream owns
    for i in range(count):
        size_b, ko, to, n, kind, tag, chan = struct.unpack_from("<IIIBBBB", data, end + 16 * (i + 1))
        if (ko, to) != (key_at, time_at) or chan >= len(chans) or not n or keys + ko + size_b * n > times or times + to + 4 * n > end:
            raise ArmatureError("stream %d does not follow the one before" % i)
        key_at, time_at = ko + size_b * n, to + 4 * n
        if size_b in ANIM_STREAM and ANIM_STREAM[size_b] == kind:
            t = [x for x in struct.unpack_from("<%df" % n, data, times + to)]
            k = np.frombuffer(data, "<f4", n * size_b // 4, keys + ko).reshape(n, size_b // 4).astype(float)
            if not np.isfinite(k).all() or not np.isfinite(t).all() or any(b < a for a, b in zip(t, t[1:])):
                raise ArmatureError("stream %d holds a number that is not finite or times that fall" % i)
            out.channels[chans[chan]]["pos" if size_b == 12 else "rot" if size_b == 16 else "float"] = (t, k)
        elif size_b != 28:
            raise ArmatureError("stream %d has the key size %d" % (i, size_b))
    if (key_at, time_at) != (times - keys, end - times):
        raise ArmatureError("streams end at %d and %d, blocks at %d and %d" % (key_at, time_at, times - keys, end - times))
    return out


def sample_keys(times, keys, t, rotation):
    """One key at second `t`, held outside the key times, linear between; rotations are normalised and take the short way."""
    if t <= times[0] or len(times) == 1:
        return keys[0]
    if t >= times[-1]:
        return keys[-1]
    i = int(np.searchsorted(times, t, "right")) - 1
    f = (t - times[i]) / (times[i + 1] - times[i])
    b = keys[i + 1] * (-1.0 if rotation and keys[i] @ keys[i + 1] < 0 else 1.0)
    v = keys[i] * (1 - f) + b * f
    return v / np.linalg.norm(v) if rotation else v
