"""ninja_deps_log reads .ninja_deps itself and finds the same foreign objects deps_guard finds in the `ninja -t deps` dump."""
import struct
import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import deps_guard  # noqa: E402
import ninja_deps_log as log  # noqa: E402

ROOT = "A:/Games/mc2-slot03"
FOREIGN = "A:/Games/mc2-main/code/x.h"


def write_log(records, version=4, tail=b""):
    """`records`: (object, [deps]) in write order, as ninja appends them: a path gets its record just before its first use."""
    ids, out = {}, [b"# ninjadeps\n", struct.pack("<i", version)]

    def node(path):
        if path not in ids:
            raw = path.encode()
            raw += b"\0" * (-len(raw) % 4)
            out.append(struct.pack("<I", len(raw) + 4) + raw + struct.pack("<I", len(ids) ^ 0xFFFFFFFF))
            ids[path] = len(ids)
        return ids[path]

    for obj, deps in records:
        body = struct.pack("<iII", node(obj), 1, 2) + b"".join(struct.pack("<i", node(d)) for d in deps)
        out.append(struct.pack("<I", len(body) | 0x80000000) + body)
    return b"".join(out) + tail


def test_only_the_last_record_of_an_object_counts():
    blob = write_log([("a.obj", ["../code/a.h", FOREIGN]), ("b.obj", [FOREIGN]), ("c.obj", ["../code/a.h"]), ("b.obj", ["../code/a.h"])])
    assert log.foreign_in_log(blob, ROOT) == {"a.obj": FOREIGN}
    assert log.foreign_in_log(blob, "A:/Games/mc2-main") == {}


def test_a_half_written_last_record_is_ignored():
    blob = write_log([("a.obj", [FOREIGN])], tail=struct.pack("<I", 400) + b"cut")
    assert log.foreign_in_log(blob, ROOT) == {"a.obj": FOREIGN}


def test_scan_reports_objects_that_exist(tmp_path):
    assert log.scan(str(tmp_path), ROOT) == {}   # never built
    (tmp_path / ".ninja_deps").write_bytes(write_log([("a.obj", [FOREIGN]), ("gone.obj", [FOREIGN])]))
    (tmp_path / "a.obj").touch()
    assert log.scan(str(tmp_path), ROOT) == {"a.obj": FOREIGN}


@pytest.mark.parametrize("blob", [b"", b"# ninjadeps\n", write_log([("a.obj", [])], version=5), b"something else entirely"])
def test_a_log_it_does_not_understand_goes_through_ninja(tmp_path, monkeypatch, blob):
    (tmp_path / ".ninja_deps").write_bytes(blob)
    monkeypatch.setattr(log, "_ninja_dump_scan", lambda tree, root: {"from": "ninja"})
    assert log.scan(str(tmp_path), ROOT) == {"from": "ninja"}


def test_the_build_uses_it():
    import ninja_build  # noqa: F401
    assert deps_guard.scan is log.scan
