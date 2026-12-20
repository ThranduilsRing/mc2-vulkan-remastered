#!/usr/bin/env python3
"""Re-letter the CINEMA1 star-map labels on SeedVR2 output frames (1280x720) with crisp canonical text.
 1. (once, on a reference frame) find the dark word boxes and match them to canon systems by dot position (Hungarian).
 2. per frame: use the tracked map transform (map_track.py json), erase the old glyphs (inpaint, only on pixels that are
    background/text, never on arrow/anchor/lower-third pixels) and draw the canonical name with a clean sans face.
usage: relabel_map.py frames_dir track.json labels.csv ref_index(1-based) out_dir [font.ttf] [--debug]"""
import csv, json, sys, glob, os
import numpy as np, cv2
from PIL import Image, ImageDraw, ImageFont
from scipy.optimize import linear_sum_assignment

FONT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "fonts", "LiberationSans-Regular.ttf")  # SIL OFL 1.1, Arial-metric; licence file beside it
TEXT_DARKEN = 0.75
TEXT_ALPHA = 225
SYN = {  # label text drawn on the map when it differs from the canonical page title
    "Terra Firma": "Terra Firma", "Van Diemen": "Van Diemen IV", "Tau Ceti": "New Earth", "Carver": None,
    "Xi Ursae Majoris": "Alula Australis", "Fletcher (CC)": "Fletcher", "Wing (system)": "Wing", "Graham": "Graham IV",
    "Carver (planet Carver V; also called Liberty)": None, "Alula Australis (Xi Ursae Majoris)": "Alula Australis",
    "New Earth (world in Tau Ceti)": "New Earth", "Van Diemen": "Van Diemen IV"}

def read_labels(path):
    out = []
    for r in csv.DictReader(open(path, encoding="utf-8")):
        if not r["sarna_xy_ly"] or ":" not in r["sarna_xy_ly"] or ".." in r["sarna_xy_ly"] or r["verdict"] == "not readable": continue
        if r["read_from_frame"].startswith("Carver"): continue  # the big white title label stays as drawn
        if "clipped" in r["note"] or "hidden behind" in r["note"]: continue  # cut by the frame edge/lower third/anchor: leave the original
        x, y = map(float, r["sarna_xy_ly"].split(":"))
        text = r["read_from_frame"]  # the label as shown on the map; canon spelling applied via 'canonical' when 'corrected'
        if r["verdict"].startswith("corrected") and r["verdict"] != "corrected-to-system-page": text = r["canonical"]
        out.append(dict(text=text, x=x, y=y))
    return out

def luma(img): return cv2.cvtColor(img, cv2.COLOR_BGR2GRAY).astype(np.float32)

def text_mask(img):
    g = luma(img); bg = cv2.GaussianBlur(cv2.medianBlur(img, 1), (0, 0), 1) if False else None
    loc = cv2.medianBlur(g.astype(np.uint8), 31).astype(np.float32)
    return ((loc - g) > 38).astype(np.uint8)

def word_boxes(img):
    m = text_mask(img)
    mm = cv2.dilate(m, cv2.getStructuringElement(cv2.MORPH_RECT, (11, 3)))
    n, lab, st, cen = cv2.connectedComponentsWithStats(mm)
    boxes = []
    for i in range(1, n):
        x, y, w, h, a = st[i]
        if 10 <= h <= 34 and 28 <= w <= 330 and y < 640:
            # tight box on the raw mask
            ys, xs = np.where((lab[y:y + h, x:x + w] == i) & (m[y:y + h, x:x + w] > 0))
            if len(xs) < 40: continue
            boxes.append((x + xs.min(), y + ys.min(), x + xs.max() + 1, y + ys.max() + 1))
    return boxes, m

def assign(labels, T, boxes, font_path):
    s, tx, ty = T
    cost = np.full((len(labels), len(boxes)), 1e6)
    for i, L in enumerate(labels):
        dx, dy = tx + s * L["x"], ty - s * L["y"]
        L["dot"] = (dx, dy)
        wexp = ImageFont.truetype(font_path, 22).getlength(L["text"])
        for j, (x0, y0, x1, y1) in enumerate(boxes):
            ddx = max(x0 - dx, 0, dx - x1); ddy = max(y0 - dy, 0, dy - y1)
            d = float(np.hypot(ddx, ddy))
            if d > 70: continue
            cost[i, j] = d + 0.6 * abs((x1 - x0) - wexp * 1.0)
    r, c = linear_sum_assignment(cost)
    res = {}
    for i, j in zip(r, c):
        if cost[i, j] < 1e5 and cost[i, j] < 140: res[i] = boxes[j]
    return res

def tm_assign(img, labels, T, font_path, min_score=0.30):
    """Find each label's text box by correlating a rendered template of the canonical word with the dark-text map near its dot."""
    s, tx, ty = T
    g = luma(img); loc = cv2.medianBlur(g.astype(np.uint8), 31).astype(np.float32)
    M = np.clip((loc - g) / 60.0, 0, 1).astype(np.float32)
    M = M + np.random.RandomState(1).rand(*M.shape).astype(np.float32) * 0.02
    H, W = M.shape; res = {}; info = {}
    for i, L in enumerate(labels):
        dx, dy = tx + s * L["x"], ty - s * L["y"]; L["dot"] = (dx, dy)
        best = None
        for fs in (19, 21, 23, 25):
            f = ImageFont.truetype(font_path, fs); bb = f.getbbox(L["text"]); tw, th = bb[2] - bb[0] + 4, bb[3] - bb[1] + 4
            t = Image.new("L", (tw, th), 0); ImageDraw.Draw(t).text((2 - bb[0], 2 - bb[1]), L["text"], font=f, fill=255)
            t = cv2.GaussianBlur(np.array(t).astype(np.float32) / 255.0, (0, 0), 0.8)
            x0 = int(max(dx - 40 - tw, 0)); x1 = int(min(dx + 190, W)); y0 = int(max(dy - 40, 0)); y1 = int(min(dy + 70 + th, 640))
            if x1 - x0 <= tw or y1 - y0 <= th: continue
            r = cv2.matchTemplate(M[y0:y1, x0:x1], t, cv2.TM_CCOEFF_NORMED)
            # distance prior: the label box should sit near its dot (right/below)
            yy, xx = np.mgrid[0:r.shape[0], 0:r.shape[1]]
            cx = x0 + xx + tw / 2; cy = y0 + yy + th / 2
            dd = np.hypot(np.maximum(np.abs(cx - dx) - tw / 2, 0), np.maximum(np.abs(cy - dy) - th / 2, 0))
            r2 = r - 0.0035 * dd
            k = np.unravel_index(np.argmax(r2), r2.shape)
            sc = float(r2[k])
            if best is None or sc > best[0]: best = (sc, fs, x0 + k[1] + 2, y0 + k[0] + 2, tw - 4, th - 4)
        if best and best[0] >= min_score:
            sc, fs, bx, by, bw, bh = best
            res[i] = (bx, by, bx + bw, by + bh); info[i] = (round(sc, 2), fs)
    return res, info

ANCHOR = np.array([[225, 150], [300, 160], [370, 200], [380, 300], [372, 350], [480, 430], [492, 640], [110, 640], [125, 440], [232, 345], [225, 250]], np.int32)

def occluders(img):
    """Arrow pixels (bright orange) and the news anchor (fixed silhouette polygon, dilated) that must stay on top of the new text."""
    b, g, r = [img[..., i].astype(int) for i in range(3)]
    arrow = ((r > 225) & (g > 35) & (g < 140) & (b < 100)).astype(np.uint8)
    n_, lab_, st_, _ = cv2.connectedComponentsWithStats(arrow)  # glyph anti-aliasing can be arrow-coloured: keep real arrow blobs only
    keep_ = np.zeros(n_, np.uint8); keep_[1:] = (st_[1:, cv2.CC_STAT_AREA] >= 300)
    arrow = keep_[lab_]
    arrow0 = arrow
    arrow = cv2.dilate(arrow, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (9, 9)))
    anc = np.zeros(arrow.shape, np.uint8); cv2.fillPoly(anc, [ANCHOR], 1)
    anc = cv2.dilate(anc, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (25, 25)))
    anc[:235] = 0  # above the shoulders use the real head silhouette (hair/skin are not blue; the map text is)
    head = ((b - r) < 14) & (np.maximum(np.maximum(r, g), b) < 235)
    head[:140] = False; head[300:] = False; head[:, :190] = False; head[:, 450:] = False
    head = cv2.morphologyEx(head.astype(np.uint8), cv2.MORPH_OPEN, np.ones((3, 3), np.uint8))
    _, lab = cv2.connectedComponents(head)
    k = lab[250, 300]
    if k > 0:
        hm = cv2.dilate((lab == k).astype(np.uint8), cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (7, 7)))
        anc = anc | hm
    return (arrow | anc) > 0, (cv2.dilate(arrow0, np.ones((3, 3), np.uint8)) | anc) > 0

def render(img, T, labels, spec, font_path, dbg=None):
    s, tx, ty = T
    out = img.copy(); H, W = img.shape[:2]
    pil_layer = Image.new("RGBA", (W * 2, H * 2), (0, 0, 0, 0)); dr = ImageDraw.Draw(pil_layer)
    erase = np.zeros((H, W), np.uint8)
    occ_all, occ_er = occluders(img)
    base_s = spec["s0"]
    for i, sp in spec["labels"].items():
        L = labels[i]; k = s / base_s
        dx, dy = tx + s * L["x"], ty - s * L["y"]
        ox0, oy0, ox1, oy1 = sp["off"]  # box relative to the dot at s0
        x0, y0, x1, y1 = [int(round(v)) for v in (dx + ox0 * k, dy + oy0 * k, dx + ox1 * k, dy + oy1 * k)]
        if x0 < 12 or y0 < 8 or x1 > W - 12 or y1 > 632: continue
        pad = 5; padx = 10; X0, Y0, X1, Y1 = x0 - padx, y0 - pad, x1 + padx, y1 + pad
        roi = img[Y0:Y1, X0:X1]
        g = luma(roi)
        occl = occ_all[Y0:Y1, X0:X1]
        if occl.mean() > 0.35: continue  # mostly hidden: leave the original untouched
        # erase = per-channel grey closing (removes strokes thinner than the kernel, keeps gradients and region edges; no
        # neighbour smear like inpaint), applied only on the dilated dark-stroke mask and never on arrow/anchor pixels
        M = 10
        ctx = img[max(Y0 - M, 0):Y1 + M, max(X0 - M, 0):X1 + M]
        clo = cv2.morphologyEx(ctx, cv2.MORPH_CLOSE, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (11, 11)))
        oy, ox = Y0 - max(Y0 - M, 0), X0 - max(X0 - M, 0)
        clo_raw = clo[oy:oy + (Y1 - Y0), ox:ox + (X1 - X0)]
        clo = cv2.GaussianBlur(clo, (0, 0), 1.2)[oy:oy + (Y1 - Y0), ox:ox + (X1 - X0)]
        bh = np.clip(clo_raw.astype(np.float32) - roi.astype(np.float32), 0, None).max(axis=2) * 0.6 + np.clip(luma(clo_raw) - g, 0, None) * 0.4
        dark = bh > 5
        eraseroi = cv2.dilate(dark.astype(np.uint8), np.ones((3, 3), np.uint8), iterations=2)
        eraseroi = cv2.morphologyEx(eraseroi, cv2.MORPH_CLOSE, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (5, 5))) > 0  # fill glyph counters
        white = (roi.min(axis=2) > 185).astype(np.uint8)  # star dots and their outlines are not text
        white = cv2.dilate(white, cv2.getStructuringElement(cv2.MORPH_ELLIPSE, (9, 9))) > 0
        eraseroi &= ~(occ_er[Y0:Y1, X0:X1] | white)
        m3 = cv2.GaussianBlur(eraseroi.astype(np.float32), (0, 0), 0.7)[..., None]
        out[Y0:Y1, X0:X1] = (out[Y0:Y1, X0:X1] * (1 - m3) + clo * m3).astype(np.uint8)
        tcol = tuple(int(v) for v in np.median(roi[bh > np.percentile(bh, 90)], axis=0)[::-1]) if dark.sum() > 10 else (40, 40, 40)
        tcol = tuple(int(v * TEXT_DARKEN) for v in tcol)  # original glyph colour is the AA blend; the clean face is a bit darker
        # draw (2x supersample) at the matched template size (weight/size of the original), width within 6% of the original box
        fs = sp.get("fs", 22) * 2.0 * k
        f = ImageFont.truetype(font_path, int(round(fs)))
        tw = f.getlength(L["text"]); w2 = (x1 - x0) * 2
        if tw > 0: fs *= min(max(w2 / tw, 0.94), 1.06)
        f = ImageFont.truetype(font_path, int(round(fs)))
        bb = f.getbbox(L["text"])
        cx, cy = (x0 + x1) / 2 * 2, (y0 + y1) / 2 * 2
        if not os.environ.get("RELABEL_NO_TEXT"): dr.text((cx - (bb[0] + bb[2]) / 2, cy - (bb[1] + bb[3]) / 2), L["text"], font=f, fill=tcol + (TEXT_ALPHA,))
        # occlusion mask for the drawn text (keep arrow/anchor pixels on top)
        if dbg is not None: dbg.append((L["text"], (x0, y0, x1, y1), int(occl.sum())))
        spec.setdefault("_occl", {})[i] = (X0, Y0, occl)
    layer = pil_layer.resize((W, H), Image.LANCZOS)
    a = np.array(layer).astype(np.float32) / 255.0
    # drawn text must not cover occluders: zero alpha where occluded
    for i, (X0, Y0, occl) in spec.pop("_occl", {}).items():
        h, w = occl.shape
        a[Y0:Y0 + h, X0:X0 + w, 3] *= (~occl)
    rgb = a[..., :3][..., ::-1] * 255.0
    out = (out.astype(np.float32) * (1 - a[..., 3:4]) + rgb * a[..., 3:4]).clip(0, 255).astype(np.uint8)
    return out

def check_out_dir(fdir, outd):
    """Reject an output dir that is, contains or sits inside the source dir (aliases and symlinks resolved)."""
    a = os.path.normcase(os.path.realpath(fdir)); b = os.path.normcase(os.path.realpath(outd))
    if a == b or b.startswith(a + os.sep) or a.startswith(b + os.sep):
        sys.exit(f"relabel_map: out_dir {outd} overlaps frames_dir {fdir}; refusing to overwrite source frames")

def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    fdir, trackp, csvp, ref, outd = args[:5]
    check_out_dir(fdir, outd)
    font = args[5] if len(args) > 5 else FONT
    files = sorted(glob.glob(os.path.join(fdir, "*.png"))); os.makedirs(outd, exist_ok=True)
    track = json.load(open(trackp)); labels = read_labels(csvp)
    ri = int(ref) - 1; Tr = (track[ri]["s"], track[ri]["tx"], track[ri]["ty"])
    img = cv2.imread(files[ri]); boxes = []
    asg, info = tm_assign(img, labels, Tr, font)
    spec = dict(s0=Tr[0], labels={})
    for i, (x0, y0, x1, y1) in asg.items():
        dx, dy = labels[i]["dot"]
        spec["labels"][i] = dict(off=(x0 - dx, y0 - dy, x1 - dx, y1 - dy), fs=info[i][1])
    print("boxes", len(boxes), "assigned", len(asg), "of", len(labels), "unassigned:", [labels[i]["text"] for i in range(len(labels)) if i not in asg])
    if "--debug" in sys.argv:
        dbg = img.copy()
        for i, (x0, y0, x1, y1) in asg.items():
            cv2.rectangle(dbg, (x0, y0), (x1, y1), (0, 255, 0), 1); cv2.putText(dbg, labels[i]["text"] + str(info[i]), (x0, y0 - 2), cv2.FONT_HERSHEY_SIMPLEX, 0.4, (255, 255, 255), 1)
        cv2.imwrite(os.path.join(outd, "_assign.png"), dbg)
    for k, f in enumerate(files):
        T = (track[k]["s"], track[k]["tx"], track[k]["ty"])
        o = render(cv2.imread(f), T, labels, spec, font)
        cv2.imwrite(os.path.join(outd, os.path.basename(f)), o)

if __name__ == "__main__":
    main()
