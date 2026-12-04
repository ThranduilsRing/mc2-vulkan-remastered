#!/usr/bin/env python3
"""Release packaging driver around tools/import_campaign.py.

  release_import.py <sources> --deploy <stage> --release-zip-dir <out> [--jobs N]
  release_import.py --base-only --deploy <stage> --release-zip-dir <out>

The importer converts the release campaigns one after another, minutes each. This driver runs the importer's own
import_campaign() for each campaign in a private worker install (a hardlink clone of the stage), moves the finished mods
into the stage, and then calls import_campaign.release_campaigns() unchanged with those results. The sources that build a
compatibility layer run first, in the stage itself, exactly as before. A worker that touches anything but its own mod
fails the cut: nothing here guesses at a merge. --jobs 1 is the plain serial importer.

--base-only packages the base paks and no campaign (size work on the base payload).
"""
import argparse
import json
import os
import queue
import shutil
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

TOOLS = Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS))
sys.path.insert(0, str(TOOLS.parent / "scripts"))
import console_child  # noqa: E402
import import_campaign as ic  # noqa: E402

COMPAT = ("mco-compat", "mc2x-compat")   # the layers import_campaign builds once and later campaigns only read
COPIED = 1 << 20                         # smaller compat files are copied, not linked: the importer rewrites its report in place


def release_sources(inventory):
    """Prepared source paths of docs/release-campaigns.md, in release order (the rows import_campaign.release_campaigns selects)."""
    sources = []
    for line in inventory.read_text(encoding="utf-8").splitlines():
        if line.startswith("| `") and line.count("|") == 7:
            source = line.split("|")[1].strip().strip("`")
            if source not in sources:
                sources.append(source)
    return sources


def tree(root):
    """{relative path: (size, mtime_ns)} of every file under root."""
    out = {}
    for directory, _, files in os.walk(root):
        for name in files:
            path = Path(directory) / name
            stat = path.stat()
            out[path.relative_to(root).as_posix()] = (stat.st_size, stat.st_mtime_ns)
    return out


def clone(stage, worker):
    """Worker install: the stage's files as hardlinks, its mods/ holding only the compatibility layers."""
    for directory, dirs, files in os.walk(stage):
        rel = Path(directory).relative_to(stage)
        if rel == Path("."):
            dirs[:] = [name for name in dirs if name not in ("mods", "paks")]
        (worker / rel).mkdir(parents=True, exist_ok=True)
        for name in files:
            os.link(Path(directory) / name, worker / rel / name)
    (worker / "mods").mkdir(exist_ok=True)
    for layer in COMPAT:
        if (stage / "mods" / layer).is_dir():
            for directory, _, files in os.walk(stage / "mods" / layer):
                rel = Path(directory).relative_to(stage)
                (worker / rel).mkdir(parents=True, exist_ok=True)
                for name in files:
                    source = Path(directory) / name
                    if source.stat().st_size < COPIED:
                        shutil.copyfile(source, worker / rel / name)
                    else:
                        os.link(source, worker / rel / name)


def unchanged(stage, worker, cloned):
    """Reason the worker (its finished mod already moved out) differs from the install it was cloned as, or None. The serial
    importer would have applied such a change to the shared install, so it cannot be reproduced from an isolated result.
    A hardlinked file rewritten in place shows up in the stage itself: parallel_import compares that at the end."""
    now = tree(worker)
    if set(now) != set(cloned):
        return f"file set changed: {sorted(set(now) ^ set(cloned))[:5]}"
    for rel in now:
        ours, theirs = worker / rel, stage / rel
        # Bytes decide: the importer rewrites the compat report with the same content on every import.
        if not (os.path.samefile(ours, theirs) or ours.read_bytes() == theirs.read_bytes()):
            return f"changed file {rel}"
    return None


def run_worker(source, worker, log):
    result = worker / ".release-import-result.json"
    with open(log, "w", encoding="utf-8") as stream:
        # background-launch: allow the importer itself (console tool, no window); never the engine
        run = subprocess.run([sys.executable, str(Path(__file__).resolve()), "--worker", str(source), "--deploy", str(worker),
                              "--result", str(result)], stdout=stream, stderr=subprocess.STDOUT,
                             **console_child.child_kwargs(redirected=True))
    if run.returncode or not result.is_file():
        raise RuntimeError(f"campaign import failed for {source} (log: {log})")
    value = json.loads(result.read_text(encoding="utf-8"))
    result.unlink()
    return value


def parallel_import(source_root, stage, jobs, logs):
    """{source path: import_campaign result} for every release source, imported as described in the module docstring."""
    sources = [source_root / name for name in release_sources(TOOLS.parent / "docs/release-campaigns.md")]
    results = {}
    while sources and not all((stage / "mods" / layer / "data").is_dir() for layer in COMPAT):
        source = sources.pop(0)   # the builders of the compatibility layers: serial, in the stage, the stock path
        results[source] = ic.import_campaign(source, stage)
        print(f"[campaigns] {source.name}: {results[source]['status']} (serial)", flush=True)
    if not sources:
        return results
    before = tree(stage)
    logs.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix=".import-workers-", dir=stage.parent) as scratch:
        workers, cloned, done = queue.Queue(), {}, Path(scratch) / "done"
        done.mkdir()
        for index in range(min(jobs, len(sources))):
            worker = Path(scratch) / str(index)
            clone(stage, worker)
            cloned[worker] = tree(worker)
            workers.put(worker)

        def one(source):
            worker = workers.get()
            try:
                value = run_worker(source, worker, logs / f"import-{source.name.replace('/', '_')}.log")
                os.rename(worker / "mods" / value["mod"], done / value["mod"])   # the next job starts from the same install
                reason = unchanged(stage, worker, cloned[worker])
                if reason:
                    raise RuntimeError(f"{source}: the import changed shared state ({reason}); rerun with --jobs 1")
                return value
            finally:
                workers.put(worker)

        with ThreadPoolExecutor(workers.qsize()) as pool:
            finished = list(pool.map(one, sources))
        for source, value in zip(sources, finished):   # each mod is its own directory: nothing merges
            os.rename(done / value["mod"], stage / "mods" / value["mod"])
            results[source] = value
            print(f"[campaigns] {source.name}: {value['status']} (worker)", flush=True)
    after = tree(stage)
    moved = {results[source]["mod"] for source in sources}
    drift = [rel for rel in set(before) | set(after) if before.get(rel) != after.get(rel)
             and not (rel.startswith("mods/") and rel.split("/")[1] in moved)]
    if drift:
        raise RuntimeError(f"stage files changed during the parallel import: {sorted(drift)[:10]}; rerun with --jobs 1")
    return results


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("source", nargs="?")
    parser.add_argument("--deploy", required=True, type=Path)
    parser.add_argument("--release-zip-dir", type=Path)
    parser.add_argument("--jobs", type=int, default=int(os.environ.get("MC2_RELEASE_IMPORT_JOBS") or 0))
    parser.add_argument("--base-only", action="store_true")
    parser.add_argument("--worker")
    parser.add_argument("--result", type=Path)
    args = parser.parse_args(argv)
    if args.worker:
        value = ic.import_campaign(args.worker, args.deploy)
        args.result.write_text(json.dumps(value), encoding="utf-8")
        return 0
    stage, paks = args.deploy.resolve(), os.environ.get("RELEASE_PAKS")
    if args.base_only:
        from assets.pack_assets import pack_release_base
        pack_release_base(stage, paks)
        ic.write_release_campaigns(stage, args.release_zip_dir, {}, {}, [], set())
        for path in args.release_zip_dir.glob("mc2-campaigns-pt*.zip"):
            path.unlink()   # holds only the inventory when no campaign is packaged
        return 0
    if not args.source:
        parser.error("the prepared release source root is required")
    jobs = args.jobs or max(1, (os.cpu_count() or 4) // 4)   # half the physical cores on an SMT machine
    if jobs > 1:
        def key(path):   # not resolve(): a prepared source may be a link, and release_campaigns joins the unresolved root
            return os.path.normcase(os.path.abspath(path))

        results = {key(source): value for source, value in
                   parallel_import(Path(args.source), stage, jobs, args.release_zip_dir / "import-logs").items()}
        serial = ic.import_campaign
        ic.import_campaign = lambda source, deploy: results.pop(key(source), None) or serial(source, deploy)
    ic.release_campaigns(Path(args.source), stage, args.release_zip_dir, paks)
    return 0


if __name__ == "__main__":
    sys.exit(main())
