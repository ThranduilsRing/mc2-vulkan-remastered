# MC2 Vulkan remaster: project rules

MechCommander 2 engine port: Vulkan-only renderer, PBR terrain, shadows, ImGui UI, mod support.
Standing goal (owner 12-02, do not remove): approach the theoretical maximum frame rate; ask "what would it take" against the hardware floor, never "not reachable".

## Integration and tools
- Integration branch is `origin/main` (name in `A:/Games/mc2-ops/INTEGRATION_REF`). Lanes branch from it; merges push to it.
- Run tools (`tools/box_run.py`, `lane_slot.py`, `lane_merge.py`) from `A:/Games/mc2-maintools`, a worktree kept at origin/main. `A:/Games/mc2-main` is parked on an old branch: not main, not a source of tools.
- Lane rules for every agent and model: `A:/Games/mc2-ops/lane-rules.md` (current text only; merge policy `lane-rules-merge.md`, procedure `.claude/agents/mc2-merge.md`; authority, WIP and intake `OPERATING-MODEL.md`). Model choices live in operational config (OPERATING-MODEL section 6; MEMORY STANDING: Sonnet implements and merges, GLM 5.4 reviews, Opus only owner-named or RCA-CRASH).

## Invariants
- One writer per worktree. Lanes commit locally on their own branch, stage by explicit path, never push; merges push. Never touch `README.md`.
- Vulkan only (the GL backend is gone). Features ship ON; an `MC2_*` gate is a temporary kill-switch (`docs/flags.auto.yaml`).
- Never trade looks for speed unless the owner agrees: optimize first, win looks back on the fast path.
- Proof: SLIM PROOF, lane-rules §7 (offline first; a game run only for what pixels or runtime alone can show). Visual change: open the montage yourself. "Delivered" = rendering in the owner's install.
- The owner's installs (`A:/Games/mc2-opengl/`, golden `mc2-win64-v0.4c/`) are never overwritten or deployed to while the owner plays.

## Build and deploy
```bash
py -3 scripts/ninja_build.py                      # dev build (fresh tree: py -3 scripts/configure_ninja.py)
py -3 tools/lane_slot.py acquire --branch <name>  # lane worktree slot; release <slot> when done
py -3 scripts/deploy_payload.py <install> --ninja --allow-new-target
```
ORDER: git commit -> ninja_build.py -> deploy_payload.py (exe sha must equal HEAD). DON'T build, then commit, then deploy.

## Where things are
`docs/README.md` index, `docs/tier1_env_vars.md`, `docs/known_issues.md`, `docs/cxx17-coding-rules.md`, `docs/repo-intel.md`, `docs/CONTRIBUTING.md` ("Before you merge"), `docs/merge-queue-v2.md`.
Code: C++23, RelWithDebInfo, no emoji in code or logs.
