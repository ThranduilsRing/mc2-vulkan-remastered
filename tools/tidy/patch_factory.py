#!/usr/bin/env python3
"""patch_factory - C++23 patch factory pilot: ratchet worklist -> one-file diff jobs for the free model queue -> automatic accept/reject -> one batch branch.

WHAT: a script, not a person, decides which model-drafted diffs are kept. Pilot idioms: LG08 (.first/.second -> structured bindings) and LG09 (C-style cast).
  patch_factory.py worklist [--idiom LG08 --idiom LG09]       files with sites (ratchet) minus patch_never_touch.txt; .cpp only (a header has no object of its own)
  patch_factory.py jobs --max N [--dry] [--prio P]            one queue file per (file, idiom): <ember root>/queue/<P>-cxx-<idiom>-<path_>.md
  patch_factory.py collect [--branch B] [--max-files 20]      judge every finished answer; accepted patches become one commit per file on B,
                                                              on top of what B holds; a file that B has changed already is held back
Nobody works in the tree while collect runs: it refuses a changed or staged file and a second run, and it never writes over a file that
differs from what it wrote last. It does not promise that a file saved by hand during a run is noticed in every case.
A patch is REJECTed with the step name and never repaired. Steps: a blob current (else STALE), b git apply --check, c only listed site lines change (<= 150),
d rebuild the file's object, e canonical object digest equal to the unpatched object, f ratchet count of the idiom drops and no other idiom rises."""
from __future__ import annotations

import argparse
import csv
import json
import os
import re
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools", "cxx17_ratchet"))
sys.path.insert(0, HERE)
import cxx17_ratchet as ratchet  # noqa: E402
import console_child  # noqa: E402  (scripts/ is on the path through the ratchet)
import tidy_lock  # noqa: E402
from smoke_lib.paths import EMBER_ROOT  # noqa: E402

PILOT_DIRS = ("code/", "mclib/", "GameOS/gameos/")
NEVER_TOUCH = os.path.join(HERE, "patch_never_touch.txt")
OPS = os.environ.get("MC2_OPS_DIR", "A:/Games/mc2-ops")  # drive-path: ok the ops dir default, env first
QUEUE = os.environ.get("MC2_EMBER_QUEUE", EMBER_ROOT + "/queue")
ANSWERS = OPS + "/reviews/ember"
CSV_PATH = OPS + "/coverage/cxx-factory.csv"
CSV_COLS = ("path", "idiom", "job", "model", "verdict", "step", "sites_before", "sites_after")
MODEL = "z-ai/glm-5.3:free"
MAX_BYTES = 60 * 1024
MAX_CHANGED = 150
RULES = {
    "LG08": "Replace `.first` / `.second` pair access with a structured binding (`auto& [k, v] = ...` / `for (auto& [k, v] : m)`), keeping const-ness and reference-ness "
            "of the original so the generated code is identical.\nOnly where one statement introduces the pair; if the binding would need other lines edited, SKIP it.",
    "LG09": "Replace the C-style or functional cast with the narrowest named cast that does the same conversion (static_cast, reinterpret_cast, const_cast, std::bit_cast).\n"
            "The converted value must be bit-for-bit what the old cast produced; if you are not sure which named cast is equivalent, SKIP it.",
}


# ---------------------------------------------------------------- git helpers
def git(args, cwd=ROOT, inp=None, check=True, env=None):
    r = console_child.run_console(subprocess.run, ["git"] + list(args), cwd=cwd, input=inp, capture_output=True, env=env)
    if check and r.returncode:
        raise RuntimeError("git %s: %s" % (" ".join(args), r.stderr.decode("utf-8", "replace").strip()))
    return r


def head_blob(path, wt=ROOT):
    return git(["rev-parse", "HEAD:" + path], wt, check=False).stdout.decode().strip()


# ---------------------------------------------------------------- worklist
def load_never_touch(path=NEVER_TOUCH):
    """Lines are files or `dir/` prefixes; `#` starts a comment. A list that is missing or cannot be read raises: os.path.exists says False for
    both, and without the list every protected file would be offered for a rewrite."""
    out = []
    with open(path, encoding="utf-8") as fh:
        for ln in fh:
            ln = ln.split("#", 1)[0].strip()
            if ln:
                out.append(ln)
    return out


def never_touched(rel, rules):
    return any(rel == r or (r.endswith("/") and rel.startswith(r)) for r in rules)


def worklist(idioms, res=None, rules=None):
    """[(path, idiom, [lines])] sorted by path then idiom. A .cpp file only: a header is compiled through its includers, so there is no single object to digest."""
    res = ratchet.scan_repo(ratchet.DEFAULT_DIRS, 0, "head") if res is None else res
    rules = load_never_touch() if rules is None else rules
    out = []
    for rel, hits in sorted(res.items()):
        if not rel.startswith(PILOT_DIRS) or not rel.endswith((".cpp", ".cc", ".cxx")) or never_touched(rel, rules):
            continue
        for i in idioms:
            if hits.get(i):
                out.append((rel, i, list(hits[i])))
    return out


# ---------------------------------------------------------------- jobs
def job_name(idiom, path):
    return "cxx-%s-%s" % (idiom, path.replace("/", "_"))


def build_prompt(path, idiom, lines, text):
    numbered = "".join("%d|%s\n" % (n, ln) for n, ln in enumerate(text.split("\n")[:-1] if text.endswith("\n") else text.split("\n"), 1))
    sites = "\n".join("%d|%s" % (n, text.split("\n")[n - 1]) for n in lines)
    return ("Rewrite legacy %s sites in ONE C++23 file (%s).\n\nRULE:\n%s\n\nSITE LINES (change only these):\n%s\n\n"
            "FILE (each line is prefixed `N|`; the prefix is not part of the file):\n%s\n"
            "Answer with ONE unified diff against the file as shown (no `N|` prefixes in the diff) and nothing else; change only the listed lines; no other edits, "
            "no comments, no reformatting; if a site is unsafe leave it and say SKIP <line> <reason> after the diff.\n"
            % (idiom, path, RULES[idiom], sites, numbered))


def make_jobs(items, max_n, wt=ROOT, prio=3, dry=False):
    """Queue files for the first max_n (file, idiom) items; returns the job records. Files over 60 KB are skipped."""
    jobs = []
    for path, idiom, lines in items:
        if len(jobs) >= max_n:
            break
        full = os.path.join(wt, path)
        raw = open(full, "rb").read()
        if len(raw) > MAX_BYTES:
            print("skip (over 60 KB): %s" % path)
            continue
        blob = head_blob(path, wt)
        name = job_name(idiom, path)
        rec = {"name": name, "path": path, "idiom": idiom, "lines": lines, "blob": blob, "base": git(["rev-parse", "HEAD"], wt).stdout.decode().strip()}
        body = "<!--factory %s@%s idiom=%s base=%s-->\n" % (path, blob, idiom, rec["base"]) + build_prompt(path, idiom, lines, raw.decode("latin-1"))
        rec["file"] = "%s/%d-%s.md" % (QUEUE, prio, name)
        if not dry:
            os.makedirs(QUEUE, exist_ok=True)
            open(rec["file"], "w", encoding="latin-1", newline="\n").write(body)
        jobs.append(rec)
    return jobs


def jobs_file():
    return os.path.join(os.path.dirname(CSV_PATH), "cxx-factory-jobs.json")   # kept with the CSV: the answers can arrive after the lane ends


# ---------------------------------------------------------------- answer parsing and the steps
def parse_answer(text):
    """(diff text or '', {line: reason}) from a model answer: the first fenced diff block, else a bare diff; SKIP lines anywhere."""
    skips = {int(m.group(1)): m.group(2).strip() for m in re.finditer(r"^\s*SKIP\s+(\d+)\s*(.*)$", text, re.M)}
    m = re.search(r"```(?:diff|patch)?[^\n]*\n(.*?)```", text, re.S)
    body = m.group(1) if m else text
    k = re.search(r"^(?:diff --git|--- )", body, re.M)
    if not k:
        return "", skips
    diff = body[k.start():]
    diff = "\n".join(ln for ln in diff.split("\n") if not re.match(r"\s*SKIP\s+\d+", ln)).rstrip("\n") + "\n"
    return diff, skips


def changed_old_lines(diff):
    """[(old_line_numbers of removed lines, added count)] per contiguous change run, from a unified diff."""
    runs, old, rem, add, in_h = [], 0, [], 0, False
    for ln in diff.split("\n"):
        h = re.match(r"@@ -(\d+)(?:,\d+)? \+\d+(?:,\d+)? @@", ln)
        if h:
            if rem or add:
                runs.append((rem, add))
            rem, add, old, in_h = [], 0, int(h.group(1)), True
            continue
        if not in_h:
            continue
        if ln.startswith("-"):
            rem.append(old)
            old += 1
        elif ln.startswith("+"):
            add += 1
        else:
            if rem or add:
                runs.append((rem, add))
            rem, add = [], 0
            if not ln.startswith("\\"):
                old += 1
    if rem or add:
        runs.append((rem, add))
    return runs


def check_changed(diff, sites, limit=MAX_CHANGED):
    """Step (c): None when every removed line is a listed site line, every change run removes something and at most `limit` lines change; else the reason."""
    runs = changed_old_lines(diff)
    if not runs:
        return "no changed lines"
    total = 0
    for rem, add in runs:
        total += len(rem) + add
        if not rem:
            return "pure addition"
        bad = [n for n in rem if n not in set(sites)]
        if bad:
            return "changes unlisted line %d" % bad[0]
    return "over %d changed lines" % limit if total > limit else None


def patch_text(wt, path, diff, check_only=False):
    """git apply the diff to <wt>/<path>; returns (ok, message). CRLF files apply with whitespace-insensitive context."""
    with tempfile.NamedTemporaryFile("w", suffix=".diff", delete=False, encoding="latin-1", newline="\n") as fh:
        fh.write(diff)
    try:
        for extra in ([], ["--ignore-whitespace"]):
            r = git(["apply"] + (["--check"] if check_only else []) + extra + ["--include=" + path, fh.name], wt, check=False)
            if r.returncode == 0:
                return True, ""
        return False, r.stderr.decode("utf-8", "replace").strip().split("\n")[0]
    finally:
        os.unlink(fh.name)


def patched_bytes(path, diff, old):
    """git apply the diff to a copy of `old` in a scratch repository. -> (ok, message, new bytes). The live file is neither read nor
    written here, so a save made meanwhile cannot become part of the patch."""
    with tempfile.TemporaryDirectory(prefix="pfapply") as tmp:
        git(["init", "-q"], tmp)
        git(["config", "core.autocrlf", "false"], tmp)
        full = os.path.join(tmp, path)
        os.makedirs(os.path.dirname(full), exist_ok=True)
        with open(full, "wb") as fh:
            fh.write(old)
        ok, msg = patch_text(tmp, path, diff)
        with open(full, "rb") as fh:
            return ok, msg, fh.read()


def write_whole(full, data):
    """Write through a sibling temp file and os.replace: a stop mid-write leaves the old bytes or the new ones, never a cut file."""
    fd, tmp = tempfile.mkstemp(dir=os.path.dirname(full), prefix=".pf-")
    try:
        with os.fdopen(fd, "wb") as fh:
            fh.write(data)
        os.replace(tmp, full)
    except BaseException:
        if os.path.exists(tmp):
            os.unlink(tmp)
        raise


def edited_meanwhile(path):
    return SystemExit("patch_factory: %s was edited by somebody during the build; left as it is" % path)


def counts(text, path):
    return {k: len(v) for k, v in ratchet.scan_text(text, path).items()}


def evaluate(job, answer, wt, digest_fn):
    """Judge one answer. digest_fn(wt, path) -> object digest of the file as it is in the tree now (it builds). The tree is restored on every exit.
    Returns dict(verdict, step, sites_before, sites_after, skips)."""
    path, idiom = job["path"], job["idiom"]
    full = os.path.join(wt, path)
    res = {"verdict": "REJECT", "step": "", "sites_before": len(job["lines"]), "sites_after": len(job["lines"]), "skips": {}}
    diff, res["skips"] = parse_answer(answer)
    if not diff:
        res["step"] = "b-no-diff" if not res["skips"] else "b-all-skipped"
        return res
    if head_blob(path, wt) != job["blob"]:
        res["verdict"], res["step"] = "STALE", "a"
        return res
    old = open(full, "rb").read()    # read once: the checks, the patch and the base build all judge these bytes
    if git(["hash-object", "--stdin"], wt, inp=old, check=False).stdout.decode().strip() != job["blob"]:
        res["verdict"], res["step"] = "STALE", "a: uncommitted changes"   # they would go into the batch commit under a false claim
        if git(["config", "--get", "core.autocrlf"], wt, check=False).stdout.decode().strip() == "true":
            res["step"] = "a: core.autocrlf=true: the file's bytes are not its blob (the batch commits the bytes as they are)"
        return res
    ok, msg, new = patched_bytes(path, diff, old)
    if not ok:
        res["step"] = "b: " + msg
        return res
    why = check_changed(diff, job["lines"])
    if why:
        res["step"] = "c: " + why
        return res
    ours = [old]                     # what this run has put into the file; the builds take minutes, so somebody may edit it meanwhile
    try:
        base_digest = digest_fn(wt, path)
        if open(full, "rb").read() != old:
            raise edited_meanwhile(path)   # the build may have compiled other bytes, so the digest proves nothing
        if base_digest is None:
            res["step"] = "d: base object did not build"
            return res
        ours.append(new)             # recorded before the write, so a stop during it still finds the file ours and puts `old` back
        write_whole(full, new)
        new_digest = digest_fn(wt, path)
        if open(full, "rb").read() != new:   # even the old bytes
            raise edited_meanwhile(path)
        if new_digest is None:
            res["step"] = "d: patched object did not build"
            return res
        if new_digest != base_digest:
            res["step"] = "e: object digest differs"
            return res
        before, after = counts(old.decode("latin-1"), path), counts(new.decode("latin-1"), path)
        res["sites_before"], res["sites_after"] = before.get(idiom, 0), after.get(idiom, 0)
        if res["sites_after"] >= res["sites_before"]:
            res["step"] = "f: %s count %d -> %d" % (idiom, res["sites_before"], res["sites_after"])
            return res
        rose = [k for k in after if k != idiom and after[k] > before.get(k, 0)]
        if rose:
            res["step"] = "f: %s rises" % rose[0]
            return res
        res["verdict"], res["step"], res["new"] = "ACCEPT", "", new
        return res
    finally:
        now = open(full, "rb").read()
        if now not in ours:
            raise edited_meanwhile(path)
        if now != old:
            write_whole(full, old)


# ---------------------------------------------------------------- real digest (build the file's object)
def object_for(wt, path):
    tree = os.path.join(wt, "build64-ninja")
    want = path.replace("/", "\\").lower()
    for e in json.load(open(os.path.join(tree, "compile_commands.json"))):
        if e["file"].replace("/", "\\").lower().endswith(want) and e.get("output"):
            return e["output"]
    return None


def build_digest(wt, path):
    import canonical_obj
    obj = object_for(wt, path)
    if not obj:
        return None
    cmd = [sys.executable, OPS + "/idle_run.py", "--", sys.executable, "scripts/ninja_build.py", obj, "-j2"]
    r = console_child.run_console(subprocess.run, cmd, cwd=wt, capture_output=True)  # background-launch: allow ninja object build through idle_run.py, never the game
    if r.returncode:
        return None
    return canonical_obj.canonical_digest(os.path.join(wt, "build64-ninja", obj))["code_sha256"]


# ---------------------------------------------------------------- batch branch
def branch_tip(branch, wt=ROOT):
    """The commit a batch goes on top of: the branch when it exists (it must hold HEAD), else None.
    Stops with one line when new commits on the branch would lose something."""
    r = git(["rev-parse", "--verify", "-q", "refs/heads/" + branch], wt, check=False)
    if r.returncode:
        return None
    tip = r.stdout.decode().strip()
    if git(["merge-base", "--is-ancestor", "HEAD", tip], wt, check=False).returncode:
        raise SystemExit("patch_factory: branch %s exists and does not hold HEAD; use another --branch" % branch)
    if "branch refs/heads/" + branch in git(["worktree", "list", "--porcelain"], wt).stdout.decode("utf-8", "replace").splitlines():
        # the ref would move under that worktree's files: its next commit would take the batch back
        raise SystemExit("patch_factory: branch %s is checked out in a worktree; use another --branch" % branch)
    return tip


def blob_at(commit, path, wt=ROOT):
    return git(["rev-parse", "--verify", "-q", "%s:%s" % (commit, path)], wt, check=False).stdout.decode().strip()


def commit_files(accepted, branch, wt=ROOT):
    """One commit per accepted file, on top of the branch when it exists, else on HEAD. Written with plumbing so the worktree and the lane
    branch stay untouched. Returns the branch sha. Each `new` is the whole file as judged against HEAD, so a file that the branch (or an
    earlier commit of this batch) has changed already is refused: writing it would take the earlier change back."""
    old = branch_tip(branch, wt)
    parent = old or git(["rev-parse", "HEAD"], wt).stdout.decode().strip()
    with tempfile.TemporaryDirectory(prefix="pfidx") as tmp:
        env = dict(os.environ, GIT_INDEX_FILE=os.path.join(tmp, "index"))
        for job, new in accepted:
            if blob_at(parent, job["path"], wt) != job["blob"]:
                raise SystemExit("patch_factory: %s has another change on branch %s; nothing committed" % (job["path"], branch))
            git(["read-tree", parent], wt, env=env)
            blob = git(["hash-object", "-w", "--stdin"], wt, inp=new).stdout.decode().strip()
            mode = git(["ls-tree", parent, job["path"]], wt).stdout.decode().split()[0]
            git(["update-index", "--cacheinfo", "%s,%s,%s" % (mode, blob, job["path"])], wt, env=env)
            tree = git(["write-tree"], wt, env=env).stdout.decode().strip()
            msg = "tidy(%s): %s via patch factory (object digest unchanged)\n\nCo-Authored-By: Claude Sonnet 5.5 <noreply@anthropic.com>\n" % (job["idiom"], job["path"])
            parent = git(["commit-tree", tree, "-p", parent, "-m", msg], wt).stdout.decode().strip()
    if accepted:
        # with the expected old value: when another process has moved or made the branch meanwhile, git refuses and its commits stay
        git(["update-ref", "refs/heads/" + branch, parent, old or "0" * 40], wt)
    return parent


def append_csv(rows, path=CSV_PATH):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    new = not os.path.exists(path)
    with open(path, "a", newline="", encoding="utf-8") as fh:
        w = csv.writer(fh)
        if new:
            w.writerow(CSV_COLS)
        w.writerows(rows)


def collect(jobs, branch, wt=ROOT, digest_fn=build_digest, answers=ANSWERS, max_files=20, csv_path=CSV_PATH):
    """Judge the answers and commit the accepted ones. Nobody works in `wt` meanwhile: a changed file or a second run refuses at the start."""
    try:
        with tidy_lock.TreeLock(wt):
            return _collect(jobs, branch, wt, digest_fn, answers, max_files, csv_path)
    except tidy_lock.TidyBusy as e:
        raise SystemExit("patch_factory: " + str(e)) from None


def _collect(jobs, branch, wt, digest_fn, answers, max_files, csv_path):
    rows, accepted, summary = [], [], {}
    tip = branch_tip(branch, wt)          # before the first build: a branch that cannot take the batch stops the run here
    for job in jobs:
        f = os.path.join(answers, job["name"] + ".md")
        if not os.path.exists(f):
            print("pending: %s" % job["name"])
            continue
        if any(job["path"] == a["path"] for a, _ in accepted) or (tip and blob_at(tip, job["path"], wt) != head_blob(job["path"], wt)):
            # An answer is a diff against HEAD: it is judged again when the branch is merged (its job is then stale and is queued anew).
            print("held: %s (%s already has a change on %s)" % (job["name"], job["path"], branch))
            continue
        r = evaluate(job, open(f, encoding="utf-8", errors="replace").read(), wt, digest_fn)
        if r["verdict"] == "ACCEPT" and len(accepted) >= max_files:
            r["verdict"], r["step"] = "REJECT", "cap: 20 files per batch"
        if r["verdict"] == "ACCEPT":
            accepted.append((job, r["new"]))
        step = r["step"].split(":")[0] or "-"
        summary[(r["verdict"], step)] = summary.get((r["verdict"], step), 0) + 1
        rows.append((job["path"], job["idiom"], job["name"], MODEL, r["verdict"], r["step"], r["sites_before"], r["sites_after"]))
        print("%-7s %-40s %s" % (r["verdict"], job["path"], r["step"]))
    sha = commit_files(accepted, branch, wt) if accepted else ""
    if rows:
        append_csv(rows, csv_path)        # after the commits: a row says ACCEPT only for a patch that is on the branch
    print("accepted %d of %d judged; branch %s %s" % (len(accepted), len(rows), branch, sha[:10]))
    return rows, accepted, sha


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    for n in ("worklist", "jobs"):
        p = sub.add_parser(n)
        p.add_argument("--idiom", action="append")
    sub.choices["jobs"].add_argument("--max", type=int, default=12)
    sub.choices["jobs"].add_argument("--dry", action="store_true")
    sub.choices["jobs"].add_argument("--prio", type=int, default=3)
    c = sub.add_parser("collect")
    c.add_argument("--branch", default="tidy/LG08-LG09-pilot-1217")
    c.add_argument("--max-files", type=int, default=20)
    a = ap.parse_args(argv)
    if a.cmd in ("worklist", "jobs"):
        items = worklist(a.idiom or ["LG08", "LG09"])
        if a.cmd == "worklist":
            for p, i, ls in items:
                print(i, p, ls)
            print("worklist: %d (file, idiom) items in %d files; never-touch rules: %d" % (len(items), len({p for p, _, _ in items}), len(load_never_touch())))
            return 0
        jobs = make_jobs(items, a.max, prio=a.prio, dry=a.dry)
        if not a.dry:
            os.makedirs(os.path.dirname(jobs_file()), exist_ok=True)
            json.dump(jobs, open(jobs_file(), "w"), indent=1)
        print("jobs: %d %s" % (len(jobs), "(dry)" if a.dry else "queued in " + QUEUE))
        return 0
    jobs = json.load(open(jobs_file()))
    collect(jobs, a.branch, max_files=a.max_files)
    return 0


if __name__ == "__main__":
    sys.exit(main())
