# Modern Tree Pack v1

Asset mod: replaces three broadleaf tree families and one crane with modern GLB assets cooked through the static asset pipeline (LOD manifests, cooked textures, byte-identical install/uninstall).
Full details and pipeline provenance: `docs/README.md` and `cook_report.json`. Activate it as an add-on in the mod rows of the Game Rules screen (New Campaign), or with `MC2_ACTIVE_MOD=modern-tree-pack-v1` (or `MC2_MOD_DEPS=<abs path>`).

> **STATUS: SOURCE-ONLY, NOT READY TO USE (mod-proofs-3, 2026-12-08).** This folder holds the pack's build recipe only. Its cooked meshes (`data/model_overrides/cooked/*.glb`) are not in the repository (git-ignored) and the third-party source models they are cooked from (`--asset-root`, the Broadleaf GLTF upload) are not in the repository either, so the pack cannot be rebuilt from a clone and the `models.json` here points at files that do not exist. Do not ship or activate it as is. For a tree mod that works from a clone, follow `docs/howto/add-a-tree.md`.
