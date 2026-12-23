"""Pinned Remastered building payload; binary releases live outside git."""
import contextlib
import hashlib
import csv
import importlib.util
import json
import os
import re
from pathlib import Path, PureWindowsPath
import subprocess
import sys
import shutil
import tempfile
import threading
import time
from concurrent.futures import ThreadPoolExecutor

if os.name == "nt":
    import msvcrt
else:
    import fcntl

import console_child

KIT_REL = Path("mods/mc2-industrial-kit")
IMPORT_ARGS = ["--no-ground", "--static-prop"]
MODEL_RECIPE_MAX_BYTES = 512 << 20  # content_ir.cpp's model reader cap
REF_DEFAULT = "E:/mc2-ref"


def jobs_limit():
    """Use the configured JOBS file, the PC default, or the Linux slot's limit."""
    path = Path(os.environ.get("MC2_JOBS_FILE", "A:/Games/mc2-ops/JOBS"))
    value = path.read_text() if "MC2_JOBS_FILE" in os.environ or path.is_file() else os.environ.get("JOBS", "1")
    return max(1, int(value))


def ref_path(path):
    """A manifest path under E:/mc2-ref, re-rooted at MC2_REF_ROOT when set (the laptop gate keeps its reference copy elsewhere)."""
    s = str(path).replace("\\", "/")
    root = os.environ.get("MC2_REF_ROOT")
    if root and s.casefold().startswith(REF_DEFAULT.casefold() + "/"):
        s = root.rstrip("/\\").replace("\\", "/") + s[len(REF_DEFAULT):]
    return s


def seed_install(source, target, hash_cache=None):
    """Refresh an owner-test projection from one deployed tree, without a cook.

    Read-only data can link on the same volume; cross-volume members copy.
    Written artifacts always get private inodes. Only pinned model recipes carry over.
    """
    if hash_cache is None:
        lane = hashlib.sha256(str(Path(__file__).resolve().parents[1]).encode()).hexdigest()[:16]
        hash_cache = Path(SCRATCH_ROOT) / f'shared-data-sha256-{lane}.json'
    source, raw_target = Path(source).resolve(), Path(target).absolute()
    target = raw_target.resolve()
    if target != raw_target:
        raise ValueError('seed target must not be a junction/symlink')
    if source == target or source.is_relative_to(target) or target.is_relative_to(source):
        raise ValueError('seed source and target overlap')
    spec = importlib.util.spec_from_file_location('isolated_seed', Path(__file__).with_name('make-isolated-deploy.py'))
    iso = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(iso)
    guard = iso._load_guard()
    try:
        hashes = json.loads(hash_cache.read_text())
    except (OSError, ValueError):
        hashes = {}

    def digest(path, force=False):
        stat = path.stat()
        key = str(path.resolve())
        stamp = [stat.st_size, stat.st_mtime_ns]
        old = hashes.get(key)
        # Executable bytes are always verified, including a warm seed.
        if not force and path.suffix.lower() != '.exe' and old and old[:2] == stamp:
            return old[2]
        value = sha(path)
        hashes[key] = [*stamp, value]
        return value

    with (source / '.deployed_manifest.csv').open(encoding='utf-8-sig', newline='') as stream:
        if next(csv.reader(stream), [])[:2] != ['manifest_version', 'v1']:
            raise ValueError('unsupported seed manifest')
        manifest = {row['relpath'].casefold(): row for row in csv.DictReader(stream)
                    if not row['relpath'].lower().endswith('.pdb')}
    if 'mc2.exe' not in manifest:
        raise ValueError('seed manifest lacks mc2.exe')
    members = set()
    for row in manifest.values():
        path = contained_path(source, row['relpath'])
        if path.stat().st_size != int(row['bytes']) or digest(path, force=True) != row['sha256']:
            raise ValueError(f'seed manifest mismatch: {path}')
        members.add(row['relpath'])
    links, copies, _, _ = iso.plan(source, guard, manifest)
    members.update(rel for rel, _ in links + copies if rel != '.deployed_manifest.csv')
    # Reuse only verified content-addressed recipes, not arbitrary writable caches.
    for name in ('industrial-cook.json', 'vehicle-cook.json', 'trees-cook.json'):
        receipt = source / 'cache/content-model' / name
        if receipt.is_file():
            rows = json.loads(receipt.read_text())['files']
            checked_files(receipt.parent, rows)
            members.add(receipt.relative_to(source).as_posix())
            members.update((receipt.parent / row['path']).relative_to(source).as_posix() for row in rows)
    target.mkdir(parents=True, exist_ok=True)
    prior = contained_path(target, '.deployed_manifest.csv')
    if prior.is_file():
        with prior.open(encoding='utf-8-sig', newline='') as stream:
            next(stream)
            retired = list(csv.DictReader(stream))
        for row in retired:
            if row['relpath'] not in members and not row['relpath'].lower().endswith('.pdb'):
                path = contained_path(target, row['relpath'])
                if path.is_file():
                    if digest(path, force=True) != row['sha256']:
                        raise ValueError(f'modified retired seed member: {path}')
                    path.unlink()
    for rel in sorted(members):
        src, dst = contained_path(source, rel), contained_path(target, rel)
        force = rel.casefold() in manifest or guard.classify(rel) != 'data' or rel == '.deployed_manifest.csv'
        expected = digest(src, force=force)
        if (dst.is_file() and digest(dst, force=force) == expected
                and (guard.classify(rel) == 'data' or dst.stat().st_nlink == 1)):
            continue
        dst.parent.mkdir(parents=True, exist_ok=True)
        temp = dst.with_name(dst.name + f'.seed-{os.getpid()}')
        try:
            if guard.classify(rel) == 'data' and iso.same_volume(src, dst):
                os.link(src, temp)
            else:
                shutil.copy2(src, temp)
            if digest(temp, force=True) != expected:
                raise ValueError(f'seed copy hash mismatch: {rel}')
            os.replace(temp, dst)
        finally:
            temp.unlink(missing_ok=True)
    # Replace the manifest inode too: an older owner-test may have linked it.
    manifest_path = contained_path(target, '.deployed_manifest.csv')
    pending_manifest = target / f'.seed-manifest-{os.getpid()}.csv'
    fields = ['relpath', 'sha256', 'bytes', 'src_commit', 'timestamp', 'mtime_ns']
    with pending_manifest.open('w', encoding='utf-8', newline='') as stream:
        writer = csv.writer(stream)
        writer.writerow(['manifest_version', 'v1'])
        writer.writerow(fields)
        for row in manifest.values():
            writer.writerow([row.get(key, '') for key in fields])
    os.replace(pending_manifest, manifest_path)
    hash_cache.parent.mkdir(parents=True, exist_ok=True)
    pending = hash_cache.with_suffix(f'.{os.getpid()}.tmp')
    pending.write_text(json.dumps(hashes), encoding='utf-8')
    pending.replace(hash_cache)
    print(f'[deploy_payload] seed verified: {len(members)} files; exe sha={digest(target / "mc2.exe")}; no cook')


def stock_fnv(paths):
    """Compute legacy FNV in native code, batching Windows files in one child."""
    if os.name != 'nt':
        import ctypes
        import ctypes.util
        native = ctypes.CDLL(ctypes.util.find_library('stdc++'))
        fnv = native._ZSt15_Fnv_hash_bytesPKvmm
        fnv.argtypes = [ctypes.c_char_p, ctypes.c_size_t, ctypes.c_size_t]
        fnv.restype = ctypes.c_size_t
        values = []
        for path in paths:
            data = path.read_bytes()
            values.append(f'{fnv(data, len(data), 14695981039346656037):016x}')
        return values
    command = r"""
$ErrorActionPreference = 'Stop'
Add-Type -TypeDefinition 'using System; using System.IO;
public static class StockHash {
  public static string Hash(string path) {
    ulong hash = 14695981039346656037UL;
    using (var input = File.OpenRead(path)) {
      var buffer = new byte[65536]; int n;
      while ((n = input.Read(buffer, 0, buffer.Length)) > 0)
        for (int i = 0; i < n; ++i) hash = unchecked((hash ^ buffer[i]) * 1099511628211UL);
    }
    return hash.ToString("x16");
  }
}'
foreach ($path in (ConvertFrom-Json ([Console]::In.ReadToEnd()))) { [StockHash]::Hash($path) }
"""
    result = subprocess.run(['powershell', '-NoProfile', '-NonInteractive', '-Command', command],
                            input=json.dumps([str(p) for p in paths]), capture_output=True,
                            text=True, timeout=300, check=True,
                            **console_child.child_kwargs(redirected=True))
    values = result.stdout.splitlines()
    if len(values) != len(paths) or any(not re.fullmatch('[0-9a-f]{16}', v) for v in values):
        raise ValueError('native stock FNV returned an incomplete inventory')
    return values


def reconcile_stock_textures(target_dir, inventory=None, jobs=1):
    """Receipt byte-proven stock sources, appearance definitions and sidecars.

    The pins include current batch_cook output and verified golden legacy cooks. Deployment
    never trusts paired source existence, target art, or MOD overlay contents.
    Unknown recipes and mismatched bytes retain user priority.
    """
    target = Path(target_dir).resolve()
    if inventory is None:
        inventory = json.loads((Path(__file__).resolve().parents[1] /
            "data/texture_pins/stock-textures.json").read_text())
    sources = inventory["sha256"]
    cooks = inventory["cooked_sha256"]

    pins = {**sources, **cooks}
    receipts = HashReceipts(target / '.deploy-receipts.json')
    parents = {}
    # Remove only unpinned/invalid receipts; retained stock stamps keep their inode.
    for stamp in (target / "data/tgl").rglob("*.cookstamp"):
        if stamp.relative_to(target).as_posix()[:-10] not in pins:
            stamp.unlink()

    def reconcile(item):
        rel, expected = item
        path = contained_path(target, rel, parents=parents)
        stamp = Path(str(path) + '.cookstamp')
        if not path.is_file():
            stamp.unlink(missing_ok=True)
            return None
        accepted = [expected] if isinstance(expected, str) else expected
        digest = receipts.digest(path)
        if digest not in accepted:
            stamp.unlink(missing_ok=True)
            return None
        return path, stamp, digest

    with ThreadPoolExecutor(max_workers=max(1, min(jobs, jobs_limit()))) as pool:
        verified = [row for row in pool.map(reconcile, sorted(pins.items())) if row]
    missing = [row for row in verified if 'fnv:' + row[2] not in receipts.rows]
    if missing:
        for row, value in zip(missing, stock_fnv([row[0] for row in missing])):
            if receipts.digest(row[0], force=True) != row[2]:
                raise ValueError(f'stock texture changed during native hash: {row[0]}')
            receipts.rows['fnv:' + row[2]] = value
    for path, stamp, digest in verified:
        content = f"mc2-stock-v1 {receipts.rows['fnv:' + digest]}\n"
        if not stamp.is_file() or stamp.read_text(encoding='ascii', errors='replace') != content:
            pending = stamp.with_name(stamp.name + f'.{os.getpid()}.tmp')
            pending.write_text(content, encoding='ascii')
            os.replace(pending, stamp)
    receipts.save()
    count = sum(path.suffix.casefold() == '.ktx2' for path, _, _ in verified)
    print(f"[deploy_payload] stock texture receipts verified/backfilled: {count}", flush=True)
    return count


def sha(path):
    with Path(path).open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()


def replace_retry(pending, path, attempts=8):
    """Publish `pending` over `path`; False when a concurrent deploy keeps the target open.

    Windows os.replace raises PermissionError while another process has the destination open. The tables
    and receipts this publishes are hash caches (a miss only re-hashes), so retry briefly and let the caller skip."""
    for attempt in range(attempts):
        try:
            Path(pending).replace(path)
            return True
        except PermissionError:
            time.sleep(0.05 * (attempt + 1))
    return False


def write_table(path, rows):
    """Per-writer temp file plus replace_retry for a machine-wide receipt table; never fatal. The thread id is part of the name:
    two deploys in one process (threads) share a pid and would open, replace and unlink the same temp file."""
    pending = path.with_name(path.name + f'.{os.getpid()}.{threading.get_ident()}.tmp')
    try:
        pending.write_text(json.dumps(rows, separators=(',', ':')))
        if not replace_retry(pending, path):
            print(f"[kit_payload] receipt table {path.name} busy (concurrent deploy); skipped, the next run re-hashes")
    finally:
        pending.unlink(missing_ok=True)


class HashReceipts:
    """Private, disposable hash cache; metadata drift forces byte verification."""
    def __init__(self, path, shared=None):
        """`shared`: another HashReceipts (machine-wide, for read-only reference files such as the kit store) consulted
        on a miss; a row is adopted only when its full stamp (size, mtime, ctime, inode, NTFS ChangeTime) matches."""
        self.path = Path(path)
        self.shared = shared
        self.seed_rows = None if self.path.name == ".deploy-receipts.json" else {}
        try:
            self.rows = json.loads(self.path.read_text())
            if not isinstance(self.rows, dict):
                self.rows = {}
        except (OSError, ValueError):
            self.rows = {}

    @staticmethod
    def stamp(path):
        info = os.stat(path)
        stamp = [info.st_size, info.st_mtime_ns, info.st_ctime_ns, info.st_ino]
        if os.name == 'nt':
            # Windows st_ctime is birth time. NTFS ChangeTime also catches writes
            # whose length and last-write timestamp were deliberately restored.
            import ctypes
            import msvcrt
            basic = (ctypes.c_longlong * 5)()
            with open(path, 'rb') as stream:
                handle = ctypes.c_void_p(msvcrt.get_osfhandle(stream.fileno()))
                if not ctypes.windll.kernel32.GetFileInformationByHandleEx(handle, 0, ctypes.byref(basic), 40):
                    raise ctypes.WinError()
            stamp.append(basic[3])
        return stamp

    def _seed_digest(self, path, stamp):
        """The sha256 the lean seed beside this install recorded for the very file (same inode, size, mtime and ChangeTime), or None.

        12-23: a new lane install is links to that seed, and its first deploy read 14 GB of them again. v0.4 has no seed beside it."""
        if self.seed_rows is None:
            try:
                self.seed_rows = json.loads((self.path.parent.parent / "_lean-seed/.seed-parity-verification.json").read_text(encoding="utf-8"))
            except (OSError, ValueError):
                self.seed_rows = {}
        if not self.seed_rows or len(stamp) != 5:
            return None
        try:
            row = self.seed_rows.get(Path(path).absolute().relative_to(self.path.parent.absolute()).as_posix().casefold())
            size, mtime, _birth, inode, change = stamp
            return row["sha256"] if row["stamp"] == [os.stat(path).st_dev, inode, size, mtime, change] else None
        except (ValueError, KeyError, TypeError):
            return None

    def digest(self, path, *, force=False, hasher=None, variant=''):
        stamp = self.stamp(path)
        key = variant + ':' + os.path.abspath(path)
        old = self.rows.get(key)
        if not force and isinstance(old, list) and old[:-1] == stamp:
            return old[-1]
        if not force and not variant and (known := self._seed_digest(path, stamp)):
            self.rows[key] = [*stamp, known]
            return known
        if self.shared is not None and not force and hasher is None and not variant:
            other = self.shared.rows.get(key)
            if isinstance(other, list) and other[:-1] == stamp:
                self.rows[key] = other
                return other[-1]
        for _ in range(4):
            # A hardlink another install adds to this inode mid-hash moves its ChangeTime without touching the bytes:
            # re-stamp and hash again; only a file that never settles is an error.
            value = (hasher or sha)(path)
            if self.stamp(path) == stamp:
                break
            stamp = self.stamp(path)
        else:
            raise ValueError(f"file changed during hash verification: {path}")
        self.rows[key] = [*stamp, value]
        if self.shared is not None and hasher is None and not variant:
            self.shared.rows[key] = self.rows[key]
        return value

    def save(self, merge=False):
        if merge:  # a machine-wide table: keep other deploys' rows, ours win
            try:
                on_disk = json.loads(self.path.read_text())
                if isinstance(on_disk, dict):
                    self.rows = on_disk | self.rows
            except (OSError, ValueError):
                pass
        self.path.parent.mkdir(parents=True, exist_ok=True)
        write_table(self.path, self.rows)
        if self.shared is not None:
            self.shared.save(merge=True)


class InodeSums:
    """Machine-wide disposable table: sha256 of hardlinked cache files, keyed by volume+inode with size and mtime.

    A hardlink to a verified shared recipe is the same bytes as the verified file (same inode); other installs linking it
    bump its ChangeTime, so a ChangeTime stamp cannot be trusted across installs, but inode+size+mtime can."""
    def __init__(self, path):
        self.path = Path(path)
        try:
            self.rows = json.loads(self.path.read_text())
            if not isinstance(self.rows, dict):
                self.rows = {}
        except (OSError, ValueError):
            self.rows = {}
        self.dirty = False

    @staticmethod
    def ident(path):
        st = os.stat(path)
        return f"{st.st_dev}:{st.st_ino}", [st.st_size, st.st_mtime_ns], st.st_nlink

    def known(self, path, sha_hex):
        try:
            key, meta, links = self.ident(path)
        except OSError:
            return False
        row = self.rows.get(key)
        return links > 1 and isinstance(row, list) and row[:2] == meta and row[2] == sha_hex

    def record(self, path, sha_hex):
        try:
            key, meta, _ = self.ident(path)
        except OSError:
            return
        if self.rows.get(key) != [*meta, sha_hex]:
            self.rows[key] = [*meta, sha_hex]
            self.dirty = True

    def save(self):
        if not self.dirty:
            return
        try:
            on_disk = json.loads(self.path.read_text())
            if isinstance(on_disk, dict):
                self.rows = on_disk | self.rows
        except (OSError, ValueError):
            pass
        self.path.parent.mkdir(parents=True, exist_ok=True)
        write_table(self.path, self.rows)


def contained_path(root, rel, *, parents=None):
    """Require a canonical relative member and a contained resolved destination."""
    win = PureWindowsPath(rel)
    if (not rel or win.drive or win.root or "\\" in rel
            or any(p in ("", ".", "..") for p in rel.split("/"))):
        raise ValueError(f"unsafe kit path: {rel}")
    root = Path(root).resolve() if parents is None else Path(root)
    path = root / rel
    if parents is None:
        path = path.resolve()
    else:
        parent = path.parent
        if parent not in parents:
            parents[parent] = parent.resolve()
        path = parents[parent] / path.name
        if path.is_symlink():
            path = path.resolve()
    if not path.is_relative_to(root):
        raise ValueError(f"unsafe kit path: {rel}")
    return path


def checked_files(root, rows, receipts=None):
    """Reject absent, altered and unsafe package members before copying any bytes."""
    root = Path(root).resolve()
    seen = set()
    folded = set()
    parents = {}
    for row in rows:
        rel = row["path"]
        path = contained_path(root, rel, parents=parents)
        if rel.casefold() in folded:
            raise ValueError(f"unsafe/duplicate kit path: {rel}")
        seen.add(rel)
        folded.add(rel.casefold())
        if (not path.is_file() or path.stat().st_size != row["bytes"]
                or (receipts.digest(path) if receipts else sha(path)) != row["sha256"]):
            raise ValueError(f"missing/mismatched pinned kit file: {path}")
    return seen


def runtime_manifest(manifest):
    """Keep authored IR in the pinned store; the game consumes GLBs and native recipes."""
    return dict(manifest, files=[r for r in manifest["files"]
                                if not (r["path"].startswith("content/") and r["path"].endswith(".mc2ir.json"))])


def build_importer(src_root, jobs=None):
    """Ninja checks the real source/header closure even when an old exe exists."""
    from provision_deps import provision
    provision()
    import configure_ninja as cn
    from bootstrap_worktree_build import find_cmake
    root = Path(src_root).resolve()
    tree = root / "build-cc-tgdump"
    import deps_guard
    deps_guard.drop_dead_drive_state(tree)   # 12-21: F: became D:; cached F:/mc2-deps paths failed every lane's tree cook
    cmake = find_cmake()
    jobs = str(jobs_limit() if jobs is None else jobs)
    commands = []
    if not all((tree / name).is_file() for name in ("build.ninja", "CMakeCache.txt")):
        # MC2_COMPILE_CACHE=0 is configure_ninja's opt-out (a host without the shared sccache: the laptop gate)
        flags, env = cn.cache_cmake_args(str(root)) if os.environ.get("MC2_COMPILE_CACHE") != "0" else ([], None)
        commands.append(([cmake, "-S", str(root / "tools/tg_import_dump"), "-B", str(tree),
                          "-G", "Ninja", f"-DCMAKE_MAKE_PROGRAM={cn.NINJA}",
                          "-DCMAKE_BUILD_TYPE=RelWithDebInfo", *flags], env))
    commands.append(([cmake, "--build", str(tree), "--config", "RelWithDebInfo",
                      "--target", "tg_import_dump", "--parallel", jobs], None))
    import build_tokens
    for command, env in commands:
        with (build_tokens.pooled_command(command, label="tg_import_dump") if "--build" in command else contextlib.nullcontext(command)) as pooled:
            failed = cn.under_vcvars(subprocess.list2cmdline(pooled), env)
        if failed:
            raise ValueError("pinned kit importer build failed")
    tool = tree / "tg_import_dump.exe"
    if not tool.is_file():
        raise ValueError(f"kit importer build produced no executable: {tool}")
    return tool


from smoke_lib.paths import COOK_CACHE_ROOT, SCRATCH_ROOT

COOK_CACHE_DEFAULT = COOK_CACHE_ROOT
COOK_KEEP_KEYS = 8
COOK_KEEP_SECONDS = 14 * 86400
# GUARD cook-cache 12-18: was a 24 h protect window; at ~8 new importer keys an hour nothing was ever evicted (A:/mc2-cook-cache/models hit
# 182 GB, A: lost 60 GB in 2 h). A key now survives only its in-flight grace or a live deploy's .inuse-<pid> marker, under a hard size cap.
COOK_PROTECT_SECONDS = 30 * 60
COOK_CAP_BYTES = int(float(os.environ.get("MC2_COOK_CACHE_CAP_GB") or 40) * 2**30)
COOK_LOCK_WAIT = 900


def cook_cache_root():
    """MC2_COOK_CACHE, else the cache under the gate's E: root (the farm laptop has no E: drive; laptop_gate sets
    MC2_GATE_EROOT), else A:/mc2-cook-cache."""
    if os.environ.get("MC2_COOK_CACHE"):
        return Path(os.environ["MC2_COOK_CACHE"])
    eroot = os.environ.get("MC2_GATE_EROOT", "").rstrip("/\\")
    return Path(eroot + "/mc2-cook-cache") if eroot else Path(COOK_CACHE_DEFAULT)


GATE_LISTS = re.compile(r"Gates/(?:gate_rows_\d+\.inc|gate_index\.gen\.h)$")   # one line per setting of the whole engine
OPTIONS_HEADER = "Gates/render_options.h"


def _settings_read(root, names):
    """{setting: its source line} for the settings the files `names` mention; every other setting cannot reach the importer.

    The files above list every setting, so hashing them whole made each new setting recook every tree."""
    root = Path(root)
    texts = {n: (root / n).read_text(encoding="utf-8", errors="replace") for n in names
             if n != OPTIONS_HEADER and not GATE_LISTS.match(n) and (root / n).is_file()}
    rows = {}
    for f in sorted((root / "Gates").glob("gate_rows_*.inc")):
        rows.update((m[1], m[0]) for m in re.finditer(r'^[GLP]\((?:\w+, )?"(MC2_\w+)"[^\n]*', f.read_text(encoding="utf-8"), re.MULTILINE))
    read, pending = {}, {g for text in texts.values() for g in re.findall(r'"(MC2_\w+)"', text)}
    while pending:   # a row may name another: inherits("MC2_PARENT")
        gate = pending.pop()
        if gate in rows and gate not in read:
            read[gate] = rows[gate]
            pending.update(re.findall(r'"(MC2_\w+)"', rows[gate]))
    if OPTIONS_HEADER in names and (root / OPTIONS_HEADER).is_file():
        # An option is a member `int name = 2;` plus a table row `...&RenderOptions::name...`; all other code of the header counts.
        option = re.compile(r"^ +(?:(?:bool|int|float|long) +(\w+) *=[^;(]*;|detail::\w+Opt *\([^\n]*&RenderOptions::(\w+))")
        lines, code = {}, []
        for line in (root / OPTIONS_HEADER).read_text(encoding="utf-8").splitlines():
            line = line.split("//", 1)[0].rstrip()
            m = option.match(line)
            if m:
                lines.setdefault(m[1] or m[2], []).append(line)
            elif line:
                code.append(line)
        words = set(re.findall(r"\w+", "\n".join(code + list(texts.values()))))
        read[OPTIONS_HEADER] = "\n".join(code)
        read.update((f"option {name}", "\n".join(ls)) for name, ls in lines.items() if name in words)
    return read


def _importer_inputs(root, tree):
    """Repo files the importer in `tree` is built from, as ninja knows them: each header a compiler opened, each source, each build script.

    Files below build*/ stay out. CMake writes them from inputs listed here, and assimp's revision.h holds the commit and branch of its
    worktree: it gave every worktree a key of its own (12-22: 25 full tree cooks in 50 deploys). Without a list there is no key: ValueError."""
    import configure_ninja as cn
    names = set()
    for query in (["deps"], ["inputs", "tg_import_dump.exe", "build.ninja"]):
        r = subprocess.run([cn.NINJA, "-C", str(tree), "-t", *query], capture_output=True, text=True, timeout=120,
                           **console_child.child_kwargs(redirected=True))
        found = set()
        for line in set(r.stdout.splitlines()):
            if query == ["deps"] and not line.startswith("    "):
                continue
            try:
                rel = (Path(tree) / line.strip().strip('"')).resolve().relative_to(root)  # ninja's paths are relative to its dir
            except (ValueError, OSError):
                continue   # the compiler, the Windows SDK, SDL
            if rel.parts and not rel.parts[0].startswith("build"):
                found.add(rel.as_posix())
        if r.returncode or not found:
            raise ValueError(f"importer source key: ninja -t {query[0]} lists no inputs for {tree} (exit {r.returncode}): {r.stderr.strip()[-300:]}")
        names |= found
    return names


IMPORTER_KEEP = 8
IMPORTER_IN_USE_S = 24 * 3600   # longer than any deploy


def ready_importer(src_root):
    """(importer, its key) that another tree built from the very inputs `src_root` has, or None.

    Each new lane compiled the same importer, mostly to find that no recipe is missing (12-23: 571 s of a deploy, 490 of them in the build line).
    A stored importer names every file it was built from; when those files here give its key, its build here would be the same."""
    store = cook_cache_root() / "importers"
    if not store.is_dir():
        return None
    with blob_lock(store):   # no deploy cleans up between the look and the mark "used"
        return _ready_importer(src_root, store)


def _ready_importer(src_root, store):
    rows = []
    for f in store.glob("*/inputs.json"):
        with contextlib.suppress(OSError):
            rows.append((f.stat().st_mtime, f))
    for _, f in sorted(rows, reverse=True)[:IMPORTER_KEEP]:
        try:
            row = json.loads(f.read_text(encoding="utf-8"))
            key = importer_source_key(src_root, None, row["inputs"])
            if (_importer_folder(src_root, key, row["inputs"]) != f.parent.name
                    or any(sha(f.parent / name) != digest for name, digest in row["files"].items())):
                continue
            os.utime(f)   # the newest are kept
        except (OSError, ValueError, KeyError, TypeError):
            continue
        return f.parent / "tg_import_dump.exe", key
    return None


def _importer_folder(src_root, key, inputs):
    """The store folder for `key`: with a suffix when the tree has a header that no compile opened and that is named like one it did open. Such a
    header may be found first in a tree that has it, and no listed input tells (a name of the system's own headers is not looked for)."""
    root, inputs = Path(src_root), set(inputs)
    opened = {n.rsplit("/", 1)[-1].casefold() for n in inputs}
    heads = [p for d in ("mclib", "GameOS", "Platform", "tools/tg_import_dump") for p in (root / d).rglob("*.h*")] + list(root.glob("*.h*"))
    rivals = sorted(rel for p in heads if p.name.casefold() in opened and (rel := p.relative_to(root).as_posix()) not in inputs)
    return key + ("-" + hashlib.sha256("\n".join(rivals).encode()).hexdigest()[:8] if rivals else "")


def share_importer(src_root, tool, key):
    """Keep a built importer for ready_importer()."""
    store, tool = cook_cache_root() / "importers", Path(tool)
    row = dict(inputs=sorted(_importer_inputs(Path(src_root).resolve(), tool.parent)), files={})
    home = store / _importer_folder(src_root, key, row["inputs"])
    if home.is_dir():
        return
    store.mkdir(parents=True, exist_ok=True)
    pending = Path(tempfile.mkdtemp(prefix=".new-", dir=store))
    try:
        for f in (tool, *tool.parent.glob("*.dll")):
            shutil.copyfile(f, pending / f.name)
            row["files"][f.name] = sha(pending / f.name)
        (pending / "inputs.json").write_text(json.dumps(row), encoding="utf-8")
        with contextlib.suppress(OSError):   # another deploy kept the same one first
            os.rename(pending, home)
    finally:
        shutil.rmtree(pending, ignore_errors=True)
    with blob_lock(store):
        for f in sorted(store.glob("*/inputs.json"), key=lambda f: f.stat().st_mtime, reverse=True)[IMPORTER_KEEP:]:
            if time.time() - f.stat().st_mtime > IMPORTER_IN_USE_S:   # else a deploy may be about to run it
                shutil.rmtree(f.parent, ignore_errors=True)


def importer_source_key(src_root, tree=None, inputs=None):
    """Digest of what the importer is built from (sources, headers, build scripts), not of its exe.

    The exe differs per worktree (embedded paths, PDB stamps), which made every lane miss the shared cook.
    `tree` is the importer's built ninja tree, which knows the inputs (`inputs`: that list, from another tree); without one every mclib/GameOS
    header counts.
    An input that cannot be read raises ValueError: a key without it would serve recipes of another importer."""
    root = Path(src_root).resolve()
    names = {"tools/tg_import_dump/CMakeLists.txt"}
    names.update(p.relative_to(root).as_posix() for p in (root / "cmake").glob("*.cmake"))  # modules the importer includes
    names.update(p.relative_to(root).as_posix() for p in (root / "tools/tg_import_dump").glob("*")
                 if p.suffix in (".cpp", ".h"))
    cmake = root / "tools/tg_import_dump/CMakeLists.txt"
    if cmake.is_file():
        names.update(p for p in re.findall(r"\$\{MC2_ROOT\}/([\w./-]+)", cmake.read_text())
                     if Path(p).suffix in (".cpp", ".h", ".c", ".hpp"))
    if inputs is not None:
        names.update(inputs)
    elif tree is not None:
        names |= _importer_inputs(root, tree)
    else:
        for d in ("mclib", "GameOS"):
            names.update(p.relative_to(root).as_posix() for p in (root / d).rglob("*") if p.suffix in (".h", ".hpp"))
    missing = sorted(n for n in names if not (root / n).is_file())
    if missing:
        raise ValueError(f"importer source key: {len(missing)} input(s) of the importer are missing in {root}: {', '.join(missing[:5])}")
    h = hashlib.sha256()
    settings = _settings_read(root, {n for n in names if not n.startswith("3rdparty/")})
    for n in sorted(names):
        if n != OPTIONS_HEADER and not GATE_LISTS.match(n):
            text = (root / n).read_bytes().replace(b"\r\n", b"\n")   # a lane's tool may leave CRLF in a file git holds with LF (12-22: 2 of 14 trees)
            h.update(n.encode() + b"\0" + hashlib.sha256(text).digest())
    for name, text in sorted(settings.items()):
        h.update(f"{name}\0{text}\0".encode())
    # Vendored trees join whole, by git tree id: without a ninja tree nothing else names their files.
    vendored = ["assimp", "include", "tracy"]
    third = console_child.run_console(subprocess.run, ["git", "-C", str(root), "rev-parse", *(f"HEAD:3rdparty/{v}" for v in vendored)],
                                      capture_output=True, text=True)
    if third.returncode or len(third.stdout.split()) != len(vendored):
        raise ValueError(f"importer source key: git has no tree id for 3rdparty {vendored} in {root}: {third.stderr.strip()[-300:]}")
    h.update(third.stdout.encode())
    print(f"[deploy_payload] importer source key ({'stored' if inputs is not None else 'broad' if tree is None else 'ninja'}, {len(names)} files, {len(settings)} settings)")
    return h.hexdigest()


def _pid_alive(pid):
    try:
        import psutil  # noqa: PLC0415
    except ImportError:
        return True   # cannot tell: the marker protects the key (fail closed)
    return psutil.pid_exists(pid)


def cook_key_in_use(key_dir, alive=_pid_alive):
    """True while a live deploy holds a .inuse-<pid> marker in this key dir (dead pids' markers are removed)."""
    busy = False
    for m in Path(key_dir).glob(".inuse-*"):
        try:
            pid = int(m.name.split("-", 1)[1])
        except ValueError:
            continue
        try:
            fresh = time.time() - m.stat().st_mtime < COOK_KEEP_SECONDS
        except OSError:
            continue
        if fresh and alive(pid):
            busy = True
        else:
            m.unlink(missing_ok=True)
    return busy


def cook_cache_bytes(cache_root):
    """Bytes the shared cook cache holds on disk: each hardlinked inode counted once (key entries share blobs/)."""
    seen, total = set(), 0
    for sub in ("models", "blobs"):
        for dirpath, _dirs, files in os.walk(Path(cache_root) / sub):
            for f in files:
                try:
                    st = os.stat(os.path.join(dirpath, f))
                except OSError:
                    continue
                ident = (st.st_dev, st.st_ino) if st.st_ino else os.path.join(dirpath, f)
                if ident not in seen:
                    seen.add(ident)
                    total += st.st_size
    return total


def prune_cook_cache(root, keep, cap=None, alive=_pid_alive):
    """LRU eviction of importer keys under `root` (= <cache>/models) -> bytes left.

    Never evicted: the caller's key, a key a live deploy has marked in use, or one touched in the last COOK_PROTECT_SECONDS.
    Keys beyond the newest COOK_KEEP_KEYS (or idle past COOK_KEEP_SECONDS) go; then oldest-first until the cache is under `cap`.
    Unreferenced blobs (nlink 1) are dropped. Still over the cap afterwards = ALARM line (everything left is live)."""
    root = Path(root)
    cache_root = root.parent
    cap = COOK_CAP_BYTES if cap is None else cap
    now = time.time()
    dirs = sorted((d for d in root.iterdir() if d.is_dir()), key=lambda d: d.stat().st_mtime, reverse=True)

    def evictable(d):
        return d.name != keep and now - d.stat().st_mtime >= COOK_PROTECT_SECONDS and not cook_key_in_use(d, alive)

    def gc_blobs():
        with blob_lock(cache_root):   # a blob just published has one link until its publisher links it
            for b in (cache_root / "blobs").glob("*.mci"):
                try:
                    if b.stat().st_nlink <= 1:
                        b.unlink()
                except OSError:
                    pass

    left = []
    for i, d in enumerate(dirs):
        if (i >= COOK_KEEP_KEYS or now - d.stat().st_mtime > COOK_KEEP_SECONDS) and evictable(d):
            shutil.rmtree(d, ignore_errors=True)
        else:
            left.append(d)
    gc_blobs()
    total = cook_cache_bytes(cache_root)
    for d in reversed(left):   # oldest first
        if total <= cap:
            break
        if evictable(d):
            shutil.rmtree(d, ignore_errors=True)
            gc_blobs()
            total = cook_cache_bytes(cache_root)
    if total > cap:
        print(f"[deploy_payload] ALARM GUARD cook-cache: {cache_root} holds {total / 2**30:.1f} GB > cap {cap / 2**30:.1f} GB "
              f"and every remaining key is live", file=sys.stderr)
    return total


_BLOB_THREAD_LOCK = threading.Lock()


@contextlib.contextmanager
def blob_lock(cache_root, wait=COOK_LOCK_WAIT):
    """Exclusive across threads and processes: a blob's publication plus its first link, and the collector's nlink check plus unlink.
    Without it a collector sees a freshly published blob at one link and deletes it before the publisher links it (Astra #24)."""
    locks = Path(cache_root) / "locks"
    locks.mkdir(parents=True, exist_ok=True)
    with _BLOB_THREAD_LOCK, console_child.hold_priority():   # a merge deploy waits for the same lock
        fd = os.open(locks / "blobs.lock", os.O_CREAT | os.O_RDWR)
        try:
            deadline = time.monotonic() + wait
            while True:
                try:
                    if os.name == "nt":
                        msvcrt.locking(fd, msvcrt.LK_NBLCK, 1)
                    else:
                        fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
                    break
                except OSError:
                    if time.monotonic() > deadline:
                        raise TimeoutError(f"blob lock {locks / 'blobs.lock'} held for over {wait} s") from None
                    time.sleep(0.05)
            try:
                yield
            finally:
                if os.name == "nt":
                    os.lseek(fd, 0, os.SEEK_SET)
                    msvcrt.locking(fd, msvcrt.LK_UNLCK, 1)
                else:
                    fcntl.flock(fd, fcntl.LOCK_UN)
        finally:
            os.close(fd)


def publish_blob(cache_root, src, row):
    """Content-addressed store <cache>/blobs/<sha256>.mci. Identical recipes cooked under different importer keys share one blob,
    so a new key whose output is unchanged (12-18: byte-identical recipes under every key) writes no new cache bytes."""
    blobs = Path(cache_root) / "blobs"
    blobs.mkdir(parents=True, exist_ok=True)
    blob = blobs / f"{row['sha256']}.mci"
    try:
        if blob.stat().st_size == row['bytes'] and sha(blob) == row['sha256']:
            return blob
    except OSError:
        pass
    pending = blobs / f"{row['sha256']}.{os.getpid()}.{threading.get_ident()}.tmp"
    try:
        shutil.copyfile(src, pending)
        if sha(pending) != row['sha256']:
            raise ValueError(f'shared recipe copy mismatch: {pending}')
        try:
            os.replace(pending, blob)
        except PermissionError:   # a stale bad blob that is read-only or held open: drop it, else publish without dedup
            try:
                os.chmod(blob, 0o666)
                blob.unlink()
                os.replace(pending, blob)
            except OSError:
                return Path(src)
    finally:
        pending.unlink(missing_ok=True)
    return blob


def acquire_cook_lock(lock, ready, wait=COOK_LOCK_WAIT):
    """One cooker per key. True: caller owns the lock and cooks. False: the holder published, or we timed out."""
    deadline = time.monotonic() + wait
    ticker = threading.Event()
    while True:
        try:
            os.close(os.open(lock, os.O_CREAT | os.O_EXCL | os.O_WRONLY))
            return True
        except FileExistsError:
            if ready():
                return False
            try:
                if time.time() - os.path.getmtime(lock) > wait:  # stale lock from a dead cooker
                    os.unlink(lock)
                    continue
            except OSError:
                continue
            if time.monotonic() > deadline:
                return False
            ticker.wait(2)


def _model_row(path):
    if path.stat().st_size > MODEL_RECIPE_MAX_BYTES:
        raise ValueError(f"recipe exceeds reader cap ({MODEL_RECIPE_MAX_BYTES} bytes): {path}")
    return dict(path=path.name, bytes=path.stat().st_size, sha256=sha(path))


NEAR_BLOBS = "_cook-blobs"
NEAR_BLOB_KEEP_S = 24 * 3600


def near_blobs(install):
    """The recipe store of the lane installs on another drive than the shared cache (12-22: D:/mc2-seed), or None for any other install. Links do not
    cross drives, so without it each lane install there held its own 1.9 GB of recipes."""
    from smoke_lib.paths import LANE_INSTALL_ROOTS
    place = Path(install).resolve()
    return next((Path(r) / NEAR_BLOBS for r in LANE_INSTALL_ROOTS if place.is_relative_to(Path(r).resolve())), None)


def _near_copy(src, sha256, store, sums):
    """`src`'s verified copy in `store`, made on first use."""
    blob = store / f"{sha256}.mci"
    if not (blob.is_file() and (sums.known(blob, sha256) or sha(blob) == sha256)):
        store.mkdir(parents=True, exist_ok=True)
        pending = store / f"{sha256}.{os.getpid()}.{threading.get_ident()}.tmp"
        try:
            shutil.copyfile(src, pending)
            if sha(pending) != sha256:
                raise OSError(f"copy of {src} does not match its hash")
            os.replace(pending, blob)
        finally:
            pending.unlink(missing_ok=True)
    return blob


def prune_near_blobs(store, now=None):
    """Drop recipes that no install links any more, a day after they were copied."""
    for blob in Path(store).glob("*.mci") if store else ():
        try:
            st = blob.stat()
            if st.st_nlink <= 1 and (now or time.time()) - st.st_mtime > NEAR_BLOB_KEEP_S:
                blob.unlink()   # a deploy that wanted it a moment ago copies it again
        except OSError:
            pass


def _link_or_copy(src, dst, near=None):
    """Install a verified cache file under a private directory entry (never write through a shared inode). `near` -> a file with the same bytes on the
    drive of `dst`, asked only when `src` cannot be linked."""
    pending = dst.with_name(dst.name + f'.{os.getpid()}.tmp')
    try:
        try:
            os.link(src, pending)
        except OSError:  # cross-volume or no hardlinks
            try:
                if near is None:
                    raise
                os.link(near(), pending)
            except OSError:   # private copy
                pending.unlink(missing_ok=True)
                shutil.copyfile(src, pending)
        os.replace(pending, dst)
    finally:
        pending.unlink(missing_ok=True)


TREES = "data/model_overrides"


def _tree_sources(registry):
    """The models of the tree overrides in models.json."""
    def sources(value):
        if isinstance(value, dict):
            for key, child in value.items():
                if key == "source" and isinstance(child, str) and child.endswith(".glb"):
                    yield child
                else:
                    yield from sources(child)
        elif isinstance(value, list):
            for child in value:
                yield from sources(child)

    paths = set()
    for record in json.loads(Path(registry).read_text()).get("overrides", ()):
        if record.get("replaces", "").startswith("tree:") and record.get("materials"):
            paths.update(sources(record))
    return paths


def _recipe_version(importer):
    return hashlib.sha256((importer + json.dumps(IMPORT_ARGS)).encode()).hexdigest()


def precook_trees(files, tool, scratch, digest, cooker=subprocess.run, *, importer_key):
    """Cook the tree recipes that an install will need and the shared cache lacks, before that install is written. -> how many were cooked.

    `files`: {path below the install: file} of data/model_overrides as the install will have it; `digest(file)` -> its sha256. The models are
    copied into `scratch` (the importer finds them by their path below the install); finish_trees() then finds every recipe in the cache."""
    registry = files.get(f"{TREES}/models.json")
    if registry is None:
        return 0
    shared = cook_cache_root() / "models" / _recipe_version(importer_key)[:16]
    todo = {}
    for rel in sorted(_tree_sources(registry)):
        model = files.get(f"{TREES}/{rel}")   # a missing or unsafe one is finish_trees()'s to refuse
        if model is not None and not (shared / (key := digest(model)) / "row.json").is_file():
            todo.setdefault(key, (rel, model))
    if not todo:
        return 0
    stage = Path(scratch) / TREES
    for rel, model in todo.values():
        (stage / rel).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(model, stage / rel)
    (stage / "models.json").write_text(json.dumps({"overrides": [{"replaces": "tree:precook", "materials": {"version": 2}, "source": rel}
                                                                 for rel, _ in todo.values()]}))
    finish_trees(scratch, tool, cooker, importer_key=importer_key)
    return len(todo)


def finish_trees(target_dir, tool, cooker=subprocess.run, *, importer_key=None):
    """Prewarm the native recipes for loose tree overrides after asset synchronization."""
    target = Path(target_dir)
    root = target / TREES
    registry = root / "models.json"
    if not registry.is_file():
        return
    paths = _tree_sources(registry)
    if paths:
        rows = []
        for rel in sorted(paths):
            path = contained_path(root.resolve(), rel)
            rows.append(dict(path=rel, bytes=path.stat().st_size, sha256=sha(path)))
        finish(target, dict(files=rows), tool, cooker, kit_rel=Path(TREES),
               importer_key=importer_key, receipt_name="trees-cook.json", exact_files=False)


def finish(target_dir, manifest, tool, cooker=subprocess.run, *, kit_rel=KIT_REL, importer_key=None, cache_root=None,
           receipt_name=None, exact_files=True):
    """Verify installed sources and bring cache/content-model up to date, cooking only models with no valid recipe.

    Recipes are keyed per model: sha256(GLB) + importer version (importer source closure + import args).
    Lookup order per model: the install's own receipt (a seed carries it), the shared cache, then cook that one
    model and publish it to the shared cache. A model is never recooked because an unrelated file changed."""
    manifest = runtime_manifest(manifest)
    target = Path(target_dir).resolve()
    kit = target / kit_rel
    hashes = HashReceipts(target / '.deploy-receipts.json')
    paths = checked_files(kit, manifest["files"], hashes)
    extra = {p.relative_to(kit).as_posix() for p in kit.rglob("*") if p.is_file()} if exact_files else set()
    extra -= paths | {".modindex-cache"}
    if extra:
        files = ", ".join(str(kit / rel) for rel in sorted(extra))
        raise ValueError(f"unpinned kit files in install: {files}; "
                         "safe to delete if not in the kit manifest")
    models = sorted(p for p in paths if p.endswith(".glb"))
    model_shas = {r["path"]: r["sha256"] for r in manifest["files"] if r["path"].endswith(".glb")}
    version = _recipe_version(importer_key or hashes.digest(tool))
    cache = target / "cache/content-model"
    cache.mkdir(parents=True, exist_ok=True)
    receipt = cache / (receipt_name or ("industrial-cook.json" if kit_rel == KIT_REL else "vehicle-cook.json"))
    cache_root = Path(cache_root) if cache_root else cook_cache_root()
    shared_root = cache_root / "models" / version[:16]
    shared_root.mkdir(parents=True, exist_ok=True)
    (cache_root / "locks").mkdir(exist_ok=True)
    inuse = shared_root / f".inuse-{os.getpid()}"   # prune_cook_cache never evicts a key a live deploy is using
    inuse.touch()
    try:
        _finish_keyed(manifest, tool, cooker, kit, kit_rel, hashes, models, model_shas, version, cache, receipt,
                      cache_root, shared_root, receipt_name)
    finally:
        inuse.unlink(missing_ok=True)
    try:
        prune_near_blobs(near_blobs(target))
        prune_cook_cache(cache_root / "models", version[:16])
    except OSError:
        pass


def _finish_keyed(manifest, tool, cooker, kit, kit_rel, hashes, models, model_shas, version, cache, receipt,
                  cache_root, shared_root, receipt_name):
    target = cache.parent.parent

    try:
        prior = json.loads(receipt.read_text())
        by_glb = dict(prior["by_glb"]) if prior.get("importer") == version else {}
    except (OSError, ValueError, KeyError, TypeError, AttributeError):
        by_glb = {}

    sums = InodeSums(cache_root / "inode-sums.json")
    near = near_blobs(target)

    def verify_recipe(root, row):
        """Raise unless root/row is the pinned recipe. A hardlinked file whose inode, size and mtime match the table
        entry recorded when those bytes were verified is the same bytes; anything else is hashed."""
        path = root / row['path']
        if row['bytes'] > MODEL_RECIPE_MAX_BYTES or path.stat().st_size > MODEL_RECIPE_MAX_BYTES:
            raise ValueError(f"recipe exceeds reader cap ({MODEL_RECIPE_MAX_BYTES} bytes): {path}")
        try:
            if path.stat().st_size == row['bytes'] and sums.known(path, row['sha256']):
                return
        except OSError:
            pass
        checked_files(root, [row], hashes)
        sums.record(path, row['sha256'])

    def installed(row):
        try:
            verify_recipe(cache, row)
            return re.fullmatch(r'model-[0-9a-f]{16}\.mci', row['path']) is not None
        except (OSError, ValueError, KeyError, TypeError):
            return False

    def from_shared(glb_sha):
        """Verified row from the shared cache, linked into the install, or None."""
        entry = shared_root / glb_sha
        try:
            row = json.loads((entry / "row.json").read_text())
            if not re.fullmatch(r'model-[0-9a-f]{16}\.mci', row['path']):
                return None
            verify_recipe(entry, row)
            _link_or_copy(entry / row['path'], cache / row['path'], near and (lambda: _near_copy(entry / row['path'], row['sha256'], near, sums)))
            sums.record(entry / row['path'], row['sha256'])  # now linked: the inode is verified for every install
            os.utime(entry)
            return row
        except (OSError, ValueError, KeyError, TypeError):
            return None

    unique = {}
    for rel in models:
        unique.setdefault(model_shas[rel], rel)
    rows, todo = {}, {}
    for glb_sha, rel in unique.items():
        row = by_glb.get(glb_sha)
        if row and installed(row):
            rows[glb_sha] = row
        elif (row := from_shared(glb_sha)):
            rows[glb_sha] = row
        else:
            todo[glb_sha] = rel
    reused = len(rows)

    def cook_one(item):
        glb_sha, rel = item
        lock = cache_root / "locks" / f"{version[:16]}-{glb_sha[:24]}.lock"
        owner = acquire_cook_lock(lock, lambda: (shared_root / glb_sha / "row.json").is_file())
        try:
            row = from_shared(glb_sha)  # the previous holder may have published before we locked
            if row:
                return glb_sha, row
            result = cooker([str(tool), (kit_rel / rel).as_posix(), *IMPORT_ARGS],
                            cwd=target, capture_output=True, text=True, timeout=600,
                            env=dict(os.environ, OMP_NUM_THREADS="1"),
                            **console_child.child_kwargs(redirected=True))
            if result.returncode:
                raise ValueError(f"industrial native cook failed: {rel}: {result.stderr[-300:]}")
            keys = re.findall(r"\[CONTENT_COOK\].*?key=([0-9a-f]{16})", result.stdout + result.stderr)
            if len(keys) != 1:
                raise ValueError(f"industrial importer did not report one native recipe: {rel}")
            out = cache / f"model-{keys[0]}.mci"
            if not out.is_file() or out.stat().st_size == 0:
                raise ValueError(f"industrial cook produced no recipe: {rel}")
            row = _model_row(out)
            entry = shared_root / glb_sha
            entry.mkdir(parents=True, exist_ok=True)
            with blob_lock(cache_root):   # the collector must not take the published blob before this first link
                _link_or_copy(publish_blob(cache_root, out, row), entry / row['path'])   # dedup: one blob per recipe sha
            tmp_row = entry / f'row.json.{os.getpid()}.tmp'
            tmp_row.write_text(json.dumps(row))
            os.replace(tmp_row, entry / "row.json")
            return glb_sha, row
        finally:
            if owner:
                lock.unlink(missing_ok=True)

    def cook_model(item):
        try:
            return cook_one(item)
        except (OSError, ValueError, KeyError, subprocess.SubprocessError) as exc:
            if receipt_name != "trees-cook.json":
                raise
            print(f"[deploy_payload] WARN: tree model cook skipped: {item[1]}: {exc}; runtime will cook it")
            return item[0], None

    if todo:
        # Cookers may overwrite in place; detach shared inodes of anything not just verified.
        keep = {r['path'] for r in rows.values()}
        for path in cache.glob('model-*.mci'):
            if path.name not in keep and path.stat().st_nlink > 1:
                detached = path.with_name(path.name + '.detach')
                shutil.copyfile(path, detached)
                os.replace(detached, path)
        jobs = jobs_limit()
        with console_child.hold_priority(), ThreadPoolExecutor(max_workers=jobs) as pool:   # a merge deploy waits for the same per-model locks
            rows.update((g, r) for g, r in pool.map(cook_model, todo.items()) if r is not None)
        # The native recipe cache keeps only the newest model-*.mci by mtime and a write sweeps older entries, so a later
        # model's cook can evict a recipe an earlier model just produced. The shared cache holds every cooked recipe:
        # relink the evicted ones (links never trigger the native sweep); re-cook only if the shared entry is gone too.
        for _ in range(3):
            missing = [(g, rel) for g, rel in unique.items() if g in rows and not (cache / rows[g]['path']).is_file()]
            if not missing:
                break
            for g, rel in missing:
                row = from_shared(g) or cook_model((g, rel))[1]
                if row:
                    rows[g] = row
                else:
                    rows.pop(g, None)
    out_rows = sorted(({k: r[k] for k in ('path', 'bytes', 'sha256')} for r in rows.values()),
                      key=lambda r: r['path'])
    if receipt_name != "trees-cook.json" and len(out_rows) != len(set(model_shas.values())):
        raise ValueError(f"industrial cook incomplete: {len(out_rows)} recipes")
    # Stamped receipts (size, mtime, ctime, inode, NTFS ChangeTime) hold these hashes from this run; a drifted stamp
    # rehashes the bytes, so the evidence is the same and only unchanged files skip the second read.
    for row in out_rows:
        verify_recipe(cache, row)
    checked_files(kit, manifest["files"], hashes)
    sums.save()
    value = dict(identity=version, importer=version, by_glb=rows,
                 recipes={rel: rows[model_shas[rel]]['path'] for rel in models if model_shas[rel] in rows}, files=out_rows)
    receipt.write_text(json.dumps(value, indent=2) + "\n")
    hashes.save()
    label = "tree models" if receipt_name == "trees-cook.json" else kit_rel.name
    print(f"[deploy_payload] pinned {label} verified: {len(rows)} recipes for {len(models)} GLBs, "
          f"{reused} reused, {len(todo)} cooked")
    os.utime(shared_root)
