import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import post_push  # noqa: E402


def fake(rcs, calls):
    def r(argv, cwd=None, timeout=0):
        calls.append((argv, cwd))
        return rcs.pop(0), "boom\nlast line"
    return r


def test_deploys_from_the_gated_tree_after_whose_mc2(tmp_path):
    calls = []
    assert post_push.run("abcdef0123456789", str(tmp_path / "v.json"), "G:/slot", tmp_path, fake([0, 0], calls), "V04", "py") == 0
    assert "whose_mc2.py" in calls[0][0][1]
    argv, cwd = calls[1]
    assert cwd == "G:/slot" and argv[2:4] == ["V04", "--target"] and "--verdict" in argv and not (tmp_path / "W135-queue.txt").exists()


def test_owner_game_deploy_failure_and_relative_verdict_become_pending(tmp_path):
    assert post_push.run("a" * 40, str(tmp_path / "v.json"), "t", tmp_path, fake([3], c1 := []), "V04", "py") == 1 and len(c1) == 1   # no deploy attempted
    assert post_push.run("b" * 40, str(tmp_path / "v.json"), "t", tmp_path, fake([0, 7], []), "V04", "py") == 1
    assert post_push.run("c" * 40, "rel/v.json", "t", tmp_path, fake([], c3 := []), "V04", "py") == 1 and c3 == []
    t = (tmp_path / "W135-queue.txt").read_text()
    assert "DEPLOY-PENDING aaaaaaaaaaaa owner game" in t and "DEPLOY-PENDING bbbbbbbbbbbb deploy_payload rc=7: last line" in t and "cccccccccccc verdict path not absolute" in t


def test_moved_tree_is_not_deployed(tmp_path):
    calls = []
    def r(argv, cwd=None, timeout=0):
        calls.append(argv)
        return (0, "feedfacefeed0000\n") if argv[0] == "git" else (0, "")
    assert post_push.run("d" * 40, str(tmp_path / "v.json"), "t", tmp_path, r, "V04", "py", head="aaaaaaaa") == 1
    assert not any("deploy_payload" in " ".join(c) for c in calls) and "moved off aaaaaaaa" in (tmp_path / "W135-queue.txt").read_text()
    calls.clear()
    assert post_push.run("e" * 40, str(tmp_path / "v.json"), "t", tmp_path, r, "V04", "py", head="feedface") == 0 and any("deploy_payload" in " ".join(c) for c in calls)


def test_refresh_slots_runs_lane_slot_refresh_free_and_logs_a_failure_without_raising(tmp_path):
    calls = []
    assert post_push.refresh_slots(tmp_path, fake([0], calls), "py", "LS.py") == 0
    assert calls[0][0] == ["py", "LS.py", "refresh-free"] and not (tmp_path / "W135-queue.txt").exists()
    assert post_push.refresh_slots(tmp_path, fake([5], []), "py", "LS.py") == 5
    assert "lane_slot refresh-free rc=5: last line" in (tmp_path / "W135-queue.txt").read_text()


def test_trigger_dispatch_runs_the_on_demand_task_and_logs_a_failure(tmp_path):
    calls = []
    assert post_push.trigger_dispatch(fake([0], calls), tmp_path) == 0
    assert calls[0][0] == ["schtasks", "/Run", "/TN", "mc2-dispatch"]
    assert post_push.trigger_dispatch(fake([1], []), tmp_path) == 1
    assert "schtasks /Run /TN mc2-dispatch rc=1" in (tmp_path / "W135-queue.txt").read_text()
