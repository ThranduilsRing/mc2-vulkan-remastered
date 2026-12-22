# HD movies cook plan (RELEASE-04.2 closeout, 2026-12-18)

Status: zip NOT cut. No upscaled movie output exists, so this is the cook plan, not a package.

## Inventory (MEASURED by directory listing 2026-12-18)
| Location | Upscaled movies (.webm) |
|---|---|
| E:/mc2-live, F:/mc2-tmp, F:/mc2-proofs, F:/mc2-assets, F:/mc2-installs, A:/Games/mc2-ops | 0 found |

Source set: 247 stock .BIK files, 168 MB, in the remastered install `data/movies` (CREDITS and STANDIN excluded by `tools/video_upscale/vu_batch.py`; pilot portraits 76x53 keep their .bik).
Per-movie status: all of the 245 non-excluded clips are MISSING at target (2560x1440 cap).

## Why no hours were measured
- `vu_batch.py` runs SeedVR2 7B fp8 on CUDA (rented Linux box, venv under /workspace/vu1). The box is retired (owner 12-12).
- The PC has one AMD XTX (the NVIDIA 2070 is gone; `nvidia-smi` fails), so SeedVR2 fp8 cannot run here. A 10 s clip timing is NOT RUN.
- ffprobe is not on PATH on the PC, and the 12-05 `inventory.json` (frame counts per clip) was not found, so the frame total is not recomputed here.

## To unblock (owner decision, not a lane item)
1. Pick a host: a rented CUDA GPU (the old vast flow, `vu_run.sh`/`start_worker.sh`), or port the upscaler to ROCm or Vulkan for the XTX.
2. On that host run `vu_batch.py plan`, then time one 10 s clip; hours = clip_seconds_total / 10 * measured_s_per_10s.
3. Cook (owner estimate ~30 h), `vu_batch.py merge` writes manifest.json + SHA256SUMS; zip to E:/mc2-live/release/hd-movies-<sha>.zip (no .fst files; verify intro plays).
