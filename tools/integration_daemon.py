"""Supervised integration dispatcher. Run from the trusted tools checkout.

--dry-run --once [--state DIR] uses local origin/main, an isolated detached
worktree and a simulated gate. Live operation requires an operator-provisioned
integration-authority.json containing {"executor":"integration_daemon","ref":"refs/heads/main"}.
Keep the queue, review receipts and journal in operator-controlled storage.
Retain submissions through delivery. See integration_queue for the input schema.
"""
import argparse
import subprocess
import sys
import time
from pathlib import Path

import integration_deploy as delivery
import integration_gate as checks
import integration_queue as queue
import lane_merge
import main_red_alarm as alarm
import merge_receipt_check as receipts
from integration_journal import lease, read

STATE = Path("A:/Games/mc2-ops/state")
SLOT = Path("G:/mc2-tmp/integration-candidate")
PROOFS = Path("G:/mc2-proofs/integration")
AUTHORITY = {"executor": "integration_daemon", "ref": "refs/heads/main"}


def authorize(state):
    if read(state / "integration-authority.json") != AUTHORITY:
        raise PermissionError("integration executor not authorized")


def current(root, dry):
    if not dry:
        ok, reason = alarm.fetch(root)
        if not ok:
            raise OSError(reason)
    return receipts.rev(root, "origin/main")


def reviewed(root, state, d):
    evidence = queue.review(state, d)
    if evidence and receipts.check(root, d["reviewed"], branch="refs/heads/" + d["branch"],
                                   item=d["item"], worktree=d["worktree"], phase="pre").ok:
        return evidence
    return []


def verify_patches(root, candidate, reviewed_sha):
    if not receipts.check(root, reviewed_sha, main=candidate, phase="post").ok:
        raise checks.Red("git cherry reports missing reviewed patches")


def push(root, state, candidate):
    authorize(state)
    lane_merge.git_out(root, "push", "origin", candidate + ":refs/heads/main")


def advance(job, root, state, slot, dry):
    d = job.data
    stage = d["state"]
    sha = d["reviewed"]
    if stage == "INFRA_RETRY":
        job.move(d["resume"])
        return
    if stage == "READY":
        if d["kind"] == "LOOK":
            job.move("AWAIT_OWNER", "LOOK requires owner acceptance and manual merge")
        else:
            job.move("CLAIMED")
        return
    if stage == "MAIN_MOVED":
        job.move("CLAIMED", candidate=None, base=None)
        return
    if stage == "CLAIMED":
        evidence = reviewed(root, state, d)
        if not evidence:
            job.move("STALE_REVIEW", "missing evidence or review does not match tip")
            return
        base = current(root, dry)
        if not dry:
            status = alarm.load().get(base, {}).get("status")
            if status == "FAIL":
                raise checks.Red("main is red " + base)
            if status != "PASS":
                rc = alarm.main(["--root", str(root), "verify", "--", sys.executable,
                                 "tools/pc_run.py", "--", *alarm.VERIFY_ROWS])
                if rc or alarm.load().get(base, {}).get("status") != "PASS":
                    raise OSError("main verification pending " + base)
        job.move("REVIEW_RECEIPT_VALID", base=base, evidence=evidence)
        return
    base = d["base"]
    if stage == "REVIEW_RECEIPT_VALID":
        if not reviewed(root, state, d):
            job.move("STALE_REVIEW", "review changed before rebase")
            return
        if lane_merge.git_out(root, "rev-list", "--merges", f"{base}..{sha}"):
            job.move("CONFLICT", "merge commits require semantic review")
            return
        if not receipts.missing_on_main(root, base, sha):
            job.move("ALREADY_LANDED", "no missing patches")
            return
        try:
            candidate = lane_merge.prepare_candidate(root, slot, sha, base)
            verify_patches(root, candidate, sha)
        except (lane_merge.Stop, checks.Red) as exc:
            job.move("CONFLICT", str(exc))
            return
        job.move("REBASED", candidate=candidate)
        return
    candidate = d["candidate"]
    if stage == "REBASED":
        job.move("GATING")
        return
    if stage == "GATING":
        if dry:
            job.move("GATED", "simulation only", simulated=True)
            return
        proof = PROOFS / candidate / str(time.time_ns())
        seal = checks.gate(slot, proof, candidate, base)
        job.move("GATED", proof=str(proof), seal=seal, evidence=d["evidence"] + [str(proof)])
        return
    if dry or d.get("simulated"):
        raise checks.Red("simulation cannot promote")
    proof = Path(d["proof"])
    tip = current(root, False)
    if stage == "GATED":
        if tip == candidate:
            job.move("PUSHED", "recovered remote push")
            return
        if tip != base:
            job.move("MAIN_MOVED", "integration base changed")
            return
        checks.validate(proof, candidate, base, d["seal"])
        verify_patches(root, candidate, sha)
        if not reviewed(root, state, d):
            job.move("STALE_REVIEW", "review changed during gate")
            return
        try:
            push(root, state, candidate)
        except lane_merge.Stop:
            # A non-fast-forward rejection and a lost success response are
            # distinguishable only by observing the server again.
            remote = current(root, False)
            if remote == base:
                raise
            if remote != candidate:
                job.move("MAIN_MOVED", "remote advanced during push")
                return
        job.move("PUSHED")
        return
    if tip != candidate:
        raise checks.Red("remote moved after push")
    if stage == "PUSHED":
        problems = alarm.guard(root, candidate, "origin/main", remote=True)
        if problems:
            raise checks.Red(str(problems))
        verify_patches(root, tip, sha)
        job.move("REMOTE_VERIFIED")
        return
    if stage == "REMOTE_VERIFIED":
        alarm.accept_candidate(candidate, base, proof, d["seal"])
        job.move("MAIN_VERIFIED")
        return
    if alarm.load().get(candidate, {}).get("status") != "PASS" or receipts.rev(slot, "HEAD") != candidate:
        raise checks.Red("verification revoked or candidate slot changed")
    if not delivery.safe(state, candidate):
        if stage != "DEPLOY_DEFERRED":
            job.move("DEPLOY_DEFERRED", "owner active or publish approval pending")
        return
    if stage in ("MAIN_VERIFIED", "DEPLOY_DEFERRED"):
        if lane_merge.git_out(delivery.MAINT, "status", "--porcelain"):
            raise checks.Red("maintenance checkout is dirty")
        lane_merge.git_out(delivery.MAINT, "merge", "--ff-only", candidate)
        if receipts.rev(delivery.MAINT, "HEAD") != candidate:
            raise checks.Red("maintenance checkout diverged")
        identity = delivery.deploy(slot, proof, candidate)
        job.move("DEPLOYED", executable=identity)
    elif stage == "DEPLOYED":
        delivery.smoke(slot, proof, candidate, d["executable"])
        job.move("DELIVERED", evidence=d["evidence"] + [str(proof / "promotion.log")])
    else:
        raise checks.Red("unknown journal state")


def cycle(root, state, folder, slot, dry):
    rows = queue.jobs(state, folder)
    job = queue.select(rows, dry)
    if job:
        while job.data["state"] not in queue.DONE:
            before = job.data["state"]
            try:
                advance(job, root, state, slot, dry)
            except (checks.Red, KeyError, ValueError, TypeError, AttributeError) as exc:
                job.move("GATE_RED", str(exc))
            except (OSError, subprocess.SubprocessError, lane_merge.Stop, receipts.RefError) as exc:
                if job.data["retries"] >= 3:
                    job.move("GATE_RED", f"infrastructure retries exhausted: {exc}")
                else:
                    job.move("INFRA_RETRY", str(exc), resume=before, retries=job.data["retries"] + 1)
                break
            after = job.data["state"]
            if after == before or after in ("MAIN_MOVED", "DEPLOY_DEFERRED") or (dry and after == "GATED"):
                break
        if job.data["state"] in queue.BLOCKED:
            job.escalate()
        if job.data["state"] == "INFRA_RETRY":
            queue.render(folder, rows)
            return 1
    queue.render(folder, rows)
    return int(bool(job and job.data["state"] in queue.BLOCKED))


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--dry-run", action="store_true")
    parser.add_argument("--once", action="store_true")
    parser.add_argument("--state", type=Path, default=STATE)
    args = parser.parse_args(argv)
    state = args.state.resolve()
    if not args.dry_run:
        if state != STATE.resolve():
            parser.error("custom fixture state is dry-run only")
        authorize(state)
    folder = state / ("integration-dry" if args.dry_run else "integration")
    slot = SLOT
    if args.dry_run:
        slot = SLOT.with_name("integration-dry") if state == STATE.resolve() else folder / "slot"
    with lease(folder):
        while True:
            result = cycle(Path.cwd(), state, folder, slot, args.dry_run)
            if args.once:
                return result
            time.sleep(30)


if __name__ == "__main__":
    sys.exit(main())
