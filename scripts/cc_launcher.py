#!/usr/bin/env python3
"""cc_launcher.py -- compiler launcher for the shared compile cache: keeps Ninja's header dependencies pointing at THIS checkout.

usage (set up by configure_ninja.cache_cmake_args):  python -S -E cc_launcher.py <this checkout root> <sccache.exe> <cl.exe> <cl args...>

WHY: Ninja learns an object's headers from the "Note: including file: <path>" lines cl.exe prints under /showIncludes. On a cache
hit sccache does not run cl.exe, it REPLAYS the stdout stored with the entry, and the entry was written by whichever checkout
compiled first. SCCACHE_BASEDIRS makes the cache KEY ignore the checkout root (that is what lets worktrees share entries) but it
does not touch the stored stdout. So a hit in worktree X recorded the first worktree's header paths (and its build directory's
generated headers) in X's .ninja_deps: an edit to X's own header never rebuilt the object (silently stale), and a path that no
longer exists made the object rebuild on every build (a deps path that is missing counts as dirty).

This launcher runs sccache, rewrites every replayed include path outside this checkout onto its counterpart here (root-agnostic:
the longest trailing path that exists under this checkout, so any former worktree or build root works), and passes everything
else (diagnostics, return code) through untouched. A path with no counterpart here (system/SDK headers) is left as printed.

WRONG ENTRIES (12-22): an object from the cache may have been compiled from other files than its key says (object_sources.py has the how). So the
object goes to a name of its own, its recorded source hashes are compared with this checkout's files, and only then does it get the name Ninja
knows. One that differs is compiled again with SCCACHE_RECACHE=1, which also replaces the entry. An object without debug info records no
hashes: that compile never touches the cache. The private name also keeps a compile that outlived its killed build from overwriting the
object of the next build.

C: write budget: when SCCACHE_DIR is the C: cache, each compile asks cache_budget.write_mode(); once today's writes reach the budget
(or C: runs low) the compile goes to the read-only server (lookups only, nothing stored). See cache_budget.py.
"""
import os
import subprocess
import sys
import time

import console_child  # same directory: python puts the script dir on sys.path even under -S -E
import deps_guard  # same directory, stdlib only
import cache_budget  # same directory, stdlib only
import object_sources  # same directory, stdlib only

PREFIX = b"Note: including file:"
INCLUDE_ENCODING = "mbcs" if os.name == "nt" else "utf-8"
FRESH_TRIES = 2          # compiles without a cache lookup after an object that does not match its sources
TMP_SUFFIX = ".cctmp"


def norm(p):
    return os.path.normcase(os.path.normpath(p))


def include_dirs(args):
    dirs = []
    it = iter(args)
    for a in it:
        if a in ("/I", "-I", "/external:I", "-external:I"):
            a = next(it, "")
        elif a[:2] in ("/I", "-I"):
            a = a[2:]
        elif a[:11] in ("/external:I", "-external:I"):
            a = a[11:]
        else:
            continue
        if a:
            dirs.append(a)
    return dirs


def outside_dirs(own, incs, environ=None):
    """Normalised directories this compile searches that lie OUTSIDE the checkout (INCLUDE env + every -I not under own)."""
    own_n = norm(own) + os.sep
    env = os.environ if environ is None else environ
    include = env.get("INCLUDE", "")
    cands = [d.replace("\\", "/") for d in include.split(";") if d] + list(incs)
    return tuple(n + os.sep for n in (norm(d) for d in cands) if not (n + os.sep).startswith(own_n))


def remap(path, own, own_incs, outside=()):
    """path: one replayed include path (str). Returns the path in this checkout, or path unchanged when none is found.

    A path under a directory this compile searches outside the checkout (INCLUDE env, foreign -I) is a system/SDK header and
    is returned unchanged without any search. Otherwise root-agnostic: the longest trailing part (>= 2 components) that is a
    FILE under the checkout root; this command line's -I directories under the build tree also match a file (any length,
    for generated headers)."""
    path = path.replace("\\", "/")
    own_n = norm(own) + os.sep
    n = norm(path)
    if n.startswith(own_n):
        return path
    if any(n.startswith(d) for d in outside):
        return path
    parts = [p for p in path.split("/") if p]
    if len(parts) > 1 and path[1:2] == ":":
        parts = parts[1:]
    for i in range(len(parts)):
        sub = os.sep.join(parts[i:])
        if len(parts) - i >= 2:
            cand = os.path.join(own, sub)
            if os.path.isfile(cand):
                return cand
        for d in own_incs:
            cand = os.path.join(d, sub)
            if os.path.isfile(cand):
                return cand
    return path


def rewrite_output(out, own, own_incs, outside, files=None):
    """(rewritten stdout bytes, True when a replayed include path is another checkout's and has no counterpart here)."""
    files = files or object_sources.Files(own, os.getcwd(), lambda path: remap(path, own, own_incs, outside), outside)
    foreign = False
    if PREFIX in out:
        lines = out.split(b"\n")
        for i, ln in enumerate(lines):
            if ln.startswith(PREFIX):
                body = ln[len(PREFIX):]
                lead = body[:len(body) - len(body.lstrip(b" "))]
                stripped = body.strip(b" \r")
                try:
                    path = stripped.decode(INCLUDE_ENCODING)
                except UnicodeDecodeError:
                    continue
                new, _, missing = files.printed(path)
                foreign = foreign or missing   # still another checkout's path: no counterpart here
                if new != path:
                    eol = b"\r" if ln.endswith(b"\r") else b""
                    lines[i] = PREFIX + lead + new.encode(INCLUDE_ENCODING) + eol
        out = b"\n".join(lines)
    return out, foreign


def budget_env(environ):
    """None (inherit) for the read-write cache; the read-only server's environment once the C: write budget is spent. Never fails
    a compile: an error in the budget check means read-only."""
    cache_dir = environ.get("SCCACHE_DIR", "")
    if not cache_dir or not cache_budget.applies(cache_dir):
        return None
    try:
        mode = cache_budget.write_mode(cache_dir)
    except Exception:
        mode = "ro"
    return cache_budget.sccache_env(environ, mode)


def object_arg(cmd):
    """Index of cl's /Fo<object file> argument, or None (not cl, or a directory)."""
    return next((i for i, a in enumerate(cmd) if a[:3] in ("/Fo", "-Fo") and a[3:] and a[-1] not in "/\\:"), None)


def drop_leftovers(obj, now):
    """Private objects of compiles of this object that were killed (over an hour old: a younger one may still be written)."""
    folder, name = os.path.split(obj)
    try:
        with os.scandir(folder or ".") as entries:
            for e in entries:
                if e.name.startswith(name + ".") and e.name.endswith(TMP_SUFFIX) and now - e.stat().st_mtime > 3600:
                    os.remove(e.path)
    except OSError:
        pass


def publish(tmp, obj):
    """Give the checked object its real name."""
    try:
        os.replace(tmp, obj)
    except PermissionError:   # a virus scanner holds the new file: its content can still be read
        with open(tmp, "rb") as src, open(obj, "wb") as dst:
            dst.write(src.read())


def note_wrong_entry(obj, own, files):
    """One line per object the live cache got wrong, for whoever counts them. Never fails a compile."""
    try:
        if cache_budget.applies(os.environ.get("SCCACHE_DIR", "")):
            with open(os.path.join(cache_budget.STATE_DIR, "cc-replaced-entries.log"), "a", encoding="utf-8") as f:
                f.write(f"{time.strftime('%Y-%m-%d %H:%M:%S')} {own} {obj} {' '.join(files[:8])}\n")
    except OSError:
        pass


def main():
    own, sccache, cmd = sys.argv[1], sys.argv[2], sys.argv[3:]
    incs = include_dirs(cmd)
    outside = outside_dirs(own, incs)
    tree = os.getcwd()
    build = norm(tree) + os.sep
    own_incs = [d for d in map(os.path.abspath, incs) if (norm(d) + os.sep).startswith(build)]
    env = budget_env(os.environ)
    prefix, tmp, obj, at = [sccache], None, None, object_arg(cmd)
    if at is not None:
        obj = cmd[at][3:]
        tmp = f"{obj}.{os.getpid()}{TMP_SUFFIX}"
        cmd[at] = cmd[at][:3] + tmp
        drop_leftovers(obj, time.time())
        if not any(a[1:] in ("Z7", "Zi", "ZI") for a in cmd):
            prefix = []   # no debug info, no proof of what it was built from: compile it here

    def compile_it(fresh):
        run_env = dict(env or os.environ, SCCACHE_RECACHE="1") if fresh else env
        proc = subprocess.run(prefix + cmd, stdout=subprocess.PIPE, env=run_env, **console_child.child_kwargs(redirected=True))
        files = object_sources.Files(own, tree, lambda path: remap(path, own, own_incs, outside), outside)
        return proc.returncode, *rewrite_output(proc.stdout, own, own_incs, outside, files), files

    def differing(files):
        hashes = object_sources.SourceHashes(tree)
        with open(tmp, "rb") as f:
            bad = object_sources.differing(f.read(), files.source, hashes)
        hashes.save()
        return bad

    note = b""
    try:
        rc, out, foreign, files = compile_it(False)
        if foreign:   # fail closed: a stored entry names another checkout's header that does not exist here; recompile and overwrite it
            rc, out, _, files = compile_it(True)
        if tmp and prefix and rc == 0:
            bad = differing(files)
            for _ in range(FRESH_TRIES):
                if bad == []:
                    break
                if bad is None:   # debug info asked for, none written (/GL): as above, not from the cache
                    prefix = []
                else:
                    note_wrong_entry(obj, own, bad)
                    note = (f"[cc_launcher] {obj}: the cached object was not compiled from this checkout's {', '.join(bad[:3])}; "
                            "compiled again\n").encode(INCLUDE_ENCODING, "replace")
                start = time.time()
                rc, out, _, files = compile_it(True)
                bad = differing(files) if rc == 0 and prefix else []
            if bad and any(changed_since(p, start) for p in bad):
                rc = 1
                note = (f"[cc_launcher] {obj}: error: {', '.join(bad[:3])} keep changing while this file compiles. Is another process switching "
                        "this checkout? Build again when it is done.\n").encode(INCLUDE_ENCODING, "replace")
            # else: made twice by the compiler from files nobody touched meanwhile. Whatever the record says, that object is right.
        if tmp and rc == 0:
            publish(tmp, obj)
    finally:
        if tmp and os.path.exists(tmp):
            try:
                os.remove(tmp)
            except OSError:
                pass
    sys.stdout.buffer.write(out + note)
    sys.stdout.buffer.flush()
    return rc


def changed_since(path, start):
    try:
        return os.stat(path).st_mtime > start - 0.05   # file times come from a coarser clock
    except OSError:
        return True   # gone


if __name__ == "__main__":
    sys.exit(main())
