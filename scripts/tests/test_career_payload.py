"""Item 1060: the career's home campaign ships. Without it no ALL MAPS company starts, and its save is refused at the load."""
from pathlib import Path
import subprocess
import sys

import console_child

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT))

from scripts import deploy_payload as dp  # noqa: E402

HOME = "data/campaign/mc2career.fit"


def test_the_home_campaign_is_tracked_and_deployed():
    assert HOME in dp.GAME_DATA_PAYLOAD
    listed = console_child.run_console(subprocess.run, ["git", "ls-files", "--", HOME], cwd=ROOT, capture_output=True, text=True, check=True)
    assert listed.stdout.strip() == HOME, "a file that git does not track is missing in every other checkout (.gitignore has its exception)"


def test_the_home_campaign_names_maps_that_have_a_file_in_the_stock_game():
    text = (ROOT / HOME).read_text(encoding="utf-8")
    assert 'st FileName = "e3demo"' in text and 'st FileName = "tut_01"' in text
    # Two slots: with one the game takes the campaign for a solo mission, which has no saves.
    assert "l MissionCount = 2" in text and "l NumberToComplete = 2" in text
