"""Owner 12-17 ("valid except for a dumbass test, is valid"): a merge-gate row whose ONLY failure is a load-timing check is a WARN.

Load-timing checks: SLOW_LOAD, MAIN_STALL, post-load hitch, and a hang-watchdog bundle (a live-process dump of a game that kept running).
Real failures stay FAIL: a crash bundle, a missing EXIT_REASON, wrong output, a harness failure, any other row's own FAIL.
"""
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
import merge_gate  # noqa: E402

HANG = "main-thread hang watchdog: frame counter stalled > 12 s outside loading"
REASONS = {"C:/i/crashes/hang1": HANG, "C:/i/crashes/real1": "EXCEPTION_ACCESS_VIOLATION"}


def read(path):
    return REASONS.get(str(path).replace("\\", "/"))


def judge(name, status, output="", crashes=()):
    return merge_gate.load_timing_status(name, status, output, list(crashes), read_reason=read)


PP_TIMING = ("[PLAYER_PATH] playpath: FAIL PRODUCT wall=154.4s videos=14 MAIN_STALL begin gap_ms=4326 pid=39336 frame=6900; "
             "SLOW_LOAD 2111 ms > 2000 ms pid=39336 frame=7108\n"
             "[PLAYER_PATH] mods_switch: FAIL PRODUCT wall=185.9s videos=10 crash bundle C:/i/crashes/hang1\n"
             "[PLAYER_PATH] new_campaign: PASS wall=90.0s videos=3 \n"
             "[PLAYER_PATH] FAIL PRODUCT evidence=E:/p\n")


def test_playpath_failing_only_on_load_timing_is_a_warn():
    # merge-gate 20261217-021523: stall + slow load + a hang-watchdog bundle, the game exited cleanly
    status, crashes = judge("playpath", "FAIL PRODUCT", PP_TIMING, [("C:/i/crashes/hang1", HANG)])
    assert status.startswith(merge_gate.LOAD_TIMING_PREFIX) and merge_gate.stage_passed(status)
    assert "SLOW_LOAD 2111 ms" in status and "hang1" in status and crashes == []
    # merge-1217-104148: SLOW_LOAD 2325/5833 ms > 2000 ms
    out = ("[PLAYER_PATH] playpath: FAIL PRODUCT wall=160.7s videos=12 SLOW_LOAD 2325 ms > 2000 ms pid=30544 frame=2042; "
           "SLOW_LOAD 5833 ms > 2000 ms pid=30544 frame=2044\n[PLAYER_PATH] FAIL PRODUCT evidence=E:/p\n")
    assert merge_gate.stage_passed(judge("playpath", "FAIL PRODUCT", out)[0])
    hitch = "[PLAYER_PATH] playpath: FAIL PRODUCT wall=1s videos=1 frame 10500 ms > 250 ms after load\n"
    assert merge_gate.stage_passed(judge("playpath", "FAIL PRODUCT", hitch)[0])


def test_playpath_with_any_real_problem_stays_fail():
    for problem in ("no EXIT_REASON for pid 7", "crash bundle C:/i/crashes/real1", "timeout awaiting /ready/ after 120s",
                    "forbidden line matched: ERROR"):
        out = f"[PLAYER_PATH] playpath: FAIL PRODUCT wall=1s videos=1 SLOW_LOAD 2325 ms > 2000 ms pid=1 frame=2; {problem}\n"
        assert judge("playpath", "FAIL PRODUCT", out) == ("FAIL PRODUCT", [])
    harness = PP_TIMING + "[PLAYER_PATH] load_game: FAIL HARNESS wall=1s videos=0 input attachment timed out\n"
    assert judge("playpath", "FAIL PRODUCT", harness)[0] == "FAIL PRODUCT"
    assert judge("playpath", "FAIL PRODUCT", "") == ("FAIL PRODUCT", [])     # nothing parsed: no WARN by default


def test_a_retried_case_is_judged_on_its_last_attempt():
    out = ("[PLAYER_PATH] playpath: FAIL HARNESS wall=1s videos=0 input attachment timed out\n"
           "[PLAYER_PATH] playpath: retrying HARNESS failure once\n"
           "[PLAYER_PATH] playpath: FAIL PRODUCT wall=1s videos=1 SLOW_LOAD 2325 ms > 2000 ms pid=1 frame=2\n")
    assert merge_gate.stage_passed(judge("playpath", "FAIL PRODUCT", out)[0])


def test_hang_bundle_on_an_otherwise_green_row_is_a_warn():
    status, crashes = judge("saveload-mc2_01", "PASS", "", [("C:/i/crashes/hang1", HANG)])
    assert status.startswith(merge_gate.LOAD_TIMING_PREFIX) and "hang1" in status and crashes == []
    assert merge_gate.stage_passed(status)


def test_real_crash_and_other_row_failures_are_untouched():
    crashes = [("C:/i/crashes/hang1", HANG), ("C:/i/crashes/real1", "EXCEPTION_ACCESS_VIOLATION")]
    assert judge("saveload-mc2_01", "PASS", "", crashes) == ("PASS", crashes)       # the caller reds it on the real crash
    assert judge("saveload-mc2_01", "FAIL (1)", "", [("C:/i/crashes/hang1", HANG)]) == ("FAIL (1)", [("C:/i/crashes/hang1", HANG)])
    assert judge("determinism-mc2_10", "FAIL (1)", PP_TIMING) == ("FAIL (1)", [])
    assert judge("tier1", "PASS", "") == ("PASS", [])
