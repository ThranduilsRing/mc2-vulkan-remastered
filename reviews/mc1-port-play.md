# MC1 port: play / campaign chain notes

## Lane 442: campaign chain harness (laptop, 12-18)

One command (on the port laptop, host fence `MC2_CAMPAIGN_TEST_HOST`, default DESKTOP-Q11RABS = the laptop; set it for any other host):

    py -3 scripts/sweep_campaign.py --chain <mc1_base|mc1_dm|stock> --exe <install>/mc2.exe --out DIR
        [--forced-win-sec N] [--start-mission STEM] [--reload SAVE_TICK LOAD_TICK] [--stop-after N] [--capture-screens STEM]

- `--forced-win-sec N` is debug/test only, off by default: the soak autowin wins each mission after N scenario seconds and its rows read FORCED (proves the CHAIN, not mission completion). Without it the player brain plays and a natural win reads WON.
- `--capture-screens STEM` photographs that mission's logistics (briefing + minimap), purchase and pilots screens (one short launch each).
- `--reload A B` = MC2_BOOT_QUICKSAVE_AT / MC2_BOOT_QUICKLOAD_AT sim ticks (one-shot per process, so it fires in the mission named by `--start-mission`).
- `mc1_*` campaign names are bare `data/campaign/<name>.fit` files (no mod resolver).

Results at 4abccf26e2 + this lane (laptop port install; logs under E:/mc2-live/proofs/442-mc1-campaign-chain-1218/):

| Step | Result | Automated or captured |
|---|---|---|
| base chain mc1_0101 -> mc1_0102 | FORCED win at t=30 s, salvage/debrief dismissed, mission 2 launched (442-chain2/status.md) | automated, FORCED |
| mission 1 briefing + logistics roster | MC1 briefing text ("LIBERATE WORK CAMPS", objectives) and MC1 pilots (Worm, Meat, Wicked...) visible (442-chain2/mc1_base/screens/mc1_0101_*.png) | captured only |
| mid-mission save/reload, mission 1 | save, load, re-save, then FORCED win (442-reload1/status.md) | automated |
| mid-mission save/reload, mission 2 | CRASH at quickload: strlen <- FullPathFileName::init <- BattleMech::rederiveHeatCapacity <- GameObjectManager::Load (442-reload/crash_m2_quickload.txt). Stock control mc2_01 reloads and wins (442-ctl/status.md), so this is MC1-specific | automated, FAILS |
| DM chain mc1dm_01 -> mc1dm_02 | both FORCED wins, mission 2 and the campaign end reached (442-dm/status.md) | automated, FORCED |

Prerequisites for the converter lane (441 owns the emit; not changed here):
1. mc1_0102 loses at t=2 s: primary objectives 1 and 2 are FAIL immediately (objective 2 has target x=0 y=0). A natural WIN of mission 2 is not reachable until that is fixed.
2. quickload of mc1_0102 crashes: a mover loads with a null file name (see the crash above).
3. Startup log: `STOP [ASSERT 0] couldn't find the mission blurb` and `Blurb2 longer than 4095 characters` for mc1_0101 (briefing text still shows).
4. mc1_0101 briefing minimap renders as noise.
5. laptop_gate.py (440) notes: none new; the chain driver does not need a gate change (staged files were already on the laptop).
