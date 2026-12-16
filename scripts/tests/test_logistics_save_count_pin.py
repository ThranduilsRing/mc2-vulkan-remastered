"""load() reads PilotCount and InventoryCount through the clampSavedCount helper (RED for unclamped loops)."""
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def body(path, signature):
    text = (ROOT / "code" / path).read_text()
    start = text.index(signature)
    opening = text.index("{", start)
    depth = 1
    end = opening + 1
    while depth:
        depth += (text[end] == "{") - (text[end] == "}")
        end += 1
    return text[start:end]


def test_load_clamps_pilot_and_inventory_counts():
    load = body("logisticsdata_save.cpp", "std::expected<void, long> LogisticsData::load( FitIniFile& file )")
    for key in ("PilotCount", "InventoryCount"):
        assert f'"{key}"' in load
    assert "clampSavedCount" in load
    assert load.index("clampSavedCount") < load.index("for (int i = 0; i < pilotCount; i++ )")
    assert load.index("clampSavedCount") < load.index("for (int i = 0; i < inventoryCount; i++ )")


def test_group_and_mission_counts_are_capped():
    init = body("logisticsmissioninfo.cpp", "std::expected<void, long> LogisticsMissionInfo::init( FitIniFile& file )")
    assert "kMaxSavedCount" in init and "clampSavedCount( missionCount )" in init


def _raw(rel):
    return (ROOT / rel).read_text(encoding="utf-8")


def test_numparts_read_is_clamped_before_malloc():
    text = _raw("code/saveload_load.cpp")
    read = text.index('readIdULong("NumParts",numParts)')
    alloc = text.index("std::malloc(sizeof(Part) * (numParts + 1))")
    clamp = text.index("clampSavedCount(static_cast<long>(numParts)", read)
    assert read < clamp < alloc


def test_special_area_count_is_clamped_before_malloc():
    text = _raw("mclib/move.cpp")
    read = text.index("readPacket(specialAreaPkt")
    clamp = text.index("clampSavedCount(tempNumSpecialAreas", read)
    alloc = text.index("tempSpecialAreaFootPrints = static_cast<GameObjectFootPrint*>(std::malloc(allocSize))", read)
    assert read < clamp < alloc
