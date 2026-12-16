# Lane 170 draft (MC1 branch only)

LRMStack (component 120 x2) and Rbunker (143 x2) each pay 2000 RP on
player capture or destruction. The fallback ratio is 1000 RP per component,
a port policy rather than an MC1 valuation. Static ABL paid flags prevent
repeat payouts and participate in script save state. Only MIS0101 gets polling.

Explicit MC2 audio IDs, verified in stock missions/misconst.abi:

| MC1 symbol | MC2 ID |
| --- | --- |
| BETTY_CANNOT_COMP_OBJ | 3 |
| BETTY_OBJECTIVE_COMPLETE | 4 |
| OBJECTIVE_SUCCESS_MUSIC | 10 |
| VICTORY_MUSIC | 8 |
| DEFEAT_MUSIC | 9 |

The source already used symbolic names; this pins the verified mapping rather
than claiming the old sounds were demonstrated wrong.

setRevealed(enable, radius, position) now uses the player sensor probe in
single-player mode. MIS0101 passes (1, 200.0, aPoint) at (-268, 1588).
Stock probe range and lifetime replace the permanent MC1 radius reveal.
This approximation requires laptop review. No new visibility system is added.

Validation: 169 converter tests and 44 subtests passed; MIS0101 converted
with the existing 25 crowded-object warnings. engine NOT BUILT. Generated ABL
has not been compiled by the engine. No game was run. Verify cache payouts,
save/reload after payout, lookout visibility and audible completion on laptop.
