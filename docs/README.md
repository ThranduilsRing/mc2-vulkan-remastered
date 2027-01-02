<!-- doc-status: current | reviewed:2026-12-31 -->
# Docs Index

## Start here

- [../AGENTS.md](../AGENTS.md) — first page for AI helpers
- [SOURCE-MAP.md](SOURCE-MAP.md) — which folder holds what
- [STARTER-GUIDE.md](STARTER-GUIDE.md) — install and play
- [../README.md](../README.md) — project overview and the "Dependencies" table (the one place versions are listed)
- [BUILD-WIN.md](BUILD-WIN.md) — build, deploy, first smoke test (Windows)
- [linux-build.md](linux-build.md) — native Linux build and test ratchet
- [macos-build.md](macos-build.md) — native macOS build (Apple Silicon only)
- [CONTRIBUTING.md](CONTRIBUTING.md) — branch/PR flow, mandatory build config, "Before you merge"

## For modders

- [modding-guide.md](modding-guide.md), [modding-effects.md](modding-effects.md), [modding-animations.md](modding-animations.md), [modding-weapons.md](modding-weapons.md)
- [asset-pipeline.md](asset-pipeline.md), [content-pipeline.md](content-pipeline.md) — importing/replacing models, cook contract, packages
- [GLOSSARY.md](GLOSSARY.md)

## Engine reference

- [techniques/INDEX.md](techniques/INDEX.md) — every GPU pass name, its group, file:line, shaders and switch; one page per technique group
- [tier1_env_vars.md](tier1_env_vars.md) — every `MC2_*` gate: defaults, polarity, the add-a-gate checklist
- [cxx17-coding-rules.md](cxx17-coding-rules.md) — C++23 feature and style rules
- [disciplines.md](disciplines.md) — process disciplines
- [known_issues.md](known_issues.md)
- [game-rules.md](game-rules.md) — the Game Rules and how the harness refuses non-default runs
- [deploy-isolation.md](deploy-isolation.md) — hardlinked deploy dirs
- [architecture.md](architecture.md), [render-pipeline-map.md](render-pipeline-map.md)
- [render-contract.md](render-contract.md), [renderpass-contract-spec.md](renderpass-contract-spec.md), [render-binding-registry.md](render-binding-registry.md)
- [amd-driver-rules.md](amd-driver-rules.md), [hzb-depth-convention.md](hzb-depth-convention.md), [data-provenance.md](data-provenance.md)

## Tooling

- [merge-queue-v2.md](merge-queue-v2.md) — merge queue design
- [release-checklist.md](release-checklist.md), [RELEASE-PROCESS.md](RELEASE-PROCESS.md) — release gate and runbook
- [tracy-harness.md](tracy-harness.md) — Tracy capture/compare/baseline/regress
- [visual-verify.md](visual-verify.md) — region-level visual verification against blessed goldens
- [game-auto-tools.md](game-auto-tools.md), [gameplay-driver.md](gameplay-driver.md), [verify-primitive.md](verify-primitive.md)
- [perf-budget.md](perf-budget.md), [mcp-render-state.md](mcp-render-state.md), [debug_state_schema.md](debug_state_schema.md)

Other pages in this folder are design notes and recon reports; list the folder to find them.
Removed history (plans, archive, cleanup notes) is kept in the local git tag `docs-history-1231` on the maintainer machine.
