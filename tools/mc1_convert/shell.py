"""MC1's own between-mission screens for a converted campaign: data/ui/shell/*.fit plus their pictures.

The game draws them (docs/campaign-shell.md). Places are MC1's 640x480 pixels, found by laying its art over its screens.
Everything written comes from the player's own MC1 files. Called by ``between.write``.
"""

from __future__ import annotations

import io
import re
from pathlib import Path

W, CYAN, YELLOW, GREEN, GREY = 0xFFFFFF, 0x8CC8F0, 0xF8F08C, 0x18C08C, 0x909090
CODES = {"1": 0xF02020, "2": YELLOW, "4": CYAN, "5": 0x8090A0, "6": W}
MENU = (("mainmenu", "mainmenu"), ("briefing", "go:briefing"), ("purchase", "go:purchase"), ("mechbay", "go:mechbay"))
ROW = 112

# A new campaign of MC1 (what its first save, START0 / XSTART0.PKK, holds): money, then unit (MC1 profile, our chassis when that variant is missing) and pilot by pilot.
START = {"mc1_0101": (5000, (("PM100100", "commando|firemoth", "pmw00051"), ("PM100400", "commando|firemoth", "pmw00065"), ("PM101400", "firestarter", "pmw00066"),
                             ("", "", "pmw00052"))),
         "mc1dm_01": (10000, (("PM100300", "commando|firemoth", "pmw00087"), ("PM102300", "raven", "pmw00103"), ("PM105400", "centurion", "pmw00102"),
                              ("PM111400", "bushwacker|centurion", "pmw00096"), ("PM107100", "jaegermech", "pmw00097"), ("", "", "pmw00086")))}


def item(kind, x, y, w, h, **more) -> dict:
    return {"Type": kind, "X": x, "Y": y, "W": w, "H": h, **more}


def fit_text(head: dict, items: list[dict]) -> str:
    def lines(d):
        return [f'st {k} = "{v}"' if isinstance(v, str) else f"l {k} = {v}" for k, v in d.items()]
    out = ["FITini", "", "[Shell]", *lines(head), ""]
    for i, it in enumerate(items):
        out += [f"[Item{i}]", *lines(it), ""]
    return "\r\n".join(out) + "FITend\r\n"


def moved(items: list[dict], x: int, y: int, **more) -> list[dict]:
    return [{**i, "X": i["X"] + x, "Y": i["Y"] + y, **more} for i in items]


def unit_panel(sel: str) -> list[dict]:
    """The 413x112 unit panel, places from its own corner; sel = '' in a list row, 'sel.' for the unit picked."""
    bars = [("gunnery", 74), ("piloting", 83)]
    return [item("image", 0, 0, 413, ROW, Art="lsrupm00.png"),
            item("text", 5, 2, 120, 13, Text="{%schassis}" % sel, Size=13, Color=YELLOW, Show="{%schassis}" % sel),
            item("text", 5, 14, 120, 9, Text="{%stons} Ton 'Mech" % sel, Size=8, Color=CYAN, Show="{%schassis}" % sel),
            item("image", 6, 33, 31, 35, Art="pilot_{%spilotfile}.png" % sel, Show="{%spilot}" % sel),
            item("text", 44, 41, 62, 10, Text="{%spilot}" % sel, Size=9, Color=YELLOW),
            item("text", 44, 59, 62, 10, Text="{%srank}" % sel, Size=9, Color=YELLOW),
            *[item("bar", 47, y, 54, 3, Text="{%s%s}" % (sel, v), Max=100, Color=0x30B8F0, Show="{%spilot}" % sel) for v, y in bars],
            *[item("rect", 235, y, 64, 5, Color=0x30B8F0) for y in (57, 78, 99)],
            item("text", 310, 16, 80, 90, Text="{%spayload}" % sel, Size=8, Color=CYAN)]


def common() -> list[dict]:
    """The left menu column, the message line and the money: the same on all three screens."""
    out = [item("rect", 0, 1, 208, 13, Color=0x600000), item("text", 3, 1, 203, 12, Text="{note}", Size=10)]
    for i, (screen, action) in enumerate(MENU):
        y = 16 + 18 * i
        out += [item("image", 2, y, 207, 18, Art=f"lscbn0{i}.png", ArtOver=f"lscbh0{i}.png", Action=action, Show="!{screen}=" + screen),
                item("image", 2, y, 207, 18, Art=f"lscbg0{i}.png", Show="{screen}=" + screen)]
    return out + [item("text", 522, 2, 58, 11, Text="{cbills}", Size=10, Align=1)]


def hint(text: str) -> dict:
    return item("text", 3, 1, 203, 12, Text=text, Size=10, Show="!{note}")


def scroll(name: str, x: int, y: int, h: int) -> list[dict]:
    return [item("rect", x, y, 13, 14, Color=0, Show="0"), item("button", x, y, 13, 14, Action=f"up:{name}"),
            item("button", x, y + h - 14, 13, 14, Action=f"down:{name}")]


def card(row: str) -> list[dict]:
    """A unit's small card: pilot above, the unit's name left, the portrait right."""
    f = "{mech}"
    return [item("rect", 0, 0, 52, 46, Row=row, Color=0x101418, Show="{closed}"),
            item("rect", 2, 12, 48, 32, Row=row, Color=0x062822, Show=f), item("image", 0, 0, 52, 46, Row=row, Art="lscupm00.png", Show=f),
            item("text", 1, 1, 50, 9, Row=row, Text="{pilot}", Size=8, Color=GREEN, Align=2, Show=f),
            item("image", 27, 13, 22, 30, Row=row, Art="pilot_{pilotfile}.png", Show="{pilot}"),
            item("text", 3, 18, 24, 24, Row=row, Text="{chassis}", Size=6, Color=CYAN, Show=f),
            item("rect", 0, 0, 52, 1, Row=row, Color=YELLOW, Show="{selected}"), item("rect", 0, 45, 52, 1, Row=row, Color=YELLOW, Show="{selected}")]


def briefing() -> list[dict]:
    out = [hint("Click a unit in the Ready Area twice to deploy it."),
           item("image", 196, 101, 13, 231, Art="lsbdw01.png", Show="!{var.tab}=op"), item("image", 196, 101, 13, 231, Art="lsbdw00.png", Show="{var.tab}=op"),
           item("button", 196, 101, 13, 115, Action="set:tab=op"), item("button", 196, 217, 13, 115, Action="set:tab=mission"),
           item("text", 8, 106, 168, 220, Name="brief", File="brf_{mission}.txt", Size=8, Color=CYAN, Show="!{var.tab}=op"),
           item("image", 9, 106, 176, 132, Art="op_{mission}.png", Show="{var.tab}=op"), *scroll("brief", 179, 104, 226),
           item("list", 10, 353, 168, 116, Name="ready", Source="bay", Cols=3, RowW=56, RowH=50, Action="again:deploy"), *card("ready"),
           *scroll("ready", 189, 349, 124)]
    for g in range(3):
        y = 24 + 112 * g
        out += [item("image", 214, y, 129, 14, Art=f"lsbdf0{2 + g}.png"), item("text", 300, y + 3, 24, 9, Text="{tons.%d}" % (4 * g), Size=9, Align=1, Color=0x101010),
                item("list", 223, y + 15, 108, 96, Name=f"group{g}", Source=f"lance:{4 * g}", Cols=2, RowW=54, RowH=48, Action="again:remove"),
                *card(f"group{g}")]
    return out + [
        item("map", 344, 25, 285, 284, Size=11, Color=0xD01010),
        item("image", 343, 318, 157, 39, Art="lsbdf07.png"), item("text", 420, 318, 54, 9, Text="{limit}", Size=8, Color=YELLOW, Align=1),
        item("text", 420, 327, 54, 9, Text="{weight}", Size=8, Color=YELLOW, Align=1), item("bar", 347, 341, 149, 14, Text="{weight}/{limit}", Art="lsbdf05.png"),
        item("button", 525, 328, 94, 19, Art="lsbdf00.png", ArtOver="lsbdf01.png", Action="launch"),
        *moved(unit_panel("sel."), 212, 367, Show="{sel.mech}"), item("model", 341, 370, 100, 106, Show="{sel.mech}")]


def inventory() -> list[dict]:
    """The left listing with its 'Mech, pilot and vehicle tabs, and the box with the picked entry below it."""
    tab, cars = "{var.list}=pilots", "{var.list}=vehicles"
    line = [item("text", 2, 2, 150, 10, Text="{chassis}", Size=9, Color=CYAN, Row="own"), item("text", 2, 12, 150, 9, Text="{tons} Ton   {pilot}", Size=8, Color=GREEN, Row="own"),
            item("rect", 0, 23, 160, 1, Color=YELLOW, Row="own", Show="{selected}")]
    who = [item("image", 1, 1, 16, 21, Art="pilot_{pilotfile}.png", Row="who"), item("text", 22, 2, 130, 10, Text="{pilot}", Size=9, Color=CYAN, Row="who"),
           item("text", 22, 12, 130, 9, Text="{rank}   {mech}", Size=8, Color=GREEN, Row="who"), item("rect", 0, 23, 160, 1, Color=YELLOW, Row="who", Show="{selected}")]
    return [item("image", 196, 101, 13, 281, Art="lscdwm.png", Show="!" + tab), item("image", 196, 101, 13, 281, Art="lscdwp.png", Show=tab), item("image", 196, 101, 13, 281, Art="lscdwv.png", Show=cars),
            item("button", 196, 318, 13, 64, Action="set:list=vehicles"), item("list", 9, 107, 168, 264, Name="cars", Source="units:vehicles", RowH=24, Show=cars), *[{**i, "Row": "cars"} for i in line],
            item("button", 196, 101, 13, 48, Action="set:list="), item("button", 196, 149, 13, 93, Action="set:list=pilots"),
            item("list", 9, 107, 168, 264, Name="own", Source="units:mechs", RowH=24, Show="{var.list}=" + "{var.mechs}"), *line,
            item("list", 9, 107, 168, 264, Name="who", Source="pilots", RowH=24, Action="again:assign", Show=tab), *who,
            *scroll("own", 179, 104, 272),
            item("image", 1, 394, 207, 84, Art="lsciim.png", Show="!" + tab), item("image", 1, 394, 207, 84, Art="lsciip.png", Show=tab),
            item("text", 82, 402, 50, 9, Text="{sel.tons}", Size=8, Color=YELLOW, Show="!" + tab), item("text", 82, 411, 50, 9, Text="{sel.class}", Size=8, Color=YELLOW, Show="!" + tab),
            item("text", 82, 420, 50, 9, Text="{sel.speed}", Size=8, Color=YELLOW, Show="!" + tab), item("text", 168, 402, 38, 9, Text="{sel.armor}", Size=8, Color=YELLOW, Show="!" + tab),
            item("text", 168, 420, 38, 9, Text="{sel.jump}", Size=8, Color=YELLOW, Show="!" + tab),
            *[item("bar", 85, y, 54, 3, Text="{sel.%s}" % v, Color=0x30B8F0, Show=tab) for v, y in (("gunnery", 403), ("piloting", 412))],
            item("text", 176, 400, 30, 9, Text="{sel.rank}", Size=8, Color=YELLOW, Show=tab),
            item("image", 9, 402, 30, 34, Art="pilot_{sel.pilotfile}.png", Show="{sel.pilot}")]


def button(x, y, w, text, action, **more) -> list[dict]:
    return [item("rect", x, y, w, 14, Color=0xB0B0B0, **more), item("button", x, y, w, 14, Text=text, Size=10, Align=2, Color=0x181818, Action=action, **more)]


def mechbay() -> list[dict]:
    rows = [{**i, "Row": "force"} for i in unit_panel("")]
    frame = [item("rect", *r, Color=YELLOW, Row="force", Show="{selected}") for r in ((0, 0, 413, 1), (0, 111, 413, 1), (0, 0, 1, 112), (412, 0, 1, 112))]
    buttons = [b for y, t, a in ((3, "REFIT", "refit"), (23, "SELL", "sell")) for b in button(235, y, 64, t, a, Row="force")]
    rows.append(item("model", 130, 2, 100, 108, Row="force", Show="{selected}"))
    return [hint("Outfit your units and assign pilots."), *inventory(),
            item("list", 212, 16, 413, 448, Name="force", Source="units", RowH=ROW), *rows, *buttons, *frame, *scroll("force", 625, 16, 460)]


def purchase() -> list[dict]:
    y1, y2, y3 = 34, 43, 52
    cell = [item("image", 0, 0, 413, ROW, Art="lspbim00.png"), item("text", 5, 4, 120, 13, Text="{chassis}", Size=13, Color=YELLOW),
            item("text", 79, 18, 60, 9, Text="{cost}", Size=8, Color=W), item("text", 82, y1, 48, 9, Text="{tons} Tons", Size=8, Color=YELLOW),
            item("text", 82, y2, 48, 9, Text="{class}", Size=8, Color=YELLOW), item("text", 82, y3, 48, 9, Text="{speed}", Size=8, Color=YELLOW),
            item("text", 167, y1, 42, 9, Text="{armor}", Size=8, Color=YELLOW), item("text", 167, y3, 42, 9, Text="{jump}", Size=8, Color=YELLOW),
            item("text", 6, 72, 200, 34, Text="{mech}", Size=8, Color=CYAN), item("text", 316, 5, 94, 104, Text="{payload}", Size=8, Color=GREEN),
            item("model", 232, 2, 82, 108, Show="{selected}"),
            *button(154, 5, 55, "BUY", "buy", Show="{affordable}"),
            item("rect", 0, 0, 413, 1, Color=YELLOW, Show="{selected}"), item("rect", 0, 111, 413, 1, Color=YELLOW, Show="{selected}")]
    return [hint("Purchase from Battalion Inventory."), *inventory(),
            item("list", 212, 16, 413, 448, Name="market", Source="market:mechs", RowH=ROW, Show="!{var.list}=vehicles"), *[{**i, "Row": "market"} for i in cell],
            item("list", 212, 16, 413, 448, Name="cars_for_sale", Source="market:vehicles", RowH=ROW, Show="{var.list}=vehicles"), *[{**i, "Row": "cars_for_sale"} for i in cell],
            *scroll("market", 625, 16, 460)]


def result() -> list[dict]:
    stats = [item("text", 205, y, 45, 11, Text="{lost.%s}" % k, Size=10, Align=1) for k, y in (("enemy", 65), ("enemymechs", 78), ("enemypilots", 91), ("own", 104), ("ownmechs", 117))]
    goal = [item("rect", 2, 2, 7, 7, Color=GREEN, Show="{done}"), item("rect", 2, 2, 7, 7, Color=GREY, Show="{done}={secondary}"), item("rect", 3, 3, 5, 5, Color=0x101010, Show="{done}={secondary}"),
            item("text", 14, 0, 186, 11, Text="{name}", Size=9, Color=GREEN, Show="{done}"), item("text", 14, 0, 186, 11, Text="{name}", Size=9, Color=GREY, Show="!{done}"),
            item("text", 6, 8, 190, 12, Text="Secondary Objectives", Size=10, Color=CYAN, Show="{secondary}"),
            item("text", 20, 11, 180, 10, Text="{reward} RP", Size=8, Color=W, Show="{done}")]
    pilot = [item("text", 3, 1, 50, 9, Text="Active", Size=8, Show="!{dead}"), item("text", 3, 1, 50, 9, Text="Killed", Size=8, Color=0xF02020, Show="{dead}"), item("text", 58, 1, 60, 9, Text="{rank}", Size=8),
             item("text", 142, 1, 18, 9, Text="{kills}", Size=8, Color=YELLOW),
             item("rect", 4, 16, 49, 10, Color=0xA00818), item("text", 5, 16, 47, 10, Text="{pilot}", Size=8, Color=W), item("text", 5, 28, 25, 28, Text="{chassis}", Size=6, Color=CYAN),
             item("image", 30, 27, 23, 31, Art="pilot_{pilotfile}.png"), item("bar", 98, 23, 54, 3, Text="{gunnery}", Color=0x30B8F0), item("bar", 98, 32, 54, 3, Text="{piloting}", Color=0x30B8F0)]
    return [item("image", 40, 15, 560, 444, Art="mr_bkgd.png"), item("image", 44, 19, 552, 22, Art="mr_ms00.png", Show="{won}"), item("image", 44, 19, 552, 22, Art="mr_mf00.png", Show="!{won}"),
            item("text", 370, 25, 58, 11, Text="{reward}", Size=10, Show="{won}"), item("button", 484, 21, 107, 18, Art="mr_ms01.png", ArtOver="mr_ms02.png", Action="next", Show="{won}"),
            item("button", 484, 21, 107, 18, Art="mr_mf01.png", ArtOver="mr_mf02.png", Action="next", Show="!{won}"),
            *stats, item("list", 50, 157, 206, 180, Name="goal", Source="objectives", RowH=24), *[{**i, "Row": "goal"} for i in goal],
            item("list", 50, 362, 190, 90, Name="salvage", Source="salvage", RowH=15), item("text", 2, 1, 186, 12, Text="{mech}   {tons} Ton", Size=9, Color=GREEN, Row="salvage"), *scroll("salvage", 246, 360, 92),
            item("list", 272, 58, 326, 396, Name="flown", Source="flown", Cols=2, RowW=163, RowH=66), *[{**i, "Row": "flown"} for i in pilot]]


SCREENS = {"briefing": (briefing, "lsbbk00.png"), "purchase": (purchase, "lspbk00.png"), "mechbay": (mechbay, "lsrbk00.png"), "result": (result, "")}


def briefing_text(src: str) -> str:
    """MC1's %-codes as lines with a colour each (a colour change inside a sentence is dropped)."""
    out, color, centre = [], CYAN, False
    for line in re.sub(r"\r?\n", "", src).split("%n"):
        first, centre, words = None, False, ""
        for part in re.split(r"(%fc\d|%f[a-z]|%t\d+|%c)", line):
            if part.startswith("%fc"):
                color = CODES.get(part[3], W)
            elif part == "%c":
                centre = True
            elif part.startswith("%t"):
                words += "   "
            elif not part.startswith("%f") and part:
                first = color if first is None and part.strip() else first
                words += part
        out.append(f"#{first or color:06x}{'|' if centre else ' '}{words}" if words.strip() else "")
    return "\n".join(out)


def picture(raw: bytes):
    """An MC1 TGA with its colour key (magenta) made see-through."""
    from PIL import Image, ImageChops
    im = Image.open(io.BytesIO(raw)).convert("RGBA")
    r, g, b, _ = im.split()
    key = ImageChops.multiply(ImageChops.multiply(r.point(lambda v: 255 * (v > 240)), b.point(lambda v: 255 * (v > 240))), g.point(lambda v: 255 * (v < 20)))
    im.paste((0, 0, 0, 0), (0, 0), key)  # black below the see-through pixels: a scaled picture mixes them into its edges
    return im


def start_text(variants: dict) -> str:
    """start.fit: the force a new campaign begins with. variants: MC1 profile -> {csv, variant} of this mod."""
    out = ["FITini", ""]
    for mission, (points, force) in START.items():
        out += [f"[{mission}]", f"l CBills = {points}"]
        for i, (profile, unit, pilot) in enumerate(force):
            own = variants.get(profile)
            if unit:
                out += [f'st Unit{i} = "{own["csv"] if own else unit}"', f"l Variant{i} = {own['variant'] if own else 0}"]
            out.append(f'st Pilot{i} = "mc1_{pilot}"')
        out.append("")
    return "\r\n".join(out) + "FITend\r\n"


def write(read_art, pilots: dict[str, str], briefings: dict[str, tuple[str, int]], out: Path, variants: dict) -> int:
    """read_art(name) -> bytes or None; pilots: our file stem -> MC1 portrait stem; briefings: mission stem -> (text, operation)."""
    out.mkdir(parents=True, exist_ok=True)
    pages = {"common": ({"Width": 640, "Height": 480}, common())}
    pages |= {name: ({"Width": 640, "Height": 480, "Background": back, "Font": "agency", **({"Salvage": 1} if name == "result" else {"Include": "common.fit"})}, make())
              for name, (make, back) in SCREENS.items()}
    pages["selection"] = ({"Width": 640, "Height": 480, "Background": "lsbbk00.png", "Include": "common.fit", "Skip": "briefing"}, [hint("Choose a mission.")])
    (out / "start.fit").write_bytes(start_text(variants).encode("latin-1"))
    wanted = set()
    for name, (head, items) in pages.items():
        (out / f"{name}.fit").write_bytes(fit_text(head, items).encode("latin-1"))
        wanted |= {v for d in (head, *items) for k, v in d.items() if k in ("Background", "Art", "ArtOver") and v and "{" not in v}
    save = {f"{Path(n).stem}": n for n in wanted} | {}
    missing = 0
    for stem, target in save.items():
        raw = read_art(stem)
        missing += raw is None
        if raw:
            picture(raw).save(out / target)
    for ours, theirs in pilots.items():
        if raw := read_art(theirs):
            picture(raw).save(out / f"pilot_{ours}.png")
    for stem, (text, op) in briefings.items():
        (out / f"brf_{stem}.txt").write_bytes(briefing_text(text).encode("latin-1", "replace"))
        if raw := read_art(f"lsb_op{op}"):
            picture(raw).save(out / f"op_{stem}.png")
    return missing
