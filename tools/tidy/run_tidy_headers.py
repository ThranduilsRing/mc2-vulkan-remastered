#!/usr/bin/env python3
"""run_tidy_headers - phase 2 of the clang-tidy safe set: rewrite HEADERS and prove every translation unit that includes them.

WHAT: for a batch of headers, (1) find every object that includes each header (ninja's dependency log), (2) hash those objects, (3) run the
safe checks on one including TU with diagnostics restricted to the batch's headers (clang-tidy -line-filter), (4) rebuild every affected
object, (5) compare each with tools/objhash.py. A header whose includers are all identical is kept; any header whose includers differ, or fail
to compile is bisected out: the headers whose including objects are all identical are kept, the rest are reverted. A header that
defines an aggregate by typedef is not offered modernize-use-using (MSVC rejects the rewrite). Files the lane-2 branch changed are excluded
(--exclude-lane).
WHY: a header edit reaches every TU that includes it, so the proof set is the union of those TUs, not one object. The batch is sized by that
union (--max-objs) so a rewrite of a widely included header does not turn into a full rebuild.

  py -3 tools/tidy/run_tidy_headers.py --tree build-alltargets --dir mclib --max-objs 300
  py -3 tools/tidy/run_tidy_headers.py --tree build-alltargets mclib/sortedsocket.hpp mclib/stuff/link.hpp
"""
from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import run_tidy_safe as rts  # noqa: E402
import pick_batch  # noqa: E402
import tidy_lock  # noqa: E402
import sys as _console_sys
from pathlib import Path as _ConsolePath
_console_sys.path.append(str(_ConsolePath(__file__).resolve().parents[2] / "scripts"))
import console_child  # noqa: E402

objhash = rts.objhash
console_child = rts.console_child
ROOT = rts.ROOT


def includer_map(tree_abs):
    """-> {repo-relative header: set(object targets relative to the tree)} from `ninja -t deps`."""
    import configure_ninja as cn
    out = subprocess.run([cn.NINJA, "-C", tree_abs, "-t", "deps"], capture_output=True, text=True, errors="replace",
                         **console_child.child_kwargs(redirected=True)).stdout
    by_header, cur = {}, None
    for line in out.splitlines():
        if not line.strip():
            cur = None
        elif not line.startswith(" "):
            cur = line.split(":", 1)[0].replace("\\", "/")
        elif cur is not None:
            hp = os.path.normpath(os.path.join(tree_abs, line.strip())).replace("\\", "/")
            try:
                rel = os.path.relpath(hp, ROOT).replace("\\", "/")
            except ValueError:      # a system header on another drive
                continue
            if not rel.startswith(".."):
                by_header.setdefault(rel, set()).add(cur)
    return by_header


def target_to_source(tree_abs):
    """-> {object target (relative to the tree): repo-relative source}."""
    with open(os.path.join(tree_abs, "compile_commands.json"), encoding="utf-8") as fh:
        db = json.load(fh)
    out = {}
    for e in db:
        obj = os.path.normpath(os.path.join(e["directory"], e["output"]))
        src = e["file"] if os.path.isabs(e["file"]) else os.path.join(e["directory"], e["file"])
        out[os.path.relpath(obj, tree_abs).replace("\\", "/")] = os.path.relpath(os.path.normpath(src), ROOT).replace("\\", "/")
    return out


HEADER_SITE = pick_batch.SITE


def candidate_headers(dirs, includers, dirty, rewrite=None):
    """Tracked headers under `dirs` with a rewritable site, not excluded or dirty, that some object includes."""
    out = console_child.run_console(subprocess.run, ["git", "-C", ROOT, "ls-files"] + [d.rstrip("/") + "/" for d in dirs], capture_output=True, text=True).stdout.split()
    cands = []
    for rel in out:
        if not rel.lower().endswith((".h", ".hpp", ".inl")) or rts.is_excluded(rel) or rel in dirty or rel not in includers:
            continue
        with open(os.path.join(ROOT, rel), encoding="utf-8", errors="replace") as fh:
            text = fh.read()
            if pick_batch._rewrite_site(text, rewrite) if rewrite else pick_batch.has_site(text):
                cands.append((len(includers[rel]), os.path.getsize(os.path.join(ROOT, rel)), rel))
    cands.sort()
    return cands


def line_filter(headers):
    return json.dumps([{"name": os.path.join(ROOT, h).replace("/", "\\")} for h in headers])


TYPEDEF_AGGREGATE = re.compile(r"\btypedef\s+(?:struct|union|enum|class)\b")


def checks_for(text: str) -> tuple:
    """The safe checks to run on a header with this text.

    WHY: modernize-use-using turns `typedef struct {...} T;` into `using T = struct {...};`, which MSVC rejects in every including TU.
    A header that defines an aggregate through a typedef is therefore not offered that check (its other rewrites still apply)."""
    if TYPEDEF_AGGREGATE.search(text):
        return tuple(c for c in rts.SAFE_CHECKS if c != "modernize-use-using")
    return rts.SAFE_CHECKS


def read_bytes(rel: str) -> bytes:
    with open(os.path.join(ROOT, rel), "rb") as fh:
        return fh.read()


def stamp(rel: str) -> tuple:
    """(mtime_ns, size): a save during a build changes it even when the bytes end as they were (old text, then the set text back)."""
    st = os.stat(os.path.join(ROOT, rel))
    return st.st_mtime_ns, st.st_size


def write_whole(rel: str, data: bytes) -> None:
    """Write through a sibling temp file and os.replace: a stop mid-write leaves the old bytes or the new ones, never a cut file."""
    full = os.path.join(ROOT, rel)
    fd, tmp = tempfile.mkstemp(dir=os.path.dirname(full), prefix=".rth-")
    try:
        with os.fdopen(fd, "wb") as fh:
            fh.write(data)
        os.replace(tmp, full)
    except BaseException:
        if os.path.exists(tmp):
            os.unlink(tmp)
        raise


class Proof:
    """Applies a subset of the proposed header edits to the tree and compares every affected object with its pre-edit digest."""

    def __init__(self, tree_abs, includers, orig, edited, jobs, sources=None):
        self.tree_abs, self.includers, self.orig, self.edited, self.jobs = tree_abs, includers, orig, edited, jobs
        self.sources = sources or {}          # object target -> repo-relative source, for the nondeterminism check
        self.headers = sorted(edited)
        self.objs = sorted({o for h in self.headers for o in includers[h]})
        self.on_disk = dict(orig)
        self.stamps = {}                      # header -> stamp() when apply() set it
        self.saved = set()                    # headers a build check found saved by somebody: never written again
        self.before = {}
        self.noisy = set()                    # objects that differ between two compiles of identical input
        self.deterministic = set()            # objects already checked and found stable
        self.verified = None                  # (frozenset of applied headers) of the last probe that built clean

    def baseline(self) -> int:
        self.apply(set())
        rc, _ = rts.ninja_objects_targets(self.tree_abs, self.objs, self.jobs)
        self.check_built()
        if rc:
            return rc
        self.before = {o: objhash.obj_digest(os.path.join(self.tree_abs, o)) for o in self.objs}
        return 0

    def apply(self, subset) -> None:
        """Make the tree hold the edited text for `subset` and the original text for every other proposed header.
        A header that holds neither, or that check_built() found saved, was edited by somebody during the run: it is left as it is, the
        others are set, and the run stops. (Only bytes count here: batch_run's gate puts the original text back itself.)"""
        foreign = []
        for h in self.headers:
            want = self.edited[h] if h in subset else self.orig[h]
            now = read_bytes(h)
            if h in self.saved or now not in (self.edited[h], self.orig[h]):
                foreign.append(h)
                continue
            if now != want:
                write_whole(h, want)
                self.verified = None          # the objects on disk were built from other bytes
            self.on_disk[h] = want
            self.stamps[h] = stamp(h)
        if foreign:
            raise SystemExit("run_tidy_headers: edited by somebody during the run, left as it is: " + " ".join(foreign))

    def check_built(self) -> None:
        """After a build: every proposed header must still hold the bytes apply() put there, untouched since. Anything else, even the
        original text put back by an editor, may be what the compiler read, so the comparison proves nothing: the run stops and leaves the
        file as it is."""
        moved = [h for h in self.headers if read_bytes(h) != self.on_disk[h] or stamp(h) != self.stamps.get(h)]
        if moved:
            self.saved.update(moved)          # the stop path's apply(set()) must not write over them either
            raise SystemExit("run_tidy_headers: edited by somebody during the build, left as it is: " + " ".join(moved))

    def bad_objects(self) -> set:
        """Build every object that includes a proposed header; -> those that fail to compile or differ from the baseline."""
        rc, failed = rts.ninja_objects_targets(self.tree_abs, self.objs, self.jobs)
        bad = {f.replace("\\", "/") for f in failed}
        for o in self.objs:
            if o in bad or o in self.noisy:
                continue
            now = objhash.obj_digest(os.path.join(self.tree_abs, o))
            if now is None or now["code_sha256"] != self.before[o]["code_sha256"]:
                bad.add(o)
        return bad

    def find_noisy(self, bad) -> set:
        """-> the objects in `bad` that compile to different bytes from the same input (an embedded timestamp, an address, ...).

        Each is recompiled twice with its source touched and nothing else changed. A compile failure is not noise. Such an object proves
        nothing about any header, so it is left out of the comparison instead of reverting every header it includes."""
        noisy = set()
        for o in sorted(bad):
            src = self.sources.get(o)
            if not src or o in self.deterministic:
                continue
            digests = []
            for _ in range(2):
                os.utime(os.path.join(ROOT, src), None)
                if src in self.stamps:
                    self.stamps[src] = stamp(src)   # our own touch, not a save (cpp-scope rewrites prove sources)
                rc, failed = rts.ninja_objects_targets(self.tree_abs, [o], self.jobs)
                if failed:
                    break
                d = objhash.obj_digest(os.path.join(self.tree_abs, o))
                digests.append(d and d["code_sha256"])
            if len(digests) == 2 and digests[0] != digests[1]:
                noisy.add(o)
            elif len(digests) == 2:
                self.deterministic.add(o)
        return noisy

    def solve(self):
        """Keep every header whose including objects are all identical; bisect the suspects of a failure. -> (kept, [(header, why)])."""
        keep, rejected = [], []

        def probe(trial):
            t0 = time.monotonic()
            self.apply(set(keep) | set(trial))
            bad = self.bad_objects()
            if bad:
                self.check_built()            # find_noisy's touches set new stamps, so a save before them must be seen here
                found = self.find_noisy(bad)
                if found:
                    self.noisy |= found
                    for o in sorted(found):
                        print(f"  NOISY {o}: compiles to different bytes from identical input; ignored", flush=True)
                    bad = self.bad_objects()
            self.check_built()
            print(f"  probe {len(trial)} header(s): {len(bad)} differing/failing object(s), {time.monotonic() - t0:.0f} s", flush=True)
            if not bad:
                self.verified = frozenset(set(keep) | set(trial))
            return bad

        def go(trial):
            if not trial:
                return
            bad = probe(trial)
            if not bad:
                keep.extend(trial)
                return
            suspects = [h for h in trial if self.includers[h] & bad] or list(trial)
            keep.extend(h for h in trial if h not in suspects)   # every object including them was identical
            if len(suspects) == 1:
                h = suspects[0]
                names = ", ".join(sorted(self.includers[h] & bad)[:3])
                rejected.append((h, f"{len(self.includers[h] & bad)} of {len(self.includers[h])} includers differ or fail to compile ({names})"))
                return
            mid = len(suspects) // 2
            go(suspects[:mid])
            go(suspects[mid:])

        go(list(self.headers))
        self.apply(set(keep))
        # The last clean probe already built exactly this state, so a full set that passed at once needs no second build.
        final_bad = set() if self.verified == frozenset(keep) else self.bad_objects()
        self.check_built()
        if final_bad:      # the accepted headers interact; nothing is kept
            rejected += [(h, "kept set failed its final build") for h in keep]
            keep = []
            self.apply(set())
            self.bad_objects()
            self.check_built()
        return keep, rejected


def build_parser() -> argparse.ArgumentParser:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("headers", nargs="*")
    ap.add_argument("--dir", action="append", default=[])
    ap.add_argument("--tree", default="build-alltargets")
    ap.add_argument("--max-objs", type=int, default=300, help="stop adding headers once the union of includers exceeds this")
    ap.add_argument("--max-headers", type=int, default=50)
    ap.add_argument("--max-header-includers", type=int, default=200,
                    help="skip a header included by more objects than this (its proof is a near-full rebuild for a handful of sites)")
    ap.add_argument("--done", help="ledger of headers already tried (skipped; picked ones are appended)")
    ap.add_argument("--build-jobs", type=int, default=6)
    ap.add_argument("--dry-run", action="store_true", help="list the batch and its proof set, change nothing")
    ap.add_argument("--loop", action="store_true",
                    help="keep running batches until no candidate header is left, a batch cannot be built, or a stop is requested")
    ap.add_argument("--max-batches", type=int, default=0, help="with --loop: stop after this many batches (0 = no limit)")
    ap.add_argument("--stop-after-batch", action="store_true",
                    help="do not run a batch: ask the tool that holds this tree's lock to exit after its current batch (the stop "
                         "request is the file <tree>/.tidy.stop)")
    ap.add_argument("--rewrite", choices=rts.REWRITERS, help="apply this text transform to each header instead of running clang-tidy")
    rts.add_lane_args(ap)
    return ap


def rewrite_bytes(name, rel, before: bytes) -> bytes:
    """The --rewrite transform of `before`, in memory (the text handling of rts.rewrite_hook, which writes the file instead)."""
    transform = rts.rewriter(name)
    src = before.decode("utf-8", errors="surrogateescape")
    new = transform.rewrite(src, rel) if getattr(transform, "PATH_AWARE", False) else transform.rewrite(src)
    return new.encode("utf-8", errors="surrogateescape")


def fixes_for(yaml_path, header, checks) -> list | None:
    """-> the sorted, unique diagnostics of `checks` in a clang-tidy --export-fixes file, each as its sorted (offset, length, bytes)
    replacements that edit `header`; None when clang-tidy reported a compile error (--fix applies nothing then, and the file still holds clang's recovery fix-its)."""
    try:
        import yaml
    except ImportError:
        raise SystemExit("run_tidy_headers: reading clang-tidy's fix-its needs PyYAML (py -3 -m pip install pyyaml)") from None
    if not os.path.exists(yaml_path):
        return []
    with open(yaml_path, "rb") as fh:
        doc = yaml.load(fh.read().decode("utf-8", errors="replace"), Loader=yaml.BaseLoader) or {}   # BaseLoader: `true`, `0` stay text
    diags = doc.get("Diagnostics") or ()
    if any(d.get("Level") == "Error" for d in diags):
        return None
    want = os.path.normcase(os.path.normpath(os.path.join(ROOT, header)))
    out = set()
    for d in diags:
        if d.get("DiagnosticName") not in checks:
            continue
        reps = list(d.get("Replacements") or ()) + list((d.get("DiagnosticMessage") or {}).get("Replacements") or ())
        # clang writes U+FFFD for a byte that is not UTF-8 (a cp1252 comment that modernize-use-using moves): that text is not the
        # header's, so the whole diagnostic is left out, never half of its replacements
        if any("\ufffd" in r.get("ReplacementText", "") for r in reps):
            continue
        mine = []
        for r in reps:
            # a path as the compiler opened it: relative to the compile command's directory (`..\mclib\x.hpp`, `.\x.hpp`)
            path = os.path.join(d.get("BuildDirectory") or ROOT, r["FilePath"])
            if os.path.normcase(os.path.normpath(path)) == want:
                mine.append((int(r["Offset"]), int(r["Length"]), r.get("ReplacementText", "").encode("utf-8")))
        if mine:
            out.add(tuple(sorted(mine)))
    return sorted(out)


def apply_fixes(text: bytes, fixes) -> bytes:
    """Apply the diagnostics' byte-offset replacements, [((offset, length, bytes), ...) per diagnostic], to `text`. A diagnostic any of
    whose replacements runs past the end or overlaps (or inserts at the offset of) one already taken is dropped whole, as clang-tidy --fix
    drops a conflicting fix."""
    taken = []
    for diag in fixes:
        if any(off + ln > len(text) for off, ln, _ in diag):
            continue
        if any(o == t or (o < t + tl and t < o + ol) for o, ol, _ in diag for t, tl, _ in taken):
            continue
        taken += diag
    out, pos = [], 0
    for off, length, rep in sorted(taken):
        out += [text[pos:off], rep]
        pos = off + length
    out.append(text[pos:])
    return b"".join(out)


def propose(h, before, args, exe, includers, t2s) -> bytes:
    """The rewrite of one header, made without writing any file. -> its new bytes (`before` when nothing changes).

    WHY: a tool that edits a file in place has to put it back later, and the put-back overwrites what somebody saved meanwhile. clang-tidy
    therefore only exports its fix-its, and they are applied to `before` in memory; the header must still hold `before` afterwards."""
    if args.rewrite:
        return rewrite_bytes(args.rewrite, h, before)
    checks = checks_for(before.decode("utf-8", errors="replace"))
    tus = sorted({(os.path.getsize(os.path.join(ROOT, t2s[o])), t2s[o]) for o in includers.get(h, ()) if o in t2s
                  and not rts.is_excluded(t2s[o]) and t2s[o].lower().endswith((".cpp", ".cc", ".cxx"))})
    # A TU that clang cannot compile (MSVC-only constructs) gives no fix-its, as --fix would refuse it, so try the including TUs
    # smallest first until one rewrites the header (or none of six does).
    with tempfile.TemporaryDirectory(prefix="tidyfix") as tmp:
        for i, (_sz, tu) in enumerate(tus[:6]):
            fixes_yaml = os.path.join(tmp, f"{i}.yaml")
            cmd = rts.tidy_command(exe, args.tree, tu, checks=checks, fix=False)
            cmd.insert(-1, "--line-filter=" + line_filter([h]))
            cmd.insert(-1, "--export-fixes=" + fixes_yaml)
            cmd = [c for c in cmd if not c.startswith("--header-filter")] + ["--header-filter=.*"]
            st = stamp(h)
            r = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True, **console_child.child_kwargs(redirected=True))
            if read_bytes(h) != before or stamp(h) != st:   # the offsets may be into another text that clang-tidy read meanwhile
                raise SystemExit(f"run_tidy_headers: {h} was edited by somebody during the rewrite; left as it is")
            fixes = fixes_for(fixes_yaml, h, checks)
            if r.returncode or fixes is None:
                continue
            new = apply_fixes(before, fixes)
            if new != before:
                return new
    return before


def run_batch(args):
    """One batch. -> (exit code, True when no candidate header is left)."""
    tree_abs = os.path.join(ROOT, args.tree)
    includers = includer_map(tree_abs)
    t2s = target_to_source(tree_abs)
    dirty = rts.dirty_files()
    done = set()
    if args.done and os.path.exists(args.done):
        with open(args.done, encoding="utf-8") as fh:
            done = {ln.strip() for ln in fh if ln.strip()}

    if args.headers:
        headers = [h.replace("\\", "/") for h in args.headers]
    else:
        headers, union = [], set()
        for n, _sz, rel in candidate_headers(args.dir, includers, dirty, args.rewrite):
            if rel in done or len(includers[rel]) > args.max_header_includers:
                continue
            new_union = union | includers[rel]
            if headers and len(new_union) > args.max_objs:
                continue
            headers.append(rel)
            union = new_union
            if len(headers) >= args.max_headers:
                break
    if not headers:
        print("run_tidy_headers: no candidate headers")
        return 0, True
    if args.lane_excluded_note:
        print(args.lane_excluded_note)
    if args.done and not args.dry_run:
        with open(args.done, "a", encoding="utf-8", newline="\n") as fh:
            fh.writelines(h + "\n" for h in headers)

    print(f"run_tidy_headers: {len(headers)} header(s) selected, {len({o for h in headers for o in includers.get(h, ())})} "
          f"object(s) in their include closure", flush=True)
    if args.dry_run:
        for h in headers:
            print(f"  {h}  ({len(includers.get(h, ()))} objects)")
        return 0, True

    # Propose the edits first (clang-tidy only needs the sources), keep the original and edited text, write nothing yet:
    # the baseline build and the per-header proof then run over the headers that actually changed.
    exe = rts.clang_tidy_exe()
    orig = {h: read_bytes(h) for h in headers}
    mtimes = {h: os.stat(os.path.join(ROOT, h)).st_mtime_ns for h in headers}
    edited = {}
    for h in headers:
        text = propose(h, orig[h], args, exe, includers, t2s)
        if text != orig[h]:
            edited[h] = text
    for h in sorted(edited):
        print(f"EDIT  {h}  ({len(includers[h])} objects)")
    if not edited:
        print("run_tidy_headers: no rewrites needed")
        return 0, False

    proof = Proof(tree_abs, includers, orig, edited, args.build_jobs, sources=t2s)
    if proof.baseline():
        print("run_tidy_headers: the base build of the proof set failed; refusing to edit", file=sys.stderr)
        return 2, False
    try:
        kept, rejected = proof.solve()
    except BaseException:            # Ctrl+C in a build of minutes: no unproven edit stays, and the new file times make ninja rebuild
        proof.apply(set())
        raise
    for h, why in rejected:
        # solve() has put the bytes from before the run back (never `git checkout`: it drops uncommitted edits) and built them.
        if read_bytes(h) == orig[h] and stamp(h) == proof.stamps.get(h):
            os.utime(os.path.join(ROOT, h), ns=(mtimes[h], mtimes[h]))
        print(f"REVERT {h}  {why}")
    print(f"run_tidy_headers: {len(kept)} header(s) proven identical over {len({o for h in kept for o in includers[h]})} "
          f"object(s), {len(rejected)} reverted")
    if kept:
        print("kept (commit by pathspec): " + " ".join(kept))
    if dirty & set(kept):
        print("these also hold edits that were uncommitted before the run: " + " ".join(sorted(dirty & set(kept))))
    return (1 if rejected else 0), False


def main(argv=None) -> int:
    sys.stdout.reconfigure(line_buffering=True)
    args = build_parser().parse_args(argv)
    rts.apply_lane_args(args)
    tree_abs = os.path.join(ROOT, args.tree)
    if args.stop_after_batch:
        print("run_tidy_headers: " + tidy_lock.request_stop(tree_abs))
        return 0
    if args.dry_run:
        return run_batch(args)[0]
    try:
        with tidy_lock.TidyLock(tree_abs):
            tidy_lock.clear_stop(tree_abs)
            batches = 0
            while True:
                rc, exhausted = run_batch(args)
                batches += 1
                if (not args.loop or exhausted or rc == 2 or tidy_lock.stop_requested(tree_abs)
                        or (args.max_batches and batches >= args.max_batches)):
                    break
            tidy_lock.clear_stop(tree_abs)
    except tidy_lock.TidyBusy as e:
        print(f"run_tidy_headers: {e}", file=sys.stderr)
        return 3
    return rc


if __name__ == "__main__":
    sys.exit(main())
