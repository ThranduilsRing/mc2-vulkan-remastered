"""integration-queue.json is an ordered array of immutable READY submissions.
Each reviews/<item>.json repeats the row plus verdict=PASS and evidence (absolute paths).
Resubmit a changed tip with its new reviewed SHA. Progress lives in the journal.
"""
import re
from pathlib import Path

from integration_journal import Journal, read, write

BLOCKED = {"CONFLICT", "GATE_RED", "STALE_REVIEW"}
DONE = BLOCKED | {"AWAIT_OWNER", "ALREADY_LANDED", "DELIVERED"}


def jobs(state, folder):
    result = []
    seen = set()
    for row in read(state / "integration-queue.json"):
        if (set(row) != {"item", "branch", "worktree", "reviewed", "kind"}
                or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]*", row["item"])
                or row["item"].lower() in seen
                or not re.fullmatch("[0-9a-f]{40}", row["reviewed"])
                or not re.fullmatch(r"[\w][\w./-]*", row["branch"])
                or not Path(row["worktree"]).is_absolute()
                or row["kind"] not in ("LOOK", "CODE")):
            raise ValueError(f"invalid integration submission: {row}")
        seen.add(row["item"].lower())
        result.append(Journal(folder, row))
    return result


def review(state, data):
    path = state / "reviews" / (data["item"] + ".json")
    try:
        receipt = read(path)
        files = receipt.get("evidence")
        if (receipt.get("verdict") == "PASS" and isinstance(files, list) and files
                and all(receipt.get(k) == data[k] for k in ("item", "branch", "worktree", "reviewed", "kind"))
                and all(Path(p).is_absolute() and Path(p).stat().st_size and Path(p).is_file() for p in files)):
            return [str(path), *files]
    except (OSError, ValueError, TypeError, AttributeError):
        pass
    return []


def select(queue, dry):
    for job in queue:
        if job.data["state"] in BLOCKED:
            job.escalate()
    for job in queue:
        status = job.data["state"]
        if status not in DONE and status != "READY" and not (dry and status == "GATED"):
            return job
    return next((j for j in queue if j.data["state"] == "READY"), None)


def render(folder, queue):
    lines = ["| Item | Reviewed | State | Candidate |", "|---|---|---|---|"]
    for job in queue:
        d = job.data
        lines.append(f"| {d['item']} | {d['reviewed']} | {d['state']} | {d['candidate'] or '-'} |")
    write(folder / "queue.md", "\n".join(lines) + "\n")
