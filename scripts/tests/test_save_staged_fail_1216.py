"""Save write-failure pins (114): the callers read the File latch, the staged close step returns bool, Mission::save stages its quicksave.
Each guard row also requires the pre-fix text to FAIL the same pattern (old shapes inlined)."""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def text(rel):
    return (ROOT / rel).read_text(encoding="utf-8", errors="replace")


def body(rel, signature):
    src = text(rel)
    start = src.index(signature)
    end = src.index("\n}\n", start)
    return src[start:end]


STAGED_CLOSE = r"const bool closeOk = close\(\);.*rc == 0 && closeOk && replace\("
LOGISTICS_SAVE = r"long\tLogisticsData::save\( FitIniFile& file \).*file\.writeFailed\(\) \) return BAD_WRITE_ERR;"
CALLER_CLOSE = r"\[&\]\(\) \{ file\.close\(\); return !file\.writeFailed\(\); \}"
MISSION_SAVE = r"mc2::saveStaged\( saveFileName,.*saveFile\.create\( scratch\.c_str\(\) \).*saveFile\.close\(\); return !saveFile\.writeFailed\(\)"

ROWS = [
    ("code/save_staged.h", STAGED_CLOSE, "const long rc = write();\n    close();\n    if (rc == 0 && replace(scratch"),
    ("code/logistics.cpp", CALLER_CLOSE, "[&]() { file.close(); },"),
    ("code/missionresults.cpp", CALLER_CLOSE, "[&]() { file.close(); },"),
    ("code/saveload.cpp", MISSION_SAVE, "PacketFile saveFile;\n\tlong result = saveFile.create(const_cast<char *>(saveFileName));"),
]


def test_current_source_has_each_guard():
    for rel, pattern, _ in ROWS:
        assert re.search(pattern, text(rel), re.S), f"{rel}: guard missing: {pattern[:60]}"


def test_old_shape_fails_each_pattern():
    for rel, pattern, old in ROWS:
        assert not re.search(pattern, old, re.S), f"{rel}: pattern would pass on the pre-fix shape"


def test_logistics_save_reads_the_latch():
    assert re.search(LOGISTICS_SAVE, text("code/logisticsdata_save.cpp"), re.S)
    assert not re.search(LOGISTICS_SAVE, "long\tLogisticsData::save( FitIniFile& file )\n{\n\treturn 0;\n}", re.S)


def test_mission_save_never_creates_the_final_path():
    assert "saveFile.create(const_cast<char *>(saveFileName))" not in body("code/saveload.cpp", "void Mission::save (mc2::czstring saveFileName)")


def test_mission_save_opens_binary_readwrite():
    """File::createWithCase is _creat (text mode, write-only): it rewrote 0x0A as 0x0D0A and broke the seek-table read, so the quicksave was
    unreadable (saveload:mc2_10, 12-16). Packet files open through File::create (OpenLooseOverwrite: binary, read-write)."""
    assert "createWithCase" not in body("code/saveload.cpp", "void Mission::save (mc2::czstring saveFileName)")


def test_mission_save_restores_on_every_exit():
    b = body("code/saveload.cpp", "void Mission::save (mc2::czstring saveFileName)")
    tail = b[b.index("mc2::saveStaged("):]
    assert "return;" not in tail, "an early return after staging would skip the mouse/progress restore"
    assert "userInput->mouseOn();" in tail
