#!/usr/bin/env python3
"""Track the CINEMA1 star map through a frame sequence: detect the white system dots and fit px = tx + s*x, py = ty - s*y
(x,y = Sarna light-year coordinates, y up) per frame, seeded from a known frame and propagated both ways.
usage: map_track.py frames_dir labels.csv out.json [seed_index=1-based] [seed 's,tx,ty']
Frames are 1280x720 SeedVR2 outputs (any NNN.png or in_NNNNNN.png)."""
import csv, json, sys, glob, os
import numpy as np, cv2

def canon_points(csv_path):
    pts = {}
    for r in csv.DictReader(open(csv_path, encoding="utf-8")):
        if not r["sarna_xy_ly"] or ":" not in r["sarna_xy_ly"] or ".." in r["sarna_xy_ly"]: continue
        x, y = map(float, r["sarna_xy_ly"].split(":"))
        pts[r["canonical"] if r["canonical"] else r["read_from_frame"]] = (x, y)
    return pts

def detect_dots(img):
    b, g, r = [img[..., i].astype(int) for i in range(3)]
    mx = np.maximum(np.maximum(r, g), b); mn = np.minimum(np.minimum(r, g), b)
    m = ((mn > 185) & (mx - mn < 28)).astype(np.uint8)
    m = cv2.morphologyEx(m, cv2.MORPH_OPEN, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (5, 5)))
    n, lab, st, cen = cv2.connectedComponentsWithStats(m)
    out = []
    for i in range(1, n):
        x, y, w, h, a = st[i]
        if 8 <= w <= 26 and 8 <= h <= 26 and 0.7 < w / h < 1.4 and a > 0.6 * w * h * 0.785 and y < 650:
            out.append(cen[i])
    return np.array(out)

def fit(pts_ly, dots, T, iters=4, rad=(14, 8, 5, 4)):
    s, tx, ty = T
    P = np.array(list(pts_ly.values()))
    for it in range(iters):
        pred = np.stack([tx + s * P[:, 0], ty - s * P[:, 1]], 1)
        d = np.linalg.norm(pred[:, None, :] - dots[None, :, :], axis=2)
        j = d.argmin(1); dm = d[np.arange(len(P)), j]
        ok = dm < rad[min(it, len(rad) - 1)]
        if ok.sum() < 6: break
        A = np.zeros((2 * ok.sum(), 3)); bvec = np.zeros(2 * ok.sum())
        Pk = P[ok]; Dk = dots[j[ok]]
        A[0::2] = np.stack([Pk[:, 0], np.ones(len(Pk)), np.zeros(len(Pk))], 1); bvec[0::2] = Dk[:, 0]
        A[1::2] = np.stack([-Pk[:, 1], np.zeros(len(Pk)), np.ones(len(Pk))], 1); bvec[1::2] = Dk[:, 1]
        sol, *_ = np.linalg.lstsq(A, bvec, rcond=None)
        s, tx, ty = sol
    pred = np.stack([tx + s * P[:, 0], ty - s * P[:, 1]], 1)
    d = np.linalg.norm(pred[:, None, :] - dots[None, :, :], axis=2).min(1)
    return (float(s), float(tx), float(ty)), int((d < 4).sum()), float(np.median(d[d < 6])) if (d < 6).any() else 99.0

def main():
    fdir, csvp, outp = sys.argv[1:4]
    seed = int(sys.argv[4]) if len(sys.argv) > 4 else 1
    T0 = tuple(map(float, sys.argv[5].split(","))) if len(sys.argv) > 5 else (8.0, 790.0, 181.0)
    files = sorted(glob.glob(os.path.join(fdir, "*.png")))
    pts = canon_points(csvp); res = {}
    def run(order, T):
        for i in order:
            img = cv2.imread(files[i]); dots = detect_dots(img)
            T, n, med = fit(pts, dots, T)
            res[i] = dict(file=os.path.basename(files[i]), s=T[0], tx=T[1], ty=T[2], inliers=n, med_err=med, dots=len(dots))
    run(range(seed - 1, len(files)), T0)
    run(range(seed - 2, -1, -1), (res[seed - 1]["s"], res[seed - 1]["tx"], res[seed - 1]["ty"]))
    json.dump([res[i] for i in sorted(res)], open(outp, "w"), indent=1)
    for i in sorted(res)[::5]: print(i + 1, {k: (round(v, 2) if isinstance(v, float) else v) for k, v in res[i].items() if k != "file"})

if __name__ == "__main__":
    main()
