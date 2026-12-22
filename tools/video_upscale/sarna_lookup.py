#!/usr/bin/env python3
"""Look up BattleTech system names on Sarna.net (MediaWiki API): existence, redirect target, coordinates, first lines of the page.
usage: sarna_lookup.py out.json name [name ...]   (works in batches of 40 titles)"""
import json, re, sys, urllib.parse, urllib.request

API = "https://www.sarna.net/wiki/api.php"
UA = "Mozilla/5.0 (research script; label spelling check)"

def query(titles):
    q = dict(action="query", format="json", redirects="1", prop="revisions", rvprop="content", rvslots="main", titles="|".join(titles))
    req = urllib.request.Request(API + "?" + urllib.parse.urlencode(q), headers={"User-Agent": UA})
    return json.load(urllib.request.urlopen(req, timeout=60))

out = {}
names = sys.argv[2:]
for i in range(0, len(names), 40):
    r = query(names[i:i + 40])["query"]
    redir = {x["from"]: x["to"] for x in r.get("redirects", []) + r.get("normalized", [])}
    pages = {p["title"]: p for p in r["pages"].values()}
    for n in names[i:i + 40]:
        t = n
        for _ in range(3): t = redir.get(t, t)
        p = pages.get(t)
        if not p or "missing" in p:
            out[n] = dict(found=False); continue
        txt = p["revisions"][0]["slots"]["main"]["*"].replace("−", "-").replace("–", "-")
        co = re.search(r"\|\s*coord\s*=\s*(-?[\d.]+\s*:\s*-?[\d.]+)", txt)
        out[n] = dict(found=True, title=p["title"], coords=co.group(1).strip() if co else None,
                      head=txt[:1200])
json.dump(out, open(sys.argv[1], "w"), indent=1)
for n, v in out.items(): print(n, "->", v.get("title") if v["found"] else "NOT FOUND", v.get("coords"))
