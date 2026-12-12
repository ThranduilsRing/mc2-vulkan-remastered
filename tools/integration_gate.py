"""Exact candidate proof. Only the trusted dispatcher writes the journal digest."""
import hashlib
import subprocess
import sys
import time
from pathlib import Path

import lane_merge
from integration_journal import read, write


class Red(Exception):
    pass


def digest(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def run(root, log, *args):
    with log.open("ab") as stream:
        result = subprocess.run([sys.executable, *map(str, args)], cwd=root, stdout=stream,
                                stderr=subprocess.STDOUT, timeout=14400)
    if result.returncode in (3, 77):
        raise OSError(f"infrastructure failure: {log}")
    if result.returncode:
        raise Red(f"{args[0]} exited {result.returncode}: {log}")


def validate(proof, candidate, base, seal):
    """Bind every prerequisite to the invocation, including the unfiltered full plan."""
    receipt = proof / "receipt.json"
    if digest(receipt) != seal:
        raise Red("gate receipt changed")
    r = read(receipt)
    if (r["candidate"] != candidate or r["base"] != base or
            r["files"] != {p: digest(proof / p) for p in ("finish.log", "pc.log", "gate-verdict.json")}):
        raise Red("wrong gate evidence")
    v = read(proof / "gate-verdict.json")
    rows = set(v["required"])
    if (v["head"] != candidate or v["base"] != base or not v["full"] or v["written"] < r["started"]
            or not v["complete"] or v["verdict"] != "PASS" or v["skipped"] or v["not_run"]
            or v["failed"] or v["cleanup_errors"] or v["crashes"]
            or not {"contracts", "deploy", "mission-load", "harnesses", "tier1"} <= rows
            or not set(v["promoted"]) <= rows
            or not rows <= v["executed"].keys()
            or any(v["executed"][name]["status"] != "PASS" for name in rows)):
        raise Red("incomplete or mismatched candidate gate")


def gate(slot, proof, candidate, base):
    proof.mkdir(parents=True)
    started = time.time()
    changed, error = lane_merge.pre_gate_regen(slot)
    if error or changed:
        raise Red(error or f"regeneration requires review: {changed}")
    run(slot, proof / "finish.log", "scripts/lane_finish_check.py")
    run(slot, proof / "pc.log", "tools/pc_run.py", "--", "build", "unit", "smoke-lite")
    run(slot, proof / "merge.log", "scripts/merge_gate.py", "--expect-head", candidate,
        "--base", base, "--full", "--proofs-dir", proof)
    if lane_merge.git_out(slot, "rev-parse", "HEAD") != candidate or lane_merge.git_out(slot, "status", "--porcelain"):
        raise Red("gate checkout changed")
    receipt = proof / "receipt.json"
    write(receipt, dict(started=started, candidate=candidate, base=base,
                        files={p: digest(proof / p) for p in ("finish.log", "pc.log", "gate-verdict.json")}))
    seal = digest(receipt)
    validate(proof, candidate, base, seal)
    return seal
