# Empty triangles at model load (issue 1226)

Every `TG_TypeMultiShape` load counts triangles with two equal corner numbers or two corners at
bit-identical positions in the same shape node. The census is behind the existing debug settings
`MC2_DIAG_VERBOSE=1` (or `MC2_DEBUG_STATE_DUMP=1`), default off, and emits one line per model plus
one summary line per kind:

```
[EMPTY_TRIS v1] event=model kind=tree model=<name> triangles=<n> empty=<m>
[EMPTY_TRIS v1] summary kind=tree models=<n> triangles=<t> empty=<e>
```

## Stock tree precheck (orchestrator 2026-12-26)

| kind | triangles | empty | share |
|---|---:|---:|---:|
| tree | 363772 | 176951 | 48.64 % |

## mc2_01 and mc2_24 game starts

The per-mission tables and ten worst models below are produced by one game start per mission with
`MC2_DIAG_VERBOSE=1` and the `[EMPTY_TRIS v1]` lines above. This worker could not launch the game;
the loader instrumentation and the tree draw-list filter are committed for the acceptance run.

| kind | triangles | empty | share |
|---|---:|---:|---:|
| mech | pending run | pending run | pending run |
| vehicle | pending run | pending run | pending run |
| building | pending run | pending run | pending run |
| prop | pending run | pending run | pending run |
| tree | pending run | pending run | pending run |

Ten worst models: pending the same runs.
