#!/usr/bin/env python3
"""coverage_ledger - whole-repo coverage ledger keyed by file BLOB, and a shard feeder that queues only what the ledger says is uncovered.

Owner 12-17: "have the whole repo covered". Design: A:/Games/mc2-ops/reviews/fable/llm-runners-1217.md sections 5 and 6.1.

  py -3 tools/ops/coverage_ledger.py seed                                  one row per path in reviews/full/{c,t,x,d}-NNN.txt (pass defect-notools)
  py -3 tools/ops/coverage_ledger.py status [--pass P]                     per top-level dir: files, covered, stale, never
  py -3 tools/ops/coverage_ledger.py feed --pass P --max N [--dry]         queue shards of uncovered files (3-cov-<pass>-<NNNN>.md)
  py -3 tools/ops/coverage_ledger.py collect                               turn finished 3-cov-* outputs into ledger rows

Ledger A:/Games/mc2-ops/coverage/ledger.csv: path,blob,pass,date,model,job,result. A file is covered for a pass ONLY when a row carries its
CURRENT origin/main blob sha (an edit on main makes it stale on the next status, no manual step). result EMPTY and `part k/n` rows are not
coverage. Topic passes (lp64 thread err save shader-ub): a file with no regex match gets result n/a instead of a job.
Reuse choice: the context pack, BULK_PROMPT and the topic regexes are imported BY PATH from A:/Games/mc2-ops/openrouterfree_sweeps.py
(ops repo untouched); only the continuous shard packer lives here because the ops one is bound to the reviews/full manifests.
Source is `git show`/`cat-file` of origin/main blobs only; reviews/ember/tainted/ and anything outside the repo is never shard input.
"""
from __future__ import annotations

import argparse
import collections
import csv
import datetime
import importlib.util
import os
import re
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
OPS = Path(os.environ.get("MC2_OPS", "A:/Games/mc2-ops"))  # drive-path: ok
REPO = os.environ.get("MC2_COVERAGE_REPO", "A:/Games/mc2-maintools")  # drive-path: ok
REF = "origin/main"
COVDIR = OPS / "coverage"
LEDGER = COVDIR / "ledger.csv"
SHARDS = COVDIR / "shards"            # sidecar per queued shard: path<TAB>blob<TAB>k/n (the ember output carries no file list)
FULLDIR = OPS / "reviews" / "full"
OUT = OPS / "reviews" / "ember"
QUEUE = Path("D:/mc2-tmp/ember/queue")  # drive-path: ok
SEED_BEFORE = "2026-12-10T12:00:00-06:00"
SEED_DATE = "2026-12-10"
FIELDS = ["path", "blob", "pass", "date", "model", "job", "result"]
SHARD_BYTES = 60_000
DEFAULT_PASS = "defect-notools"
CPP_EXTS = {".cpp", ".h", ".hpp", ".c", ".cc", ".inl"}
CODE_EXTS = CPP_EXTS | {".slang", ".glsl", ".vert", ".frag", ".comp", ".hlsl", ".py", ".sh", ".cmake", ".md", ".txt", ".json", ".yaml", ".yml", ".bat", ".ps1"}
TAINTED = "reviews/ember/tainted"
TOPICS = {   # pass -> (regex attribute on the sweeps module or None for "any .slang", extensions, focus text)
    "lp64": ("LP64_RE", CPP_EXTS, "LP64-PORTABILITY only (32/64-bit width, long/DWORD/size_t, printf width, sizeof)."),
    "thread": ("THREAD_RE", CPP_EXTS, "RACE only (threads, mutexes, atomics, volatile, shared statics)."),
    "err": ("ERR_RE", CPP_EXTS, "ERROR-UNHANDLED and CRASH-NULL-OOB only (unchecked IO/alloc/Vulkan results, null returns)."),
    "save": ("SAVE_RE", CPP_EXTS, "save/load integrity only (File/FitIniFile/packet read-write, torn writes, version and size mismatch)."),
    "shader-ub": (None, {".slang"}, "SHADER-UB only (undefined behaviour, divergence, layout and binding mismatches in Slang shaders)."),
}
PASSES = [DEFAULT_PASS, *TOPICS]
_sweeps = None


def _cc_kw() -> dict:
    try:
        for d in [HERE, *HERE.parents]:
            if (d / "scripts" / "console_child.py").is_file():
                sys.path.insert(0, str(d / "scripts"))
                break
        import console_child
        return console_child.child_kwargs(redirected=True)
    except Exception:
        return {"creationflags": 0x08000000} if os.name == "nt" else {}


def git(*args: str, input: bytes | None = None) -> bytes:
    r = subprocess.run(["git", "-C", REPO, *args], input=input, capture_output=True, **_cc_kw())  # background-launch: allow windowless via _cc_kw (console_child.child_kwargs); git plumbing, never the game
    if r.returncode != 0:
        raise RuntimeError(f"git {' '.join(args)} failed: {r.stderr.decode('utf-8', 'replace')[:300]}")
    return r.stdout


def sweeps():
    """The ops module, imported by path; its REPO is pointed at ours so context_pack reads the same tree."""
    global _sweeps
    if _sweeps is None:
        spec = importlib.util.spec_from_file_location("openrouterfree_sweeps", OPS / "openrouterfree_sweeps.py")
        m = importlib.util.module_from_spec(spec)
        sys.modules.setdefault("openrouterfree_sweeps", m)
        spec.loader.exec_module(m)
        _sweeps = m
    _sweeps.REPO = REPO
    _sweeps._hdr_cache.clear()
    return _sweeps


def ls_tree(ref: str) -> dict[str, tuple[str, int]]:
    """{path: (blob, size)} from ONE ls-tree call."""
    out: dict[str, tuple[str, int]] = {}
    for rec in git("ls-tree", "-r", "-l", "-z", ref).split(b"\0"):
        if not rec:
            continue
        meta, path = rec.decode("utf-8", "replace").split("\t", 1)
        parts = meta.split()
        if parts[1] == "blob":
            out[path] = (parts[2], int(parts[3]))
    return out


def universe(tree: dict) -> dict[str, tuple[str, int]]:
    ex = sweeps().EXCLUDE
    return {p: v for p, v in tree.items() if Path(p).suffix.lower() in CODE_EXTS and not ex.search(p) and not p.startswith(TAINTED)}


def top_dir(path: str) -> str:
    parts = path.split("/")
    if len(parts) == 1:
        return "(root)"
    return "/".join(parts[:2]) if parts[0] == "GameOS" and len(parts) > 2 else parts[0]


# ---- ledger -----------------------------------------------------------------------------------------------------------------------------
def read_ledger() -> list[dict]:
    if not LEDGER.is_file():
        return []
    with open(LEDGER, newline="", encoding="utf-8") as fh:
        return list(csv.DictReader(fh))


def add_rows(rows: list[dict]) -> None:
    if not rows:
        return
    COVDIR.mkdir(parents=True, exist_ok=True)
    new = not LEDGER.is_file()
    with open(LEDGER, "a", newline="", encoding="utf-8") as fh:
        w = csv.DictWriter(fh, FIELDS)
        if new:
            w.writeheader()
        w.writerows(rows)


def counts_as_coverage(row: dict) -> bool:
    res = row.get("result", "")
    return res != "EMPTY" and not res.startswith("part ")


def covered_index(rows: list[dict], pas: str):
    """(covered {(path, blob)}, seen_paths {path}) for one pass."""
    cov, seen = set(), set()
    for r in rows:
        if r["pass"] != pas:
            continue
        if r["result"] != "EMPTY":
            seen.add(r["path"])
        if counts_as_coverage(r):
            cov.add((r["path"], r["blob"]))
    return cov, seen


# ---- seed ---------------------------------------------------------------------------------------------------------------------------
def seed() -> int:
    commit = git("rev-list", "-1", f"--before={SEED_BEFORE}", REF).decode().strip()
    old = {p: v[0] for p, v in ls_tree(commit).items()}
    have = {(r["path"], r["blob"], r["pass"]) for r in read_ledger()}
    rows, missing = [], 0
    for letter in "ctxd":
        for mf in sorted(FULLDIR.glob(f"{letter}-[0-9]*.txt")):
            for line in mf.read_text(encoding="utf-8").splitlines():
                path = line.split("\t", 1)[0]
                if not path:
                    continue
                blob = old.get(path)
                if blob is None:
                    missing += 1
                    continue
                if (path, blob, DEFAULT_PASS) in have:
                    continue
                have.add((path, blob, DEFAULT_PASS))
                rows.append(dict(path=path, blob=blob, **{"pass": DEFAULT_PASS}, date=SEED_DATE,
                                 model="haiku" if letter == "c" else "ember", job=f"seed-{mf.stem}", result="seeded"))
    add_rows(rows)
    print(f"seed: commit {commit[:10]}, {len(rows)} rows added, {missing} manifest paths absent at that commit (left as never)")
    return len(rows)


# ---- status -----------------------------------------------------------------------------------------------------------------------
def classify(uni: dict, rows: list[dict], pas: str) -> dict[str, str]:
    """{path: covered|stale|never}"""
    cov, seen = covered_index(rows, pas)
    out = {}
    for p, (blob, _s) in uni.items():
        if not pass_applies(p, pas):
            continue
        out[p] = "covered" if (p, blob) in cov else ("stale" if p in seen else "never")
    return out


def pass_applies(path: str, pas: str) -> bool:
    return pas == DEFAULT_PASS or Path(path).suffix.lower() in TOPICS[pas][1]


def status(pas: str) -> dict[str, collections.Counter]:
    uni = universe(ls_tree(REF))
    cls = classify(uni, read_ledger(), pas)
    per: dict[str, collections.Counter] = collections.defaultdict(collections.Counter)
    for p, c in cls.items():
        per[top_dir(p)][c] += 1
    tot = collections.Counter()
    print(f"coverage status pass={pas} ref={git('rev-parse', '--short=10', REF).decode().strip()}")
    print(f"{'dir':<28}{'files':>7}{'covered':>9}{'stale':>7}{'never':>7}")
    for d in sorted(per):
        c = per[d]
        print(f"{d:<28}{sum(c.values()):>7}{c['covered']:>9}{c['stale']:>7}{c['never']:>7}")
        tot.update(c)
    print(f"{'TOTAL':<28}{sum(tot.values()):>7}{tot['covered']:>9}{tot['stale']:>7}{tot['never']:>7}")
    print(f"USAGE.txt line (not wired; follow-up: usage_watch hook): coverage {pas} covered={tot['covered']} stale={tot['stale']} never={tot['never']} of {sum(tot.values())}")
    return per


# ---- feed ---------------------------------------------------------------------------------------------------------------------------
def blobs(shas: list[str]) -> dict[str, bytes]:
    """One cat-file --batch call for every blob."""
    if not shas:
        return {}
    out, data, pos = {}, git("cat-file", "--batch", input=("\n".join(shas) + "\n").encode()), 0
    while pos < len(data):
        nl = data.index(b"\n", pos)
        sha, _t, size = data[pos:nl].decode().split()
        out[sha] = data[nl + 1:nl + 1 + int(size)]
        pos = nl + 1 + int(size) + 1
    return out


def pending_entries() -> set[tuple[str, str]]:
    """(path, blob) in queued or running 3-cov shards that are not collected yet."""
    done = {r["job"] for r in read_ledger()}
    pend = set()
    for sc in SHARDS.glob("3-cov-*.txt") if SHARDS.is_dir() else []:
        if sc.stem in done or not any((d / f"{sc.stem}.md").is_file() for d in (QUEUE, QUEUE.parent / "running")):
            continue
        for line in sc.read_text(encoding="utf-8").splitlines()[1:]:
            p, b, _k = line.split("\t")
            pend.add((p, b))
    return pend


def order(cands: list[str], cls: dict[str, str]) -> list[str]:
    gap = collections.Counter(top_dir(p) for p in cands)
    key = lambda p: (cls[p] != "never", -gap[top_dir(p)], top_dir(p), p)   # never first, then stale, biggest dir gap first
    seq = sorted(cands, key=key)
    pos = {p: i for i, p in enumerate(seq)}
    res, placed = [], set()
    for p in seq:
        if p in placed:
            continue
        res.append(p); placed.add(p)
        stem = p.rsplit(".", 1)[0]
        if p.lower().endswith((".cpp", ".cc", ".c")):
            for ext in (".h", ".hpp"):
                h = stem + ext
                if h in pos and h not in placed:
                    res.append(h); placed.add(h)
    return res




def chunks_of(text: str) -> list[tuple[int, int, str, int]]:
    """Split one file into numbered chunks of <= SHARD_BYTES: (first, last, text, bytes).
    A line over 400 chars is kept whole as `N|` plus `N+k|` continuation rows, so no source text is dropped and every part is a tracked chunk."""
    items = []
    for n, line in enumerate(text.splitlines(), 1):
        segs = [line[o:o + 400] for o in range(0, len(line), 400)] or [""]
        items += [(n, f"{n}|{segs[0]}")] + [(n, f"{n}+{k}|{seg}") for k, seg in enumerate(segs[1:], 1)]
    out, i = [], 0
    while i < len(items):
        rows, size, j = [], 0, i
        while j < len(items):
            row = items[j][1]
            if rows and size + len(row) + 1 > SHARD_BYTES:
                break
            rows.append(row); size += len(row) + 1; j += 1
        out.append((items[i][0], items[j - 1][0], "\n".join(rows), size)); i = j
    return out


def pack(entries: list[tuple[str, str]], content: dict[str, bytes]) -> list[list[tuple]]:
    """Greedy continuous packer: shards of (path, blob, first, last, text, k, n) parts, <= SHARD_BYTES each."""
    shards, cur, used = [], [], 0
    for path, blob in entries:
        ch = chunks_of(content[blob].decode("utf-8", "replace"))
        for k, (a, b, text, size) in enumerate(ch, 1):
            if cur and used + size > SHARD_BYTES:
                shards.append(cur); cur, used = [], 0
            cur.append((path, blob, a, b, text, k, len(ch))); used += size
    if cur:
        shards.append(cur)
    return shards


def render(ref: str, pas: str, num: int, parts: list[tuple]) -> str:
    m = sweeps()
    shard = f"{pas}-{num:04d}"
    ctx_parts = [(p, a, b, t) for p, _bl, a, b, t, _k, _n in parts]
    files = ", ".join(f"{p}:{a}-{b}" for p, a, b, _t in ctx_parts)
    body = "\n\n".join(f"===== FILE {p} (lines {a}-{b}) =====\n{t}" for p, a, b, t in ctx_parts)
    prompt = m.BULK_PROMPT.replace("C++20", "C++23").format(ref=ref[:9], shard=shard, files=files, body=body, ctx=m.context_pack(ref, ctx_parts))
    if pas in TOPICS:
        prompt = prompt.replace("FILES IN THIS SHARD:", f"FOCUS (this pass): {TOPICS[pas][2]} Ignore every other class.\n\nFILES IN THIS SHARD:", 1)
    head = "<!-- cov: " + " ".join(f"{p}@{bl}" + (f"#{k}/{n}" if n > 1 else "") for p, bl, _a, _b, _t, k, n in parts) + " -->\n"
    return head + prompt


def next_num(pas: str) -> int:
    nums = [0]
    for d in (QUEUE, QUEUE.parent / "running", QUEUE.parent / "done", OUT, SHARDS):
        for f in d.glob(f"3-cov-{pas}-*") if d.is_dir() else []:
            m = re.match(rf"3-cov-{re.escape(pas)}-(\d+)", f.name)
            if m:
                nums.append(int(m.group(1)))
    return max(nums) + 1


def topic_match(pas: str, blob_text: str) -> bool:
    attr = TOPICS[pas][0]
    return True if attr is None else bool(getattr(sweeps(), attr).search(blob_text))


def feed(pas: str, max_shards: int, dry: bool) -> int:
    collect()
    uni = universe(ls_tree(REF))
    cls = classify(uni, read_ledger(), pas)
    pend = pending_entries()
    cands = [p for p, c in cls.items() if c != "covered" and (p, uni[p][0]) not in pend]
    na_rows = []
    if pas in TOPICS:
        data = blobs(sorted({uni[p][0] for p in cands}))
        keep = []
        for p in cands:
            if topic_match(pas, data[uni[p][0]].decode("utf-8", "replace")):
                keep.append(p)
            else:
                na_rows.append(dict(path=p, blob=uni[p][0], **{"pass": pas}, date=today(), model="-", job="feed", result="n/a"))
        cands = keep
    seq = order(cands, cls)
    content = blobs(sorted({uni[p][0] for p in seq}))
    shards = pack([(p, uni[p][0]) for p in seq], content)[:max_shards] if seq else []
    ref = git("rev-parse", REF).decode().strip()
    num, total = next_num(pas), 0
    if not dry:
        add_rows(na_rows)
        QUEUE.mkdir(parents=True, exist_ok=True); SHARDS.mkdir(parents=True, exist_ok=True)
    for parts in shards:
        text = render(ref, pas, num, parts)
        total += len(text.encode("utf-8"))
        if not dry:
            stem = f"3-cov-{pas}-{num:04d}"
            (SHARDS / f"{stem}.txt").write_text(f"#pass={pas}\n" + "\n".join(f"{p}\t{bl}\t{k}/{n}" for p, bl, _a, _b, _t, k, n in parts) + "\n", encoding="utf-8")
            (QUEUE / f"{stem}.md").write_text(text, encoding="utf-8")
        num += 1
    print(f"feed pass={pas} ref={ref[:10]}: {len(cands)} files to cover, {len(na_rows)} n/a, {len(shards)} shards, {total} bytes"
          + (" (dry run, nothing written)" if dry else f", queued in {QUEUE}"))
    return len(shards)


def today() -> str:
    return datetime.date.today().isoformat()


# ---- collect ------------------------------------------------------------------------------------------------------------------------
def parse_result(text: str) -> str:
    t = text.strip()
    if not t:
        return "EMPTY"
    m = re.search(r"^BULK [^:\n]*: DEFECT=(\d+) QUESTION=(\d+)", t, re.M)
    if m:
        return f"DEFECT={m[1]} QUESTION={m[2]}"
    tags = re.findall(r"TAG:\s*(DEFECT|QUESTION)", t, re.I)
    if tags:
        up = [x.upper() for x in tags]
        return f"DEFECT={up.count('DEFECT')} QUESTION={up.count('QUESTION')}"
    return "EMPTY"


def collect() -> int:
    rows = read_ledger()
    done = {r["job"] for r in rows}
    new = []
    for sc in sorted(SHARDS.glob("3-cov-*.txt")) if SHARDS.is_dir() else []:
        out = OUT / f"{sc.stem}.md"
        if sc.stem in done or not out.is_file():
            continue
        lines = sc.read_text(encoding="utf-8").splitlines()
        pas = lines[0].split("=", 1)[1]
        res = parse_result(out.read_text(encoding="utf-8", errors="replace"))
        for line in lines[1:]:
            p, b, kn = line.split("\t")
            k, n = (int(x) for x in kn.split("/"))
            new.append(dict(path=p, blob=b, **{"pass": pas}, date=today(), model="ember", job=sc.stem,
                            result=res if (n == 1 or res == "EMPTY") else f"part {k}/{n} {res}"))
    # a split file is covered once every part 1..n has a non-EMPTY part row
    allrows = rows + new
    parts = collections.defaultdict(set)
    for r in allrows:
        m = re.match(r"part (\d+)/(\d+) ", r["result"])
        if m:
            parts[(r["path"], r["blob"], r["pass"], int(m[2]))].add(int(m[1]))
    final = {(r["path"], r["blob"], r["pass"]) for r in allrows if r["job"] == "parts-complete"}
    for (p, b, pas, n), ks in parts.items():
        if ks == set(range(1, n + 1)) and (p, b, pas) not in final:
            new.append(dict(path=p, blob=b, **{"pass": pas}, date=today(), model="ember", job="parts-complete", result=f"all {n} parts"))
    add_rows(new)
    if new:
        print(f"collect: {len(new)} ledger rows added")
    return len(new)


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    sub.add_parser("seed")
    sub.add_parser("collect")
    st = sub.add_parser("status"); st.add_argument("--pass", dest="pas", default=DEFAULT_PASS, choices=PASSES)
    fd = sub.add_parser("feed"); fd.add_argument("--pass", dest="pas", default=DEFAULT_PASS, choices=PASSES)
    fd.add_argument("--max", type=int, required=True); fd.add_argument("--dry", action="store_true")
    a = ap.parse_args(argv)
    if a.cmd == "seed":
        seed()
    elif a.cmd == "collect":
        collect()
    elif a.cmd == "status":
        status(a.pas)
    else:
        feed(a.pas, a.max, a.dry)
    return 0


if __name__ == "__main__":
    sys.exit(main())
