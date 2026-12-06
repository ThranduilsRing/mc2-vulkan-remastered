"""Read the application icon (RT_GROUP_ICON) sizes out of a Windows PE file; stdlib only.

Release gate: the shipped mc2.exe must carry the MC2 icon (Explorer shows the generic program icon otherwise).
Usage: pe_icon.py FILE.exe [--require 16,256]   (exit 1 when a required size is missing)
"""
from __future__ import annotations

import struct
import sys
from pathlib import Path

RT_ICON, RT_GROUP_ICON = 3, 14


def _sections(data: bytes):
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe:pe + 4] != b"PE\0\0":
        raise ValueError("not a PE file")
    nsec, = struct.unpack_from("<H", data, pe + 6)
    opt_size, = struct.unpack_from("<H", data, pe + 20)
    opt = pe + 24
    magic, = struct.unpack_from("<H", data, opt)
    dd = opt + (112 if magic == 0x20B else 96)  # data directories
    rsrc_rva, rsrc_size = struct.unpack_from("<II", data, dd + 16)
    secs = []
    for i in range(nsec):
        vsize, vaddr, rsize, rptr = struct.unpack_from("<IIII", data, opt + opt_size + 40 * i + 8)
        secs.append((vaddr, max(vsize, rsize), rptr))
    return secs, rsrc_rva, rsrc_size


def _rva_to_off(secs, rva):
    for vaddr, size, rptr in secs:
        if vaddr <= rva < vaddr + size:
            return rva - vaddr + rptr
    raise ValueError(f"RVA {rva:#x} not in any section")


def _entries(data, base, off):
    """Yield (id_or_name_offset, target, is_dir) of a resource directory at base+off."""
    n_named, n_id = struct.unpack_from("<HH", data, base + off + 12)
    for i in range(n_named + n_id):
        name, tgt = struct.unpack_from("<II", data, base + off + 16 + 8 * i)
        yield name, tgt & 0x7FFFFFFF, bool(tgt & 0x80000000)


def icon_sizes(path) -> list[int]:
    """Pixel widths of every image in the exe's first icon group (256 for the 0-encoded entry); [] if none."""
    data = Path(path).read_bytes()
    secs, rva, size = _sections(data)
    if not rva or not size:
        return []
    base = _rva_to_off(secs, rva)

    def leaf(type_id):
        """Return {resource id: bytes} for the given resource type, first language of each."""
        out = {}
        for tid, toff, tdir in _entries(data, base, 0):
            if tid != type_id or not tdir:
                continue
            for rid, roff, rdir in _entries(data, base, toff):
                if not rdir:
                    continue
                for _lang, doff, ddir in _entries(data, base, roff):
                    if ddir:
                        continue
                    drva, dsize = struct.unpack_from("<II", data, base + doff)
                    o = _rva_to_off(secs, drva)
                    out[rid] = data[o:o + dsize]
                    break
        return out

    groups = leaf(RT_GROUP_ICON)
    if not groups:
        return []
    images = leaf(RT_ICON)
    grp = groups[min(groups)] if all(isinstance(k, int) for k in groups) else next(iter(groups.values()))
    count, = struct.unpack_from("<H", grp, 4)
    sizes = []
    for i in range(count):
        w, _h, _c, _r, _p, _b, _bytes, icon_id = struct.unpack_from("<BBBBHHIH", grp, 6 + 14 * i)
        if icon_id in images:  # a group entry without its RT_ICON image is a broken icon
            sizes.append(w or 256)
    return sorted(sizes)


def main(argv=None) -> int:
    args = list(sys.argv[1:] if argv is None else argv)
    required = [16, 256]
    if "--require" in args:
        i = args.index("--require")
        required = [int(x) for x in args[i + 1].split(",")]
        del args[i:i + 2]
    sizes = icon_sizes(args[0])
    print(f"{args[0]}: icon sizes {sizes}")
    missing = [s for s in required if s not in sizes]
    if missing:
        print(f"FAIL: missing icon size(s) {missing}")
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
