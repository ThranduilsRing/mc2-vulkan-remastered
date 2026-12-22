# 862 r9: PORT vs DRIVER split, objective-marker PORT fix, 43-mission DRIVEN table (claude/mc1-port, NOT FOR MAIN)

Result: DRIVEN WIN 2/43 (r8) -> 4/43 (r9): mc1_0103, mc1_0501 (still WIN), mc1_0104 and mc1_0201 (new). mc1dm_05 also reaches engine PASS on its primary (5 secondaries FAIL; not counted as WIN). WIN = engine MISSION_VERDICT PASS with 0 failed, read from the game log; the harness line says ERROR on every mission because run_smoke rc=1 (content_error, r8 finding 1). FORCED never counts. Undriven, plain and LOSS: NOT RUN this round.
Proof [09a3f8afdf, E:/mc2-live/proofs/862-mc1-objective-driver-r9-1221/play-driven-B1.log + play-driven-B2.log + play-driven-B3.log (game logs under evidence-driven-B*/port-09a3f8af/smoke/), MEASURED]. Before = r8 [1f31aa3eb7, E:/mc2-live/proofs/862-mc1-objective-driver-r8-1221/play-driven-B1..B3.log, MEASURED].
Isolation: the r9 conversion differs from the r8-equivalent baseline (815c6c7d0a) only in objective DisplayMarker/MarkerX/MarkerY lines of .fit files: every .abl, .abi, .pak and .drive.json is byte-identical, and the drive routes equal r8's drive-route.json. Game code is unchanged (1f31aa3eb7..09a3f8afdf touches only tools/mc1_convert and its test).

## PORT root cause fixed: objective markers
- MC1 shows an objective on the map only through the ABL `setObjectivePos(i, x, y, z)`. The converter (`objectives.static_markers`) took a marker only from the form "after a literal getTerrainObjectPartID" and scanned only the includes. It dropped the 93 literal-coordinate calls (e.g. mission 2_1 `setObjectivePos(0,4650.0,-2400.0,0.0)`) and the literal calls in the mission module itself (0102, 0103, 0104, 0202, dm_08).
- Fix: literal coordinates win; the mission module is scanned before its includes; `getObjectPosition(<literal unit id>)` (a unit that moves) clears the anchor instead of reusing a stale one.
- Markers: 48 -> 73 of 114 objectives; 17 missions gain at least one.
- Player effect: those objectives now have a map marker, as in MC1.
- Driver effect: the auto-driver walks to `destination->MarkerX/Y` (code/mission_update_test.cpp:411) every 2 s (:390). For an unmarked objective that is world 0,0, so in r8 23/43 lances spent the second half within 600 units of the origin. With the fix, 0104, 0201, 0202, 0301, 0302, 0507, dm_05, dm_10 and dm_11 leave the origin (fraction 0.9-1.0 -> 0.00-0.01).
- Tests: scripts/tests/test_mc1_convert_objectives_parts.py::test_static_markers_literal_and_unit_forms (+ the converter tests objectives_parts, emit, drive, campaign_emit: 26 passed, 3 skipped).

## (a) PORT checks for 0101, 0201, 0203
- 0201: the objective works. The ABL condition `mc1IsWithinArea(PLAYER_FORCE,(4925,-2500),75) AND NOT mc1InHotSpot(CLAN_FORCE,...)` plus the HunchbackIIC escortee alive is present and armed. The escortee does move: MOVER id 524 follows the lance; r8's "escortee never moves" was wrong. The lance sat at 0,0 because the objective had no marker (PORT, fixed). r9: PASS 1/0/0 at 175.71 s.
- 0101: all 4 markers present before and after. Obj 0 needs two scripted buildings dead (cells 148,190 and 145,187; `isDead(getTerrainObjectPartID(..))`). The lance parks ~320 units from the marker. The driver only fights contacts and never targets structures: DRIVER.
- 0203: "Destroy the Convoy" = `mc1NumDead(ClanStar(1)) >= 7`, armed in the ABL. MC1 itself has no setObjectivePos for it, so a player gets no marker in MC1 either (nothing to port). The driver walks to 0,0: DRIVER.

## 43 missions: DRIVEN r8 -> r9, tagged
Columns: r8 verdict passed/failed/pending | r9 verdict | r9 time s | r9 enemies/reacted/destroyed | marked objectives r8 -> r9 | fraction of the second half the lance spent within 600 of 0,0 (r8 -> r9) | tag + evidence.
Tags: PORT 9 (all fixed by this change), DRIVER 30, works 2 (0103, 0501), UNTRACED 2 (0206, 0304: capture objectives FAIL early at 63 s and 258 s; PORT suspect).

| stem | r8 | r9 | time | e/r/d | markers | origin | tag |
|---|---|---|---|---|---|---|---|
| mc1_0101 | TIMEOUT 0/0/4 | TIMEOUT 0/0/4 | 1800.02 | 17/5/4 | 4/4 -> 4/4 | 0.00 -> 0.00 | DRIVER: obj 0 needs two scripted buildings (cells 148,190 + 145,187) dead; lance parks ~320 from the marker, the driver targets contacts, never structures |
| mc1_0102 | TIMEOUT 0/0/3 | TIMEOUT 0/0/3 | 1800.02 | 16/8/1 | 2/3 -> 3/3 | 0.00 -> 0.00 | DRIVER: lance reaches the marker/route but the scripted condition is not met |
| mc1_0103 | PASS 2/0/0 | PASS 2/0/0 | 16.93 | 18/5/1 | 0/2 -> 1/2 | 0.00 -> 0.00 | works (WIN) |
| mc1_0104 | TIMEOUT 1/0/2 | PASS 3/0/0 | 168.41 | 24/9/16 | 1/3 -> 2/3 | 0.90 -> 0.00 | PORT (fixed r9): converter dropped the MC1 static objective marker; driver walked to 0,0 |
| mc1_0105 | TIMEOUT 0/0/1 | TIMEOUT 0/0/1 | 1800.02 | 32/1/0 | 0/1 -> 0/1 | 1.00 -> 1.00 | DRIVER: unmarked objective (MC1 has no static marker), driver walks to 0,0 (origin 1.00) |
| mc1_0106 | TIMEOUT 0/0/1 | TIMEOUT 0/0/1 | 1800.02 | 28/16/6 | 0/1 -> 0/1 | 0.99 -> 0.98 | DRIVER: unmarked objective (MC1 has no static marker), driver walks to 0,0 (origin 0.98) |
| mc1_0201 | TIMEOUT 0/0/1 | PASS 1/0/0 | 175.71 | 56/8/12 | 0/1 -> 1/1 | 1.00 -> 0.00 | PORT (fixed r9): converter dropped setObjectivePos(0,4650,-2400); driver walked to 0,0 (r8 origin 1.00). Escortee does move (MOVER id 524 follows the lance) |
| mc1_0202 | TIMEOUT 0/0/2 | TIMEOUT 0/0/2 | 1800.02 | 42/6/9 | 0/2 -> 2/2 | 1.00 -> 0.00 | PORT (fixed r9: marker 0/2->2/2, origin 1.00->0.00) then DRIVER: condition not met |
| mc1_0203 | TIMEOUT 0/0/1 | TIMEOUT 0/0/1 | 1800.02 | 53/29/14 | 0/1 -> 0/1 | 0.99 -> 0.99 | DRIVER: 'Destroy the Convoy' = mc1NumDead(ClanStar(1)) >= 7 is armed in the ABL; MC1 has no marker, the driver walks to MarkerX/Y 0,0 (mission_update_test.cpp:411) |
| mc1_0204 | FAIL 0/1/0 | FAIL 0/1/0 | 900.00 | 36/24/29 | 1/1 -> 1/1 | 0.00 -> 0.00 | DRIVER: time-limited objective not met before the MC1 timer |
| mc1_0205 | TIMEOUT 0/0/1 | TIMEOUT 0/0/1 | 1800.02 | 24/4/10 | 0/1 -> 0/1 | 0.00 -> 0.00 | DRIVER: moving train car outruns the lance (r8 finding 3) |
| mc1_0206 | FAIL 0/2/0 | FAIL 0/2/0 | 63.07 | 27/5/3 | 1/2 -> 1/2 | 0.00 -> 0.00 | UNTRACED (PORT suspect): both objectives FAIL at 63 s: HQ damage > 99 or mc1IsDeadOrFled(PLAYER_FORCE) fires early |
| mc1_0301 | TIMEOUT 0/0/3 | TIMEOUT 0/0/3 | 1800.02 | 23/14/6 | 1/3 -> 2/3 | 0.97 -> 0.00 | PORT (fixed r9: marker 1/3->2/3, origin 0.97->0.00) then DRIVER: condition not met |
| mc1_0302 | TIMEOUT 0/0/2 | TIMEOUT 0/0/2 | 1800.02 | 27/8/3 | 0/2 -> 1/2 | 1.00 -> 0.00 | PORT (fixed r9: marker 0/2->1/2, origin 1.00->0.00) then DRIVER: condition not met |
| mc1_0303 | TIMEOUT 0/0/2 | TIMEOUT 0/0/2 | 1800.02 | 27/1/1 | 0/2 -> 0/2 | 1.00 -> 1.00 | DRIVER: unmarked objective (MC1 has no static marker), driver walks to 0,0 (origin 1.00) |
| mc1_0304 | FAIL 0/1/2 | FAIL 0/1/2 | 258.73 | 41/23/3 | 1/3 -> 1/3 | 0.00 -> 0.00 | UNTRACED (PORT suspect): capture objective FAILs at 258 s |
| mc1_0305 | TIMEOUT 0/0/4 | TIMEOUT 0/0/4 | 1800.02 | 30/11/0 | 1/4 -> 1/4 | 0.00 -> 0.00 | DRIVER: lance reaches the marker/route but the scripted condition is not met |
| mc1_0306 | TIMEOUT 1/0/2 | TIMEOUT 0/0/3 | 1800.02 | 32/15/5 | 3/3 -> 3/3 | 0.00 -> 0.00 | DRIVER: lance reaches the marker/route but the scripted condition is not met |
| mc1_0401 | TIMEOUT 1/0/1 | TIMEOUT 1/0/1 | 1800.02 | 47/3/0 | 1/2 -> 2/2 | 0.00 -> 0.00 | DRIVER: lance reaches the marker/route but the scripted condition is not met |
| mc1_0402 | TIMEOUT 0/0/2 | TIMEOUT 0/0/2 | 1800.02 | 32/22/9 | 0/2 -> 0/2 | 1.00 -> 1.00 | DRIVER: unmarked objective (MC1 has no static marker), driver walks to 0,0 (origin 1.00) |
| mc1_0403 | TIMEOUT 0/0/3 | TIMEOUT 0/0/3 | 1800.02 | 41/22/20 | 1/3 -> 1/3 | 0.00 -> 0.00 | DRIVER: lance reaches the marker/route but the scripted condition is not met |
| mc1_0404 | TIMEOUT 0/0/3 | TIMEOUT 0/0/3 | 1800.02 | 36/5/0 | 1/3 -> 1/3 | 0.00 -> 0.00 | DRIVER: lance reaches the marker/route but the scripted condition is not met |
| mc1_0405 | TIMEOUT 0/0/1 | TIMEOUT 0/0/1 | 1800.02 | 18/0/0 | 0/1 -> 0/1 | 0.00 -> 0.00 | DRIVER: lance reaches the marker/route but the scripted condition is not met |
| mc1_0406 | TIMEOUT 0/0/3 | TIMEOUT 0/0/3 | 1800.02 | 54/7/15 | 3/3 -> 3/3 | 0.00 -> 0.00 | DRIVER: lance reaches the marker/route but the scripted condition is not met |
| mc1_0501 | PASS 1/0/0 | PASS 1/0/0 | 170.51 | 22/5/3 | 0/1 -> 0/1 | 1.00 -> 1.00 | works (WIN) |
| mc1_0502 | FAIL 0/1/0 | FAIL 0/1/0 | 900.00 | 8/1/0 | 0/1 -> 0/1 | 0.00 -> 0.00 | DRIVER: time-limited objective not met before the MC1 timer |
| mc1_0503 | TIMEOUT 0/0/3 | TIMEOUT 0/0/3 | 1800.02 | 50/6/3 | 3/3 -> 3/3 | 0.00 -> 0.00 | DRIVER: lance reaches the marker/route but the scripted condition is not met |
| mc1_0504 | TIMEOUT 0/1/2 | TIMEOUT 0/1/2 | 1800.02 | 41/1/3 | 1/3 -> 1/3 | 0.94 -> 0.94 | DRIVER: unmarked objective (MC1 has no static marker), driver walks to 0,0 (origin 0.94) |
| mc1_0505 | FAIL 0/2/0 | FAIL 0/2/0 | 1200.03 | 55/19/9 | 0/2 -> 1/2 | 1.00 -> 1.00 | DRIVER: unmarked objective (MC1 has no static marker), driver walks to 0,0 (origin 1.00) |
| mc1_0506 | TIMEOUT 0/0/1 | TIMEOUT 0/0/1 | 1800.02 | 29/16/1 | 0/1 -> 0/1 | 1.00 -> 1.00 | DRIVER: unmarked objective (MC1 has no static marker), driver walks to 0,0 (origin 1.00) |
| mc1_0507 | TIMEOUT 0/0/4 | TIMEOUT 0/0/4 | 1800.02 | 41/9/1 | 0/4 -> 4/4 | 1.00 -> 0.01 | PORT (fixed r9: marker 0/4->4/4, origin 1.00->0.01) then DRIVER: condition not met |
| mc1dm_01 | TIMEOUT 0/0/3 | TIMEOUT 0/0/3 | 1800.02 | 38/0/6 | 2/3 -> 2/3 | 0.00 -> 0.00 | DRIVER: lance reaches the marker/route but the scripted condition is not met |
| mc1dm_02 | TIMEOUT 0/0/3 | TIMEOUT 0/0/3 | 1800.02 | 19/1/1 | 3/3 -> 3/3 | 0.00 -> 0.00 | DRIVER: lance reaches the marker/route but the scripted condition is not met |
| mc1dm_03 | TIMEOUT 0/0/4 | TIMEOUT 0/0/4 | 1800.02 | 24/9/4 | 1/4 -> 2/4 | 0.52 -> 0.52 | DRIVER: unmarked objective (MC1 has no static marker), driver walks to 0,0 (origin 0.52) |
| mc1dm_04 | TIMEOUT 0/0/3 | TIMEOUT 1/0/2 | 1800.02 | 30/14/11 | 0/3 -> 1/3 | 1.00 -> 0.92 | DRIVER: unmarked objective (MC1 has no static marker), driver walks to 0,0 (origin 0.92) |
| mc1dm_05 | FAIL 0/6/0 | PASS 1/5/0 | 201.38 | 29/7/0 | 1/6 -> 5/6 | 0.95 -> 0.00 | PORT (fixed r9: marker 1/6->5/6, origin 0.95->0.00): engine PASS on the primary at 201 s; 5 secondaries FAIL (DRIVER: not driven) |
| mc1dm_06 | TIMEOUT 0/0/3 | TIMEOUT 0/0/3 | 1800.02 | 16/0/0 | 0/3 -> 0/3 | 1.00 -> 1.00 | DRIVER: unmarked objective (MC1 has no static marker), driver walks to 0,0 (origin 1.00) |
| mc1dm_07 | TIMEOUT 0/6/0 | TIMEOUT 0/6/0 | 1800.02 | 35/12/0 | 6/6 -> 6/6 | 0.00 -> 0.00 | DRIVER: lance reaches the marker/route but the scripted condition is not met |
| mc1dm_08 | TIMEOUT 0/0/4 | TIMEOUT 0/0/4 | 1800.02 | 31/17/6 | 2/4 -> 3/4 | 0.67 -> 0.69 | DRIVER: unmarked objective (MC1 has no static marker), driver walks to 0,0 (origin 0.69) |
| mc1dm_09 | TIMEOUT 0/0/3 | TIMEOUT 0/0/3 | 1800.02 | 46/8/13 | 2/3 -> 2/3 | 0.00 -> 0.00 | DRIVER: lance reaches the marker/route but the scripted condition is not met |
| mc1dm_10 | FAIL 0/1/5 | TIMEOUT 0/0/6 | 1800.02 | 52/6/2 | 4/6 -> 6/6 | 1.00 -> 0.00 | PORT (fixed r9: marker 4/6->6/6, origin 1.00->0.00) then DRIVER: condition not met |
| mc1dm_11 | FAIL 0/1/0 | FAIL 0/1/0 | 1500.02 | 51/24/8 | 0/1 -> 1/1 | 0.97 -> 0.00 | PORT (fixed r9: marker 0/1->1/1, origin 0.97->0.00) then DRIVER: condition not met |
| mc1dm_12 | TIMEOUT 0/0/4 | TIMEOUT 0/0/4 | 1800.02 | 23/4/0 | 2/4 -> 3/4 | 1.00 -> 1.00 | DRIVER: unmarked objective (MC1 has no static marker), driver walks to 0,0 (origin 1.00) |

## Next (DRIVER, test tool only; a real player is not affected)
1. The auto-driver must not walk to MarkerX/Y for an objective without DisplayMarker. It should follow the route walker or the group targets instead. This is 14 missions with origin fraction >= 0.5 in r9 (0105, 0106, 0203, 0303, 0402, 0501, 0504, 0505, 0506, dm_03, dm_04, dm_06, dm_08, dm_12). Engine change in code/mission_update_test.cpp:411; keep 0501, which wins at the origin.
2. Scripted structure kills (`isDead(getTerrainObjectPartID)`, e.g. 0101): the driver never fires at buildings.
3. Time-limited objectives (0204, 0502 at 900 s; 0505 1200 s; dm_11 1500 s) and the 0205 moving car.
Lane 339 (owner pack) re-queue from this table: no (4/43).
