"""Stock campaign start: mission 1 quickstarts with its own lance (Werewolf, shown as Razorback, + 2 Bushwackers) and the stock
80000 C-Bills, with or without installed mech packs. e5d523343 forced logistics on mission 1 whenever an imported chassis was
available, which dropped that lance and left an empty bay with 80000 C-Bills (about one Bushwacker)."""
import re
import sys
from pathlib import Path

HERE = Path(__file__).parent
ROOT = HERE.parent.parent
sys.path.insert(0, str(HERE.parent))
import campaign_roster as cr  # noqa: E402


def test_mission1_lance_is_the_stock_lance():
    parts = cr.parse_fit_parts((HERE / "data" / "mc2_01.fit").read_text(errors="replace"))
    lance = sorted(p["name"] for p in parts if p["player"] and p["team"] == 0)
    assert lance == ["Bushwacker", "Bushwacker", "Werewolf"]


def test_skip_logistics_follows_the_campaign_alone():
    # Default mods mount packaged chassis; they may open the shop on logistics missions but never force logistics on a quickstart one.
    src = (ROOT / "code" / "logisticsdata.cpp").read_text(encoding="utf-8")
    body = re.search(r"bool\s+LogisticsData::skipLogistics\(\)\s*\{(.*?)\n\}", src, re.S).group(1)
    code = [ln.strip() for ln in body.splitlines() if ln.strip() and not ln.strip().startswith("//")]
    assert code == ["return missionInfo->skipLogistics();"]


def test_new_campaign_walk_pins_the_start_state():
    for n in ("new_campaign", "load_game"):
        pp = (ROOT / "tests" / "player_path" / f"{n}.pp").read_text(encoding="utf-8")
        assert r"cbills=80000 owned=0 logistics=0" in pp, n
        assert "needs mods/" not in pp, f"{n}: the stock start must hold with no mods too"
