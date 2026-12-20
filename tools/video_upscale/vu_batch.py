#!/usr/bin/env python3
"""Resumable HD movie batch (SeedVR2 7B fp8, 4x, capped 2560x1440) -> VP9/Opus WebM, one clip per job.
Runs on the vast box. Each GPU runs one worker; workers pull clips from one ordered queue (mkdir locks).
  vu_batch.py plan                 write queue.json + mark owner exclusions in the manifest
  vu_batch.py worker --gpu N       process pending clips until none are left
  vu_batch.py merge                merge manifest/*.json into manifest.json + SHA256SUMS
A clip is done when manifest/<stem>.json says status=done and the output .webm exists. The .webm is written to
work/<stem>/ first, verified (frame count, duration, audio, A/V length), then renamed into hd/data/movies/.
usage env: VU_ROOT (default /workspace/vu1)."""
import argparse, hashlib, json, os, shutil, subprocess, sys, time, glob
from pathlib import Path

ROOT = Path(os.environ.get("VU_ROOT", "/workspace/vu1"))
SRC = ROOT / "src/data/movies"
OUT = ROOT / "hd/data/movies"
MAN = ROOT / "manifest"; LOCKS = ROOT / "locks"; WORK = ROOT / "work"; QC = ROOT / "qc"; LOGS = ROOT / "logs"
PY = str(ROOT / "venv/bin/python")
DIT = "seedvr2_ema_7b_fp8_e4m3fn_mixed_block35_fp16.safetensors"
CRF = 22
MAXW, MAXH = 2560, 1440
SETTINGS = dict(model="SeedVR2 7B " + DIT, seed=42, batch_size=5, chunk_size=100, temporal_overlap=5, blocks_to_swap=24,
                vae_tile=512, vae_overlap=64, color_correction="lab", scale="4x capped 2560x1440", codec=f"libvpx-vp9 crf{CRF} + opus 96k")

EXCLUDE_PILOT_SIZE = (76, 53)          # owner 2026-12-05: pilot portraits keep their .bik
EXCLUDE_STEM = {"CREDITS": "excluded: kept as is (26 frames over 130 s)",
                "STANDIN": "excluded: silent emblem placeholder, pending owner"}

def sh(cmd, **kw):
    # background-launch: allow rented Linux GPU upscale host only (ffmpeg/SeedVR2); never run on the PC, never the game
    return subprocess.run(cmd, check=True, capture_output=True, text=True, **kw).stdout

def sha256(p):
    h = hashlib.sha256()
    with open(p, "rb") as f:
        for b in iter(lambda: f.read(1 << 20), b""): h.update(b)
    return h.hexdigest()

def stage_of(x):
    w, h = x["w"], x["h"]
    if (w, h) == (320, 180): return 1, 0
    if (w, h) == (320, 240): return 1, 1
    if (w, h) == (256, 256): return 1, 2
    if (w, h) == (128, 72): return 2, 0
    return 3, 0  # 640x360 CG, PLANET, tangoend

def target(w, h):
    s = min(4.0, MAXW / w, MAXH / h)
    return (int(w * s) // 2 * 2, int(h * s) // 2 * 2)

def stem(name): return name.rsplit(".", 1)[0]

def mpath(st): return MAN / (st + ".json")

def load_m(st):
    p = mpath(st)
    return json.load(open(p)) if p.exists() else None

def save_m(st, d):
    tmp = str(mpath(st)) + ".tmp"; json.dump(d, open(tmp, "w"), indent=1); os.replace(tmp, mpath(st))

def pid_alive(pid):
    if os.name == "nt":  # os.kill(pid, 0) would terminate the process on Windows
        import ctypes
        h = ctypes.windll.kernel32.OpenProcess(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION
        if h: ctypes.windll.kernel32.CloseHandle(h)
        return bool(h)
    try: os.kill(pid, 0)  # background-launch: allow POSIX-only branch (nt returned above); standalone Linux box script cannot import smoke_lib
    except ProcessLookupError: return False
    except PermissionError: return True
    except OSError: return False
    return True

def lock_owner_alive(st):
    """True when the lock for st names a live worker pid. A lock with no readable pid is a legacy/abandoned lock."""
    try: return pid_alive(int((LOCKS / st / "owner").read_text().strip()))
    except (OSError, ValueError): return False

def reset_failed(st):
    """Retry planning: drop a failed manifest and its lock, unless a live worker still owns the lock."""
    if lock_owner_alive(st): return False
    shutil.rmtree(LOCKS / st, ignore_errors=True)
    mpath(st).unlink(missing_ok=True)
    return True

def plan():
    for d in (MAN, LOCKS, WORK, QC, LOGS, OUT): d.mkdir(parents=True, exist_ok=True)
    inv = json.load(open(ROOT / "inventory.json"))
    q = []
    for x in inv:
        st = stem(x["name"]); m = load_m(st)
        why = None
        if (x["w"], x["h"]) == EXCLUDE_PILOT_SIZE: why = "excluded: owner, pilot portrait"
        elif st in EXCLUDE_STEM: why = EXCLUDE_STEM[st]
        if why:
            save_m(st, dict(clip=x["name"], source_sha256=x["sha256"], frames=x["frames"], fps=x["r_fps"], size=[x["w"], x["h"]], status=why))
            continue
        if m and str(m.get("status", "")).startswith("failed") and reset_failed(st): print("reset failed clip", st)
        q.append(dict(x, stage=stage_of(x)))
    q.sort(key=lambda x: (x["stage"], -x["frames"]))
    json.dump(q, open(ROOT / "queue.json", "w"), indent=1)
    print("queued", len(q), "frames", sum(x["frames"] for x in q))

def probe(path, entries, sel="v:0"):
    o = sh(["ffprobe", "-v", "error", "-select_streams", sel, "-show_entries", entries, "-of", "json", str(path)])
    return json.loads(o)

def stream_len(path, kind):
    """Decoded length in seconds of the first v/a stream (last 'time=' of a null decode)."""
    r = subprocess.run(["ffmpeg", "-v", "error", "-nostats", "-progress", "pipe:1", "-i", str(path), "-map", f"0:{kind}:0", "-f", "null", "-"],
                       capture_output=True, text=True, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    t = None
    for ln in r.stdout.splitlines():
        if ln.startswith("out_time_us="):
            try: t = int(ln.split("=")[1]) / 1e6
            except ValueError: pass
    return t

def frames_in(path):
    r = probe(path, "stream=nb_read_frames", "v:0") if False else None
    o = sh(["ffprobe", "-v", "error", "-count_frames", "-select_streams", "v:0", "-show_entries", "stream=nb_read_frames", "-of", "csv=p=0", str(path)])
    return int(o.strip())

def has_audio(path):
    return bool(probe(path, "stream=codec_name", "a")["streams"])

def run_seedvr2(gpu, inp_mkv, outdir, res, log, vae_tile=512, blocks=24):
    env = dict(os.environ, PYTORCH_CUDA_ALLOC_CONF="expandable_segments:True")
    cmd = ["nice", "-n", "10", PY, "inference_cli.py", str(inp_mkv), "--output", str(outdir), "--output_format", "png", "--cuda_device", str(gpu),
           "--dit_model", DIT, "--model_dir", str(ROOT / "models/seedvr2"), "--resolution", str(res), "--batch_size", "5", "--seed", "42",
           "--chunk_size", "100", "--temporal_overlap", "5",
           "--blocks_to_swap", str(blocks), "--swap_io_components", "--dit_offload_device", "cpu", "--vae_offload_device", "cpu",
           "--vae_encode_tiled", "--vae_encode_tile_size", str(vae_tile), "--vae_encode_tile_overlap", "64",
           "--vae_decode_tiled", "--vae_decode_tile_size", str(vae_tile), "--vae_decode_tile_overlap", "64",
           "--color_correction", "lab", "--cache_dit", "--cache_vae"]
    with open(log, "ab") as lf:
        # background-launch: allow rented Linux GPU upscale host only (ffmpeg/SeedVR2); never run on the PC, never the game
        return subprocess.run(cmd, cwd=ROOT / "seedvr2", stdout=lf, stderr=subprocess.STDOUT, env=env, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0)).returncode

def contact_strip(src_frames, out_frames, tw, th, dest):
    from PIL import Image
    n = len(out_frames); idx = sorted({0, n // 2, n - 1})
    W = 640; H = int(W * th / tw)
    sheet = Image.new("RGB", (W * len(idx), H * 2))
    for i, k in enumerate(idx):
        a = Image.open(src_frames[k]).convert("RGB").resize((W, H), Image.BILINEAR)
        b = Image.open(out_frames[k]).convert("RGB").resize((W, H), Image.LANCZOS)
        sheet.paste(a, (i * W, 0)); sheet.paste(b, (i * W, H))
    sheet.save(dest)

def process(x, gpu):
    nm, st = x["name"], stem(x["name"])
    src = SRC / nm
    w, h, fps = x["w"], x["h"], x["r_fps"]
    tw, th = target(w, h)
    wd = WORK / st; shutil.rmtree(wd, ignore_errors=True); (wd / "src").mkdir(parents=True)
    log = LOGS / (st + ".log"); t0 = time.time()
    rec = dict(clip=nm, source_sha256=x["sha256"], frames=x["frames"], fps=fps, size=[w, h], target=[tw, th], settings=SETTINGS, gpu=gpu, status="running")
    save_m(st, rec)
    def fail(msg):
        rec.update(status="failed: " + msg); save_m(st, rec); shutil.rmtree(wd, ignore_errors=True); print(st, rec["status"], flush=True)
    sh(["ffmpeg", "-v", "error", "-y", "-i", str(src), "-fps_mode", "passthrough", str(wd / "src/%06d.png")])
    srcf = sorted((wd / "src").glob("*.png"))
    if len(srcf) != x["frames"]: return fail(f"decoded {len(srcf)} frames, inventory {x['frames']}")
    sh(["ffmpeg", "-v", "error", "-y", "-framerate", fps, "-i", str(wd / "src/%06d.png"), "-c:v", "ffv1", str(wd / "in.mkv")])
    res = min(tw, th)
    ok = False
    for vt, bl in ((256, 30), (512, 24)):  # 512/24 OOMs at chunk boundaries on 8 GB cards; 256/30 is as fast and reliable
        shutil.rmtree(wd / "sr", ignore_errors=True)
        rc = run_seedvr2(gpu, wd / "in.mkv", wd / "sr", res, log, vt, bl)
        outf = sorted(glob.glob(str(wd / "sr/**/*.png"), recursive=True))
        if rc == 0 and len(outf) == x["frames"]: ok = True; rec["settings_used"] = dict(vae_tile=vt, blocks_to_swap=bl, attempt=1 if vt == 256 else 2, first_attempt_failed=vt != 256); break
        print(st, "attempt failed rc", rc, "frames", len(outf), flush=True)
    if not ok: return fail("seedvr2 failed or frame count mismatch")
    t_sr = time.time() - t0
    part = wd / (st + ".part.webm")
    aud = has_audio(src)
    # frame names differ by CLI version: link them as a clean sequence
    (wd / "o").mkdir()
    for i, p in enumerate(outf): os.symlink(p, wd / "o" / f"{i:06d}.png")
    cmd = ["ffmpeg", "-v", "error", "-y", "-framerate", fps, "-i", str(wd / "o/%06d.png")]
    if aud: cmd += ["-i", str(src)]
    cmd += ["-map", "0:v"] + (["-map", "1:a:0"] if aud else [])
    cmd += ["-vf", f"scale={tw}:{th}:flags=lanczos,format=yuv420p", "-r", fps, "-c:v", "libvpx-vp9", "-crf", str(CRF), "-b:v", "0", "-row-mt", "1", "-deadline", "good",
            "-cpu-used", "2", "-threads", "8", "-colorspace", "smpte170m", "-color_primaries", "smpte170m", "-color_trc", "smpte170m"]
    if aud: cmd += ["-c:a", "libopus", "-b:a", "96k"]
    cmd += ["-f", "webm", str(part)]
    try: sh(cmd)
    except subprocess.CalledProcessError as e: return fail("encode: " + (e.stderr or "")[-200:])
    # verify
    chk = {}
    try:
        nf = frames_in(part); vd = stream_len(part, "v"); sd = stream_len(src, "v")
        chk.update(frames_out=nf, frames_src=x["frames"], video_len=vd, src_video_len=sd)
        okc = nf == x["frames"] and vd is not None and sd is not None and abs(vd - sd) <= 1.5 / (eval(fps.replace("/", "/")) if "/" in fps else float(fps))
        if aud:
            has_a = has_audio(part); ad = stream_len(part, "a"); sa = stream_len(src, "a")
            chk.update(audio=has_a, audio_len=ad, src_audio_len=sa)
            okc = okc and has_a and ad is not None and sa is not None and abs(ad - sa) <= 0.15
        pw = probe(part, "stream=width,height")["streams"][0]
        chk["out_size"] = [pw["width"], pw["height"]]; okc = okc and [pw["width"], pw["height"]] == [tw, th]
    except Exception as e:
        return fail("verify: " + repr(e))
    if not okc:
        rec["check"] = chk; return fail("verification failed " + json.dumps(chk))
    QC.mkdir(exist_ok=True)
    try: contact_strip(srcf, [Path(p) for p in outf], tw, th, QC / (st + ".png"))
    except Exception as e: chk["strip_error"] = repr(e)
    dest = OUT / (st + ".webm"); OUT.mkdir(parents=True, exist_ok=True)
    os.replace(part, dest)  # same filesystem: atomic
    rec.update(status="done", check=chk, output=str(dest.relative_to(ROOT / "hd")), output_sha256=sha256(dest), output_bytes=dest.stat().st_size,
               seconds_total=round(time.time() - t0, 1), seconds_seedvr2=round(t_sr, 1), s_per_frame=round(t_sr / x["frames"], 2))
    save_m(st, rec)
    shutil.rmtree(wd, ignore_errors=True)
    print(st, "done", rec["s_per_frame"], "s/frame", rec["output_bytes"], flush=True)

def free_gb():
    s = os.statvfs(ROOT); return s.f_bavail * s.f_frsize / 1e9

def worker(gpu):
    q = json.load(open(ROOT / "queue.json"))
    for x in q:
        st = stem(x["name"]); m = load_m(st)
        if m and m.get("status") == "done" and (OUT / (st + ".webm")).exists(): continue
        if m and str(m.get("status", "")).startswith("failed"): continue  # retry only on explicit re-plan
        try: os.mkdir(LOCKS / st)
        except FileExistsError: continue
        (LOCKS / st / "owner").write_text(str(os.getpid()))
        while free_gb() < 15: print("disk low, waiting", flush=True); time.sleep(60)
        try: process(x, gpu)
        except Exception as e:
            m = load_m(st) or {"clip": x["name"]}; m["status"] = "failed: " + repr(e)[:200]; save_m(st, m); print(st, "EXC", repr(e), flush=True)
        finally: shutil.rmtree(LOCKS / st, ignore_errors=True)  # release on completion; a failed manifest still blocks until re-plan
    print("worker", gpu, "queue empty", flush=True)

def merge():
    allm = [json.load(open(p)) for p in sorted(MAN.glob("*.json"))]
    # annotate retries seen in worker logs (workers started before settings_used existed)
    import re
    fails = {}
    for lg in LOGS.glob("worker*.log"):
        for ln in open(lg, errors="replace"):
            m = re.match(r"(\S+) attempt failed rc (\d+) frames (\d+)", ln)
            if m: fails.setdefault(m.group(1), []).append(dict(rc=int(m.group(2)), frames=int(m.group(3)), settings="vae_tile=512 blocks_to_swap=24 (OOM on first attempt)"))
    for m in allm:
        s = m["clip"].rsplit(".", 1)[0]
        if s in fails: m["failed_attempts"] = fails[s]; m.setdefault("settings_used", dict(vae_tile=256, blocks_to_swap=30, attempt=2, first_attempt_failed=True))
    json.dump(dict(settings=SETTINGS, clips=allm), open(ROOT / "manifest.json", "w"), indent=1)
    with open(ROOT / "hd/SHA256SUMS", "w") as f:
        for p in sorted(OUT.glob("*.webm")): f.write(f"{sha256(p)}  data/movies/{p.name}\n")
    import collections
    print(collections.Counter(m["status"].split(":")[0] if not m["status"].startswith("excluded") else "excluded" for m in allm), len(allm))

if __name__ == "__main__":
    ap = argparse.ArgumentParser(); ap.add_argument("cmd", choices=["plan", "worker", "merge"]); ap.add_argument("--gpu", type=int, default=0)
    a = ap.parse_args()
    {"plan": plan, "merge": merge}.get(a.cmd, lambda: worker(a.gpu))()
