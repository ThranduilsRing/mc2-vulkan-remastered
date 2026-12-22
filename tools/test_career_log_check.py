"""career_log_check: the [CAREER v1] loop checker, on crafted logs (GAMEPLAY-18.6)."""
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import career_log_check as mod  # noqa: E402

START = '[CAREER v1] event=start company="Ember Quay Company" campaign=carver5redux pilots=4 mechs=2 cbills=70000'
QUALIFY = '[CAREER v1] event=qualify mod=carver-v-marik-intervention-4d783818 mission=acb_carver_01 approved=1 fingerprint=cv1-00 reason=""'


def contract(n, before, after, *, kept=1, funds=None, delta=0, mission="acb_carver_01"):
    funds = after if funds is None else funds
    return [
        f"[CAREER v1] event=launch mod=carver-v-marik-intervention-4d783818 mission={mission} fingerprint=cv1-00 contract={n}",
        f"[CAREER v1] event=roster pilots=4 mechs=2 cbills_before={before} cbills={before} kept={kept}",
        f"[CAREER v1] event=debrief contract={n} mission={mission} played={mission} won=1 cbills={after - delta}",
        f"[CAREER v1] event=settle contract={n} won=1 delta={delta} cbills_before={after - delta} cbills={after} funds={funds} day={n} reputation={n}",
    ]


def run(lines, **kw):
    return mod.check(mod.parse("\n".join(["noise", *lines, "more noise"])), **kw)


def test_two_contract_loop_passes():
    problems, summary = run([QUALIFY, START, QUALIFY, *contract(1, 70000, 95000), *contract(2, 95000, 120000, mission="acb_carver_02")],
                            contracts=2)
    assert problems == []
    assert summary["settled"] == 2 and summary["contracts"] == 2


def test_the_same_mission_name_in_two_packs_is_two_maps():
    second = contract(2, 95000, 120000)
    problems, _ = run([START, *contract(1, 70000, 95000), *second])
    assert any("already won" in p for p in problems)
    second[0] = second[0].replace("mod=carver-v-marik-intervention-4d783818", "mod=another-pack")
    problems, _ = run([START, *contract(1, 70000, 95000), "[CAREER v1] event=trip_leave contract=2 mod=another-pack", *second], contracts=2)
    assert problems == []


def test_settle_that_pays_twice_fails():
    problems, _ = run([START, *contract(1, 70000, 95000, funds=120000)])
    assert any("do not mirror" in p for p in problems)


def test_ledger_arithmetic_must_hold():
    lines = contract(1, 70000, 95000, delta=5000)
    lines[-1] = lines[-1].replace("cbills_before=90000", "cbills_before=80000")
    problems, _ = run([START, *lines])
    assert any("paid twice or not at all" in p for p in problems)


def test_campaign_pay_between_debrief_and_settle_passes():
    # The debrief hook runs before the campaign's setMissionCompleted pays the objectives (logistics.cpp), so the ledger moves
    # between the debrief and the settle in a real run; only the settle row's own arithmetic proves one payout.
    lines = contract(1, 70000, 76000)
    lines[2] = lines[2].replace("cbills=76000", "cbills=70000")
    problems, _ = run([START, *lines])
    assert problems == []


def test_roster_reset_fails():
    problems, _ = run([START, *contract(1, 70000, 95000, kept=0)])
    assert any("did not keep the roster" in p for p in problems)
    problems, _ = run([START, *contract(1, 70000, 95000), "[CAREER v1] event=roster_changed mission=acb_carver_01: x"])
    assert any("error event" in p for p in problems)


def test_order_and_count():
    lines = contract(1, 70000, 95000)
    problems, _ = run([START, lines[0], lines[1], lines[3]])        # no debrief
    assert any("settle while rostered" in p for p in problems)
    problems, _ = run([START, *contract(2, 70000, 95000)])           # ids start at 1
    assert any("expected 1" in p for p in problems)
    problems, _ = run([START, *contract(1, 70000, 95000)], contracts=2)
    assert any("expected at least 2" in p for p in problems)


def test_refused_launch_is_a_violation_unless_allowed():
    refused = '[CAREER v1] event=launch_refused mission=acb_carver_02 reason="the campaign does not offer this mission now" qualify=""'
    problems, _ = run([START, refused, *contract(1, 70000, 95000)])
    assert any("launch refused" in p for p in problems)
    problems, _ = run([START, refused, *contract(1, 70000, 95000)], allow_refused=True)
    assert problems == []


def test_cli_exit_codes(tmp_path, capsys):
    good = tmp_path / "good.log"
    good.write_text("\n".join([START, *contract(1, 70000, 95000)]), encoding="utf-8")
    assert mod.main([str(good)]) == 0
    empty = tmp_path / "empty.log"
    empty.write_text("no career here\n", encoding="utf-8")
    assert mod.main([str(empty)]) == 2
    assert mod.main([str(tmp_path / "missing.log")]) == 2
    bad = tmp_path / "bad.log"
    bad.write_text("\n".join([START, *contract(1, 70000, 95000, kept=0)]), encoding="utf-8")
    assert mod.main([str(bad)]) == 1
    capsys.readouterr()


def travel(before, cost, *, funds=None, cbills=None):
    cbills = before - cost if cbills is None else cbills
    funds = cbills if funds is None else funds
    return (f"[CAREER v1] event=travel from=ember_quay to=glassmere days=3 cost={cost} cbills_before={before} cbills={cbills} "
            f"funds={funds} day=4")


def test_travel_between_contracts_passes_and_mid_contract_fails():
    problems, _ = run([START, travel(70000, 15000), *contract(1, 55000, 80000), travel(80000, 10000)])
    assert problems == []
    lines = contract(1, 70000, 95000)
    problems, _ = run([START, lines[0], lines[1], travel(70000, 15000), lines[2], lines[3]])
    assert any("travel while rostered" in p for p in problems)


def test_travel_fee_charged_once():
    problems, _ = run([START, travel(70000, 15000, cbills=40000)])
    assert any("fee charged twice" in p for p in problems)
    problems, _ = run([START, travel(70000, 15000, funds=70000)])
    assert any("do not mirror" in p for p in problems)
    problems, _ = run([START, "[CAREER v1] event=travel_refused from=ember_quay to=glassmere cbills=1"])
    assert any("error event" in p for p in problems)


def test_a_won_mission_never_launches_again():
    random_start = START.replace("campaign=carver5redux", "campaign=carver5redux order=random seed=12345")
    problems, _ = run([random_start, *contract(1, 70000, 95000, mission="acb_carver_07", delta=25000),
                       *contract(2, 95000, 120000, mission="acb_carver_07")], contracts=2)
    assert any("acb_carver_07 was already won" in p for p in problems)
    problems, _ = run([random_start, *contract(1, 70000, 95000, mission="acb_carver_07", delta=25000),
                       *contract(2, 95000, 120000, mission="acb_carver_12")], contracts=2)
    assert problems == []


def test_hire_is_a_between_contract_fee():
    hire = "[CAREER v1] event=hire pilot=pmw00031 cost=24000 cbills_before=70000 cbills=46000 funds=46000"
    problems, _ = run([START, hire, *contract(1, 46000, 71000)])
    assert problems == []
    lines = contract(1, 70000, 95000)
    problems, _ = run([START, lines[0], hire, *lines[1:]])
    assert any("hire while launched" in p for p in problems)
    problems, _ = run([START, hire.replace("funds=46000", "funds=70000")])
    assert any("do not mirror" in p for p in problems)


def test_sale_is_paid_once_between_contracts():
    sale = "[CAREER v1] event=sale kind=vehicle item=Harasser price=40000 cbills_before=70000 cbills=110000 funds=110000"
    problems, _ = run([START, sale, *contract(1, 110000, 135000)])
    assert problems == []
    problems, _ = run([START, sale.replace("cbills=110000 funds=110000", "cbills=150000 funds=150000")])
    assert any("paid twice or not at all" in p for p in problems)
    lines = contract(1, 70000, 95000)
    problems, _ = run([START, *lines[:2], sale, *lines[2:]])
    assert any("sale while rostered" in p for p in problems)
