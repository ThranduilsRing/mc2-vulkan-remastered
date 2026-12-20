"""Astra 12-19 HIGH: warrior memory and brain bounds (#163 #164 #165 #166 #167). Source pins; the classes do not link into unit tests."""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def _code(name):
    return (ROOT / "code" / name).read_text(encoding="utf-8", errors="replace")


def test_killed_reset_uses_element_size():
    text = _code("warrior.cpp")
    assert "sizeof( GameObject* ) * MAX_WARRIOR_KILLED" not in text
    assert len(re.findall(r"memset\(\s*killed,\s*0,\s*sizeof\(\s*killed\s*\)\s*\)", text)) == 2


def test_brain_memory_getters_check_cell():
    text = _code("warrior.h")
    for getter in ("getIntegerMemory", "getRealMemory"):
        body = text[text.index(f" {getter} (long index)"):]
        body = body[:body.index("}") + 1]
        assert "isValidBrainMemoryCell(index)" in body, getter


def test_brain_static_arrays_are_zero_initialised():
    text = _code("warrior_brain.cpp")
    assert "int values[1024] = {};" in text
    assert "float values[1024] = {};" in text


def test_target_priority_sparse_set_clears_gap():
    text = _code("warrior_core_orders.cpp")
    body = text[text.index("long MechWarrior::setTargetPriority"):]
    body = body[:body.index("insertTargetPriority")]
    assert "TargetPriority()" in body
    assert body.index("targetPriorityList.size") < body.index("targetPriorityList.list[index].type")


def test_target_priority_insert_rejects_below_minus_one():
    text = _code("warrior_target.cpp").split("TargetPriorityList::insert")[1].split("::remove")[0]
    assert "index < -1" in text
