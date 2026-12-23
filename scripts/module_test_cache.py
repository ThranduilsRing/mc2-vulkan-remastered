#!/usr/bin/env python3
"""module_test_cache.py -- per-test-module result cache whose inputs are RECORDED at run time, not declared.

Used by scripts/run_tools_tests.py and scripts/run_scripts_tests.py (rows tools_tests / scripts_tests).

HOW IT WORKS
  Each test module runs in its own python process with scripts/test_audit_site/sitecustomize.py on PYTHONPATH. That
  file installs a sys.addaudithook recorder (see its docstring): every repo file the module (and any python child it
  spawns) opens, with the sha1 of the bytes it saw, every repo directory it lists (sha1 of the sorted entry names, so
  a new or deleted file invalidates), plus a list of OPAQUE child processes.
  After a FULL pass (exit 0, nothing skipped / xfailed) the record is stored. A later run is a HIT when the command
  line and tool versions match and every recorded file and listing still has the recorded identity. The module's own
  source, conftests, pytest.ini and everything it imports are in the record because importing opens them.
  A module that spawned a process we cannot model (git, sh, cmake, python -I/-E/-S, custom env) can read anything, so
  it is keyed on the whole tree instead (contracts_cache identity of "."), exactly like the old row-level key.

THE STORE
  One file per result, named by its full input key: <store>/<module>/<key>.json, the KEEP_RESULTS last used of each module.
  Worktrees at different commits therefore keep their results side by side. (Until 12-22 the store was one file with one
  result per module: at 12:41 the runs of other trees had replaced 155 of main's 547.) A module that does not fully pass
  deletes only the results that its own inputs would hit.

NEVER CACHED: a failing / erroring / skipped / xfailed module, a module whose record is missing (worker died).
OFF SWITCH: --no-cache on the runner, or CONTRACTS_NO_CACHE=1.

KNOWN BLIND SPOTS (stated, not hidden): file existence / size / mtime checks that never open the file (os.stat,
Path.exists, os.path.getmtime) are not audit events; environment variables; third-party package versions (only the
python and git versions are keyed); an opaque child process is covered only by the whole-tree key.
"""
from __future__ import annotations

import contextlib
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import console_child  # noqa: E402
import contracts_cache as cc  # noqa: E402
from test_audit_site.mc2_audit_listing import listing_ident  # noqa: E402

AUDIT_DIR = os.path.join(os.path.dirname(os.path.abspath(__file__)), "test_audit_site")
MODULE_CACHE_VERSION = 3  # Audit lookup-specific directory inputs for pytest and imports.
# Repo-relative directories the tests use as scratch output (git-ignored): not inputs.
OUTPUT_DIRS = ("scratch", "run")
KEEP_RESULTS = 8     # per module: main, the merge window and the six lanes of the PC
KEY_FIELDS = ("label", "meta", "cmd", "reads", "dirs", "dir_views", "extras")   # everything a hit compares
# What a C++ compiler child can read in the repo: the source trees (same set as @CPP in contracts-cache-inputs.txt).
CXX_SCOPE = ("code", "mclib", "gui", "editor", "GameAdapters", "GameOS", "Viewer", "EditorBridge", "RenderCore",
             "RenderWorld", "Visibility", "MeshRenderer", "MaterialSystem", "DebugRenderer", "RenderDeviceGL",
             "GuiRuntime", "HostServices", "Gates", "cmake", "CMakeLists.txt", "3rdparty")


def _sha_file(path: str) -> str:
    h = hashlib.sha1()
    with open(path, "rb") as f:
        while True:
            b = f.read(1 << 20)
            if not b:
                break
            h.update(b)
    return h.hexdigest()


def _shared_cache_dir() -> str | None:
    """Throwaway `clone --shared` prechecks have a fresh git dir every time, so a per-gitdir cache never hits. Entries are
    content-keyed (file hashes), so one directory shared by every worktree is safe: MC2_TEST_CACHE_DIR, else
    <scratch root>/module-test-cache (PC), else /workspace/cache (box)."""
    d = os.environ.get("MC2_TEST_CACHE_DIR")
    if not d:
        from smoke_lib.paths import SCRATCH_ROOT
        if os.path.isdir(SCRATCH_ROOT):
            d = SCRATCH_ROOT + "/module-test-cache"
        elif os.path.isdir("/workspace/cache"):
            d = "/workspace/cache"
    try:
        if d:
            os.makedirs(d, exist_ok=True)
            return d
    except OSError:
        pass
    return None


def _cache_file(root: str, tier: str) -> str:
    shared = _shared_cache_dir()
    if shared:
        return os.path.normpath(os.path.join(shared, f"mc2_testcache_{tier}.json"))
    r = console_child.run_console(subprocess.run, ["git", "-C", root, "rev-parse", "--git-path", f"mc2_testcache_{tier}.json"],
                       capture_output=True, text=True, check=True)
    p = r.stdout.strip()
    return os.path.normpath(p if os.path.isabs(p) else os.path.join(root, p))


def store_dir(root: str, tier: str) -> str:
    return os.path.splitext(_cache_file(root, tier))[0] + ".d"


def _module_dir(store: str, label: str) -> str:
    return os.path.join(store, re.sub(r"[^\w.-]", "_", label))


def _files(folder: str) -> list[str]:
    """The result files of one module, last used first."""
    try:
        with os.scandir(folder) as found:
            return [e.path for e in sorted((e for e in found if e.name.endswith(".json")), key=lambda e: e.stat().st_mtime_ns, reverse=True)]
    except OSError:
        return []


def read_results(folder: str):
    """(path, result) of one module folder, last used first. A result that another run deletes meanwhile is skipped."""
    for path in _files(folder):
        try:
            with open(path, encoding="utf-8") as f:
                result = json.load(f)
        except (OSError, ValueError):
            continue
        if isinstance(result, dict):
            yield path, result


def _mark_used(path: str):
    now = time.time_ns()
    os.utime(path, ns=(now, now))


def write_result(store: str, label: str, result: dict):
    result = {"label": label, **result}
    key = hashlib.sha1(json.dumps({k: result.get(k) for k in KEY_FIELDS}, sort_keys=True).encode()).hexdigest()
    folder = _module_dir(store, label)
    path = os.path.join(folder, key + ".json")
    tmp = f"{path}.{os.getpid()}.{threading.get_ident()}.tmp"
    try:
        os.makedirs(folder, exist_ok=True)
        with open(tmp, "w", encoding="utf-8") as f:
            json.dump(result, f, separators=(",", ":"))
        _mark_used(tmp)
        os.replace(tmp, path)
    except OSError as e:     # the module runs again next time
        print(f"[test-cache] {label}: result not stored: {e}")
        with contextlib.suppress(OSError):
            os.unlink(tmp)
    for old in _files(folder)[KEEP_RESULTS:]:
        with contextlib.suppress(OSError):
            os.unlink(old)


def newest_runs(root: str, tier: str) -> dict[str, dict]:
    """{module: its last used result}, for the run times."""
    try:
        with os.scandir(store_dir(root, tier)) as found:
            folders = [e.path for e in found if e.is_dir()]
    except OSError:
        return {}
    newest = (next(read_results(folder), ("", {}))[1] for folder in folders)
    return {r["label"]: r for r in newest if "label" in r}


class ModuleTestCache:
    def __init__(self, root: str, tier: str, enabled: bool = True):
        self.root = root
        self.tier = tier
        self.enabled = enabled and os.environ.get("CONTRACTS_NO_CACHE", "0") != "1"
        self.store = store_dir(root, tier) if self.enabled else ""
        if self.enabled:
            self._import_single_file()
        self._extras = None
        self.miss: dict[str, str] = {}
        self.workers: dict[str, int] = {}     # {module: the pytest-xdist workers its run was given}
        self.meta = f"{MODULE_CACHE_VERSION}|{cc.versions()}"
        self.stats = {"hit": 0, "ran": 0, "uncacheable": 0}

    def _import_single_file(self):
        """Once: take over the results of the old one-file store, which checkouts from before 12-22 still write."""
        done = os.path.join(self.store, "single-file-imported")
        if os.path.exists(done):
            return
        try:
            with open(_cache_file(self.root, self.tier), encoding="utf-8") as f:
                old = json.load(f)["modules"]
        except FileNotFoundError:
            old = {}
        except (OSError, ValueError, KeyError, TypeError):
            return
        for label, result in old.items():
            write_result(self.store, label, result)
        with contextlib.suppress(OSError):
            os.makedirs(self.store, exist_ok=True)
            open(done, "w", encoding="utf-8").close()

    def results(self, label: str):
        return ((p, r) for p, r in read_results(_module_dir(self.store, label)) if r.get("label") == label)

    # -- identities now ------------------------------------------------------------------------------------------
    def file_ident(self, rel: str) -> str:
        full = os.path.join(self.root, rel)
        if not os.path.isfile(full):
            return "ABSENT"
        # Windows may publish identical last-write times for consecutive same-size
        # writes (including restoring a file). Metadata alone is not an identity.
        try:
            return _sha_file(full)
        except OSError:
            return "UNREADABLE"

    def dir_ident(self, rel: str) -> str:
        return listing_ident(os.path.join(self.root, rel))

    def _git_out(self, *args) -> bytes:
        r = console_child.run_console(subprocess.run, ["git", "-C", self.root, *args], capture_output=True)
        return r.stdout if r.returncode == 0 else b"ERR"

    def extras_now(self) -> dict:
        """Start-of-run values of every coarse key a modelled child process can depend on (computed once)."""
        if self._extras is None:
            uni = cc.Universe(self.root)
            self._extras = {
                "tree": cc.compute_key(self.root, uni, "module_test_cache:tree", ["."]),
                "scope": cc.compute_key(self.root, uni, "module_test_cache:shaders",
                                        ["shaders", "tools/shader_offline_build"]),
                "cc": cc.compute_key(self.root, uni, "module_test_cache:cxx", list(CXX_SCOPE)),
                "head": self._git_out("rev-parse", "HEAD").decode().strip(),
                "list": hashlib.sha1(self._git_out("ls-files", "-z")).hexdigest(),
            }
        return self._extras

    def tree_key(self) -> str:
        return self.extras_now()["tree"]

    # -- classification of child processes we cannot audit ---------------------------------------------------------
    def classify(self, sp: dict) -> tuple[str, str]:
        """(kind, detail). kind: foreign | harmless | head | list | tool | tree."""
        toks, cwd = sp.get("toks") or [], sp.get("cwd") or self.root
        desc = " ".join(toks[:6])
        if not toks:
            return "tree", desc
        exe = os.path.basename(toks[0]).lower().replace(".exe", "")
        bs = chr(92)
        root_l = self.root.replace(bs, "/").rstrip("/").lower() + "/"

        def inside(path):
            p = os.path.normpath(path if os.path.isabs(path) else os.path.join(cwd, path)).replace(bs, "/")
            return (p.lower() + "/").startswith(root_l)

        if exe == "git":
            target, i, sub = cwd, 1, None
            while i < len(toks):
                t = toks[i]
                if t == "-C" and i + 1 < len(toks):
                    target = toks[i + 1] if os.path.isabs(toks[i + 1]) else os.path.join(target, toks[i + 1])
                    i += 2
                elif t == "-c" and i + 1 < len(toks):
                    i += 2
                elif t.startswith(("--git-dir", "--work-tree")):
                    return "tree", desc
                elif t.startswith("-"):
                    i += 1
                else:
                    sub = t
                    break
            if not inside(target):
                return "foreign", desc
            rest = toks[i + 1:]
            if sub is None or sub == "version":
                return "harmless", desc
            if sub in ("rev-parse", "show", "cat-file", "ls-tree", "log", "rev-list", "merge-base", "cat-file"):
                refs = [x for x in rest if not x.startswith("-") and not x.startswith("mc2_")]
                if sub == "rev-parse" and all(x.startswith(("--show-toplevel", "--git-path", "--git-dir",
                                                            "--is-inside", "--show-prefix")) or x.startswith("mc2_")
                                              for x in rest):
                    return "harmless", desc
                if any("HEAD" in x for x in refs) or (sub == "rev-parse" and "--short" in " ".join(rest))                         or sub == "cat-file" and not refs:
                    return "head", desc
                # an explicit commit / object id names an immutable object: nothing in the working tree matters
                if refs and all(re.match(r"^[0-9a-f]{7,40}([^:]*)(:.*)?$", x) for x in refs):
                    return "harmless", desc
                return "tree", desc
            if sub in ("init", "clone") and [a for a in rest if not a.startswith("-")]                     and all(not inside(a) for a in rest if not a.startswith("-")):
                return "foreign", desc
            if sub == "hash-object" and "--stdin" in rest:
                return "harmless", desc
            if sub == "ls-files" and all(a in ("-z", "--cached", "-c", "--full-name", "--") or not a.startswith("-")
                                         for a in rest):
                return "list", desc
            return "tree", desc
        if exe == "cmd" and [t.lower().strip(chr(34)) for t in toks[1:]] == ["/c", "ver"]:
            return "harmless", desc
        tmp = os.path.normpath(tempfile.gettempdir()).replace(bs, "/").lower() + "/"
        if os.path.isabs(toks[0]) and os.path.normpath(toks[0]).replace(bs, "/").lower().startswith(tmp):
            return "foreign", desc          # an executable the test itself built into the temp dir
        if os.path.isabs(toks[0]) and any(
                (os.path.normpath(toks[0]).replace(bs, "/").lower() + "/").startswith(root_l + n + "/")
                for n in OUTPUT_DIRS):
            return "foreign", desc          # ... or into the git-ignored scratch / run output dirs
        if exe in ("glslc", "glslangvalidator", "glslang", "spirv-cross", "spirv-val", "spirv-opt", "spirv-dis",
                   "slangc"):
            return "tool", toks[0]
        if exe in ("clang", "clang++", "clang-cl", "cl", "g++", "gcc", "c++"):
            return "cc", toks[0]
        return "tree", desc

    # -- lookup / store -------------------------------------------------------------------------------------------
    def lookup(self, label: str, cmd: str) -> bool:
        why = self._lookup(label, cmd)
        if why:
            self.miss[label] = why
            return False
        self.stats["hit"] += 1
        return True

    def _lookup(self, label: str, cmd: str) -> str:
        """"" for a HIT, else the reason why the last used result does not fit (reported with --report)."""
        if not self.enabled:
            return "cache off"
        why, seen = [], {}
        for path, result in self.results(label):
            miss = self._differs(result, cmd, seen)
            if not miss:
                if why:
                    with contextlib.suppress(OSError):     # only the order of use
                        _mark_used(path)
                return ""
            why.append(miss)
        return why[0] if why else "no entry"

    def _differs(self, e: dict, cmd: str, seen: dict) -> str:
        """"" when stored result `e` was made from the inputs of now, else the first difference. `seen` holds the inputs already
        looked at, (kind, path[, view]) -> identity: the results of one module name mostly the same files."""
        def now(key, identity):
            if key not in seen:
                seen[key] = identity()
            return seen[key]

        if e.get("meta") != self.meta or e.get("cmd") != cmd:
            return "tool versions / command changed"
        for rel, ident in e["reads"].items():
            if now(("file", rel), lambda: self.file_ident(rel)) != ident:
                return "file changed: " + rel
        for rel, ident in e["dirs"].items():
            if now(("dir", rel), lambda: self.dir_ident(rel)) != ident:
                return "directory listing changed: " + rel
        for rel, views in e.get("dir_views", {}).items():
            directory = os.path.join(self.root, rel)
            for view, ident in views.items():
                try:
                    names = now(("names", rel), lambda: {os.path.normcase(n) for n in os.listdir(directory)})
                except OSError:
                    return "directory inputs unavailable: " + rel
                if now(("view", rel, view), lambda: listing_ident(directory, view, names=names)) != ident:
                    return f"directory inputs changed: {rel} ({view})"
        ex = e.get("extras") or {}
        if ex:
            now = self.extras_now()
            for k in ("tree", "head", "list", "scope", "cc"):
                if k in ex and ex[k] != now[k]:
                    return "coarse key changed: " + k
            for exe, st in (ex.get("tools") or {}).items():
                try:
                    stt = os.stat(exe)
                    if [stt.st_size, stt.st_mtime_ns] != st:
                        return "tool binary changed: " + exe
                except OSError:
                    return "tool binary missing: " + exe
        return ""

    def new_audit(self) -> tuple[dict, str]:
        """(env for the child process, audit out dir)."""
        out = tempfile.mkdtemp(prefix="mc2-audit-")
        env = dict(os.environ)
        env["MC2_AUDIT_OUT"] = out
        env["MC2_AUDIT_ROOT"] = self.root
        env["PYTHONPATH"] = AUDIT_DIR + (os.pathsep + env["PYTHONPATH"] if env.get("PYTHONPATH") else "")
        return env, out

    def finish(self, label: str, cmd: str, out: str, full_pass: bool, secs: float, tree_at_start: str | None):
        """Merge the child records; store when the module fully passed, else delete the stored results of the same inputs.
        Always removes `out`."""
        try:
            recs = []
            for n in os.listdir(out):
                try:
                    with open(os.path.join(out, n), encoding="utf-8") as f:
                        recs.append(json.load(f))
                except (OSError, ValueError):
                    pass
        finally:
            shutil.rmtree(out, ignore_errors=True)
        reads, dirs, dir_views, opaque, globs = {}, {}, {}, [], []
        def noise(rel):
            return any(rel == n or rel.startswith(n + "/") for n in OUTPUT_DIRS)
        for r in recs:
            for rel, (ident, t) in r.get("reads", {}).items():
                if rel not in reads or t < reads[rel][1]:
                    reads[rel] = (ident, t)
            for rel, ident in r.get("dirs", {}).items():
                dirs.setdefault(rel, ident)
            for rel, views in r.get("dir_views", {}).items():
                if not noise(rel):
                    stored_views = dir_views.setdefault(rel, {})
                    for view, ident in views.items():
                        stored_views.setdefault(view, ident)
            opaque += r.get("opaque", [])
            globs += r.get("globs", [])
        reads = {k: v for k, v in reads.items() if not noise(k)}
        dirs = {k: v for k, v in dirs.items() if not noise(k)}
        if self.enabled and not full_pass:
            # "Same inputs" as this run saw them; what it did not get to is looked at now.
            seen = {("file", rel): v[0] for rel, v in reads.items()} | {("dir", rel): v for rel, v in dirs.items()}
            seen |= {("view", rel, view): v for rel, views in dir_views.items() for view, v in views.items()}
            for path, result in self.results(label):
                if not self._differs(result, cmd, seen):
                    with contextlib.suppress(FileNotFoundError):     # any other failure ends the run: the result would be served as green
                        os.unlink(path)
        if not recs:
            self.stats["uncacheable"] += 1
            return {"opaque": ["no audit record"], "secs": secs}
        kinds: dict[str, list[str]] = {}
        for sp in opaque:
            k, d = self.classify(sp)
            kinds.setdefault(k, []).append(d)
        need = {k for k in kinds if k not in ("foreign", "harmless")}
        info = {"opaque": [f"{k}: {v[0]}" for k, v in sorted(kinds.items()) if k in need],
                "tree": "tree" in kinds, "kinds": {k: len(v) for k, v in kinds.items()},
                "secs": secs, "reads": len(reads), "dirs": len(dirs), "globs": len(globs)}
        if full_pass and self.enabled:
            entry = {"meta": self.meta, "cmd": cmd, "reads": {k: v[0] for k, v in reads.items()},
                     "dirs": dirs, "dir_views": dir_views, "secs": secs, "workers": self.workers.get(label, 1), "kinds": info["kinds"], "opaque": info["opaque"][:6]}
            if need:
                now = self.extras_now()
                ex = {k: now[k] for k in ("head", "list") if k in need}
                if "tree" in need:
                    ex["tree"] = now["tree"]
                if "cc" in need:
                    ex["cc"] = now["cc"]
                    ex["tools"] = ex.get("tools", {})
                    for d in set(kinds["cc"]):
                        try:
                            st = os.stat(d)
                            ex["tools"][d] = [st.st_size, st.st_mtime_ns]
                        except OSError:
                            pass       # resolved through PATH: the version is not keyed (stated risk)
                if "tool" in need:
                    ex["scope"] = now["scope"]
                    ex["tools"] = ex.get("tools", {})
                    for d in set(kinds["tool"]):
                        try:
                            st = os.stat(d)
                            ex["tools"][d] = [st.st_size, st.st_mtime_ns]
                        except OSError:
                            ex["tree"] = now["tree"]
                entry["extras"] = ex
            write_result(self.store, label, entry)
        self.stats["ran"] += 1
        return info


def full_pass(rc: int, tail: str) -> bool:
    """Exit 0 and nothing skipped / xfailed / xpassed in the pytest summary line."""
    if rc != 0:
        return False
    last = [ln for ln in tail.splitlines() if ln.strip()][-1:] or [""]
    return not any(w in last[0] for w in ("skipped", "xfailed", "xpassed", "deselected"))


def run_with_cache(cache: ModuleTestCache, label: str, cmd: str, run):
    """run(env) -> (rc, tail_text, result). Returns (result, hit, info)."""
    if cache.lookup(label, cmd):
        return None, True, None
    tree = cache.tree_key() if cache.enabled else None
    env, out = cache.new_audit()
    t0 = time.time()
    rc, tail, result = run(env)
    info = cache.finish(label, cmd, out, full_pass(rc, tail), time.time() - t0, tree)
    return result, False, info
