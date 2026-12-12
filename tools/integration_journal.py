"""One OS-held lease per dispatcher. Atomic event files are the source of truth."""
import json
import os
import time
from contextlib import contextmanager
from pathlib import Path


def read(path):
    return json.loads(Path(path).read_text(encoding="utf-8"))


def write(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_suffix(path.suffix + ".tmp")
    with tmp.open("w", encoding="utf-8") as stream:
        stream.write(data if isinstance(data, str) else json.dumps(data, indent=2))
        stream.flush()
        os.fsync(stream.fileno())
    tmp.replace(path)


@contextmanager
def lease(folder):
    # Kernel lock lives through long gates and releases on exit, even after a crash.
    folder.mkdir(parents=True, exist_ok=True)
    with (folder / "writer.lock").open("a+b") as stream:
        stream.seek(0)
        if os.name == "nt":
            import msvcrt
            msvcrt.locking(stream.fileno(), msvcrt.LK_NBLCK, 1)
        else:
            import fcntl
            fcntl.flock(stream, fcntl.LOCK_EX | fcntl.LOCK_NB)
        yield


class Journal:
    def __init__(self, folder, row):
        self.folder = folder
        self.events = folder / "events" / (row["item"] + "-" + row["reviewed"])
        latest = max(self.events.glob("*.json"), default=None)
        self.data = read(latest) if latest else dict(row, state="READY", seq=0, base=None,
                                                    candidate=None, evidence=[], retries=0)
        if any(self.data[k] != v for k, v in row.items()):
            raise ValueError("queue identity changed under an existing review")

    def move(self, state, reason="", **changes):
        entry = dict(self.data, **changes)
        entry.update(state=state, reason=reason, time=time.time(), seq=entry["seq"] + 1)
        write(self.events / f"{entry['seq']:08}.json", entry)
        self.data = entry
        print(entry["item"], state, reason, flush=True)

    def escalate(self):
        write(self.folder / "escalations" / (self.events.name + ".json"), self.data)
