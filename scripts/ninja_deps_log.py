"""ninja_deps_log.py -- read a tree's .ninja_deps directly, for deps_guard's check of objects built against another checkout's headers.

`ninja -t deps` prints every header of every object (300,000 lines for the game) and took 3 s before and 3 s after each build. Each path is in
the file once and normally none is foreign, so the lists of the objects are read only when one is.
"""
import os
import struct

import deps_guard

SIGNATURE = b"# ninjadeps\n"
VERSION = 4
_ninja_dump_scan = deps_guard.scan


def foreign_in_log(blob, root):
    """{output: first foreign dep} of a deps log (ninja's src/deps_log.cc, version 4). ValueError when it is not one."""
    if not blob.startswith(SIGNATURE) or struct.unpack_from("<i", blob, len(SIGNATURE))[0] != VERSION:
        raise ValueError("not a version 4 ninja deps log")
    at, end = len(SIGNATURE) + 4, len(blob)
    paths, lists, foreign = [], {}, {}
    while at + 4 <= end:
        size = struct.unpack_from("<I", blob, at)[0]
        at += 4
        is_list, size = size >> 31, size & 0x7FFFFFFF
        if at + size > end:
            break   # a write that a killed ninja left half done; ninja drops it too
        if is_list:   # output id, 8 bytes of mtime, dep ids; a later record of an output replaces the earlier one
            lists[struct.unpack_from("<i", blob, at)[0]] = (at + 12, (size - 12) // 4)
        else:         # path padded to 4 bytes, then ~id
            if struct.unpack_from("<I", blob, at + size - 4)[0] ^ 0xFFFFFFFF != len(paths):
                raise ValueError("ninja deps log: path record out of order")
            path = blob[at:at + size - 4].rstrip(b"\0").decode("utf-8", "replace")
            if deps_guard.is_foreign(path, root):
                foreign[len(paths)] = path
            paths.append(path)
        at += size
    found = {}
    if foreign:
        for out, (first, count) in lists.items():
            hit = next((i for i in struct.unpack_from(f"<{count}i", blob, first) if i in foreign), None)
            if hit is not None:
                found[paths[out]] = foreign[hit]
    return found


def scan(tree_path, root=None):
    """deps_guard.scan without the dump; a log this reader does not understand goes through ninja."""
    tree_path = tree_path.replace("\\", "/").rstrip("/")
    try:
        with open(f"{tree_path}/.ninja_deps", "rb") as fh:
            found = foreign_in_log(fh.read(), root or os.path.dirname(tree_path))
    except FileNotFoundError:
        return {}
    except (ValueError, struct.error, IndexError):
        return _ninja_dump_scan(tree_path, root)
    return {o: p for o, p in found.items() if os.path.isfile(os.path.join(tree_path, o))}


# guard_before and refusal_after look scan up when they run. deps_guard.py itself stays as it is: its hash is part of
# configure_ninja.launcher_rev(), so a change there would drop every tree's .ninja_deps and rebuild all of them.
deps_guard.scan = scan
