#!/usr/bin/env python3
"""object_sources.py -- prove that an object was compiled from the source files of THIS checkout.

WHY (12-22): the shared compile cache handed out an object that did not match its source. sccache makes the key from cl's preprocessor run and
THEN lets cl read the source files again; when git switches the tree between the two, the object of the old header is stored under the key of
the new one, and every checkout that asks for that key gets it. The client that caused it cannot repair the entry (its tree makes another key
by now), and it may be dead while its sccache client goes on, so the check sits where an object is USED.

HOW: cl writes the path and the SHA-256 of every file it read (macro-only and empty headers too) into the debug records of the object (/Z7, /Zi:
the file checksum table). Those hashes against the files on disk say what the object was really built from. A header that differs only in a
comment counts as different: that costs one fresh compile, never a wrong object.

What it cannot see: a file that `__has_include` only asked about, headers outside the checkout (compiler, SDK, vcpkg: versioned folders).

usage: py -3 scripts/object_sources.py <tree dir> [--delete]      every object of a build tree; exit 1 when one does not match
Stdlib only and light: cc_launcher.py runs it for every compile under `python -S -E`.
"""
import marshal
import os
import sys
import time
from struct import error as StructError, unpack_from

import deps_guard  # same directory, stdlib only

try:   # the bare modules: importing hashlib costs 5 ms per compile
    from _md5 import md5
    from _sha1 import sha1
    from _sha2 import sha256
except ImportError:
    from hashlib import md5, sha1, sha256

_HASHES = {1: md5, 2: sha1, 3: sha256}   # CV_SourceChksum_t; 0 = none (compiler internals, names made up by #line)
_STRINGS, _CHECKSUMS = 0xF3, 0xF4        # subsections of .debug$S
STAMP = ".objects_checked"               # its mtime: every object of the tree that is older has been checked
HASHES = ".source_hashes"                # what the launchers of a tree have hashed: {path: (mtime ns, size, SHA-256)}


def norm(p):
    return os.path.normcase(os.path.normpath(p))


def recorded(blob):
    """[(path, hash kind, digest)] of the files the compiler read; [] when the object carries no checksum table (no debug info, /GL)."""
    try:
        if blob[:4] == b"\0\0\xff\xff":
            if unpack_from("<H", blob, 4)[0] < 2:   # not /bigobj: an import record or /GL code
                return []
            count, table = unpack_from("<I", blob, 44)[0], 56
        else:
            count, table = unpack_from("<H", blob, 2)[0], 20 + unpack_from("<H", blob, 16)[0]
        names, sums, at, end = b"", [], table, table + 40 * count
        while (at := blob.find(b".debug$S", at, end)) >= 0 and not (names and sums):
            size, start = unpack_from("<II", blob, at + 16)
            pos, stop = start + 4, start + size
            while pos + 8 <= stop:
                kind, length = unpack_from("<II", blob, pos)
                if kind == _STRINGS:
                    names = blob[pos + 8:pos + 8 + length]
                elif kind == _CHECKSUMS:
                    sums.append(blob[pos + 8:pos + 8 + length])
                pos += 8 + (length + 3 & ~3)
            at += 40
        out = []
        for part in sums:
            pos = 0
            while pos + 6 <= len(part):
                name, length, kind = unpack_from("<IBB", part, pos)
                path = names[name:names.index(b"\0", name)].decode("mbcs" if os.name == "nt" else "utf-8", "replace")
                out.append((path, kind, part[pos + 6:pos + 6 + length]))
                pos = pos + 6 + length + 3 & ~3
        return out
    except (StructError, ValueError):   # damaged: nothing proven
        return []


class SourceHashes:
    """Hashes of the files on disk. A game file reads 300 headers of ours (2 MB), so a build tree remembers them by time and size (HASHES).
    Within one object of this class a file is looked at once."""

    def __init__(self, tree=None):
        self.store, self.known, self.seen, self.new = tree and os.path.join(tree, HASHES), {}, {}, 0
        try:
            with open(self.store, "rb") as f:
                self.known = dict(marshal.loads(f.read()))
        except (OSError, TypeError, ValueError, EOFError):   # none yet, or not one of ours
            pass

    def sha256(self, path):
        """Digest of the file's bytes, None when it is gone."""
        if path in self.seen:
            return self.seen[path]
        digest = None
        try:
            st = os.stat(path)
            have = self.known.get(path)
            if have and have[:2] == (st.st_mtime_ns, st.st_size):
                digest = have[2]
            else:
                with open(path, "rb") as f:
                    digest = sha256(f.read()).digest()
                if time.time() - st.st_mtime > 2:   # a younger file can change again within one tick of its clock
                    self.known[path] = (st.st_mtime_ns, st.st_size, digest)
                    self.new += 1
        except OSError:
            pass
        self.seen[path] = digest
        return digest

    def save(self):
        """Keep what was learned. Every compile has a file or two of its own, so only a larger find is worth the write."""
        if self.store and self.new >= 20:
            tmp = f"{self.store}.{os.getpid()}"
            try:
                with open(tmp, "wb") as f:
                    f.write(marshal.dumps(self.known if len(self.known) < 20000 else {}))
                os.replace(tmp, self.store)
            except OSError:   # another compile is writing or reading it
                try:
                    os.remove(tmp)
                except OSError:
                    pass


def same_content(path, kind, digest, hashes):
    """The file has the recorded hash. Line ends do not count: they never reach the cache key, and checkouts may differ in them."""
    if kind == 3:
        have = hashes.sha256(path)
        if have is None or have == digest:
            return have is not None
    try:
        with open(path, "rb") as f:
            data = f.read()
    except OSError:
        return False
    make, unix = _HASHES[kind], data.replace(b"\r\n", b"\n")
    return any(make(text).digest() == digest for text in (data, unix, unix.replace(b"\n", b"\r\n")))


def differing(blob, ours, hashes):
    """The files of this checkout whose content is not what the object was compiled from; None when the object proves nothing.
    ours(path) gives (this checkout's file for a path in the object, which another checkout may have written; whether it counts: a system
    header does not; whether it is another checkout's file that does not exist here)."""
    bad, proven = [], False
    for path, kind, digest in recorded(blob):
        if kind not in _HASHES:
            continue
        proven = True
        mine, counts, missing = ours(path)
        if missing or (counts and not same_content(mine, kind, digest, hashes)):
            bad.append(mine)
    return bad if proven else None


class Files:
    """Where the files that a compiler named are in this checkout. search(path) finds one (cc_launcher.remap) with up to ten file tests; the
    other files of its folder are then beside it. A game file prints 600 headers from 60 folders."""

    def __init__(self, own, tree, search, outside=()):
        self.search, self.outside, self.root = search, tuple(outside), own
        self.own, self.tree = norm(own) + os.sep, norm(tree) + os.sep
        self.folders = {}   # folder as printed -> (folder here, a search moved it, counts)

    def printed(self, path):
        """(path here, it is a source of this checkout, it is a file of another checkout that does not exist here)"""
        cut = max(path.rfind("\\"), path.rfind("/")) + 1
        folder, name = path[:cut], path[cut:]
        known = self.folders.get(folder)
        if known is not None:
            here, moved, counts = known
            if not moved or os.path.isfile(here + name):
                return here + name, counts, False
        mine = self.search(path)
        n = norm(mine)
        counts, moved = n.startswith((self.own, self.tree)), n != norm(path)
        missing = deps_guard.is_foreign(mine, self.root)
        if mine.endswith(name) and (counts or n.startswith(self.outside)):   # anything else is searched for file by file
            self.folders[folder] = mine[:len(mine) - len(name)], moved, counts
        return mine, counts, missing

    def source(self, path):
        """printed() for a path in an object. A generated header of ANOTHER build tree of this checkout (build64-ninja/generated/x.h, seen from
        build-cc-tests) is this tree's copy."""
        mine, counts, missing = self.printed(path)
        if counts:
            n = norm(mine)
            if n.startswith(self.own + "build") and not n.startswith(self.tree):   # every build tree is named build*
                twin = self.tree + n[len(self.own):].partition(os.sep)[2]
                if os.path.isfile(twin):
                    return twin, counts, missing
        return mine, counts, missing


def check_tree(tree, root, since=0.0):
    """({object: differing files}, objects checked, objects that prove nothing) of the tree's objects written after `since`."""
    import cc_launcher   # the path search; imported here because the launcher imports this module
    files = Files(root, tree, lambda path: cc_launcher.remap(path, root, [tree]) if deps_guard.is_foreign(path, root) else path)
    hashes, places, bad, checked, unproven = SourceHashes(tree), {}, {}, 0, 0

    def ours(path):
        if path not in places:
            places[path] = files.source(path)
        return places[path]

    todo = [tree]
    while todo:
        with os.scandir(todo.pop()) as entries:
            for e in entries:
                if e.is_dir(follow_symlinks=False):
                    if not e.name.startswith("CompilerId"):
                        todo.append(e.path)
                elif e.name.endswith(".obj") and e.stat().st_mtime > since:
                    with open(e.path, "rb") as f:
                        differ = differing(f.read(), ours, hashes)
                    checked += 1
                    unproven += differ is None
                    if differ:
                        bad[e.path] = differ
    hashes.save()
    return bad, checked, unproven


def guard_before(tree, root=None):
    """Before a build: delete every object that was compiled from other sources than the ones on disk, so Ninja makes it again. (Ninja would do
    that by itself for an honest object: it is older than the edit. A wrong one looks new.) The first run reads the whole tree, a later one
    the objects written since. Returns the count deleted."""
    tree = os.path.abspath(tree)
    root = os.path.abspath(root or os.path.dirname(tree))
    stamp = os.path.join(tree, STAMP)
    if not os.path.isfile(os.path.join(tree, ".ninja_deps")):
        return 0
    try:
        since = os.stat(stamp).st_mtime - 2   # the file system's clock is coarser than ours
    except OSError:
        since = 0.0
    start = time.time()
    bad, checked, unproven = check_tree(tree, root, since)
    if bad:
        name, files = next(iter(bad.items()))
        print(f"[OBJECT_SOURCES] deleting {len(bad)} object(s) that were not compiled from the files on disk now (edited since, or a wrong "
              f"cache entry; e.g. {os.path.relpath(name, tree)}: {files[0]})", flush=True)
        for name in bad:
            os.remove(name)   # one that cannot be deleted stops the build: linking it would ship the wrong code
    elif checked:
        print(f"[OBJECT_SOURCES] {checked} object(s) checked against their sources, 0 differ, {unproven} without a source record", flush=True)
    with open(stamp, "w"):
        pass
    os.utime(stamp, (start, start))
    return len(bad)


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    tree = os.path.abspath(args[0] if args else os.path.join(here, "build64-ninja"))
    bad, checked, unproven = check_tree(tree, os.path.dirname(tree))
    print(f"[OBJECT_SOURCES] {tree}: {checked} object(s), {len(bad)} not compiled from the files on disk, {unproven} without a source record")
    for name, files in bad.items():
        print(f"  {os.path.relpath(name, tree)}: {', '.join(files[:4])}")
        if "--delete" in sys.argv:
            os.remove(name)
    return 1 if bad and "--delete" not in sys.argv else 0


if __name__ == "__main__":
    sys.exit(main())
