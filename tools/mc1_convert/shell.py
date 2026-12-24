"""MC1's own between-mission screens for a converted campaign: data/ui/shell/*.fit plus their pictures.

The game draws them (docs/campaign-shell.md). Places are MC1's 640x480 pixels, found by laying its art over its screens.
Everything written comes from the player's own MC1 files. Called by ``between.write``.
"""

from __future__ import annotations

import re
from pathlib import Path

from . import shell_art as pic

W, CYAN, YELLOW, GREEN, GREY = 0xFFFFFF, 0x7CD4EC, 0xFCFCB8, 0x00CC98, 0x909090
CODES = {"1": 0xF02020, "2": 0xFCFC00, "4": CYAN, "5": 0x8090A0, "6": W}
MENU = (("menu", "page:menu"), ("briefing", "go:briefing"), ("purchase", "go:purchase"), ("mechbay", "go:mechbay"))
ROW, FRAME, BLUE = 112, 0xFCFC00, 0x30B8F0
KEY, SEL = "{mechfile}_{variant}", "{sel.mechfile}_{sel.variant}"
DRAG = f"unit_{KEY}.png"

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


def moved(items: list[dict], x: int, y: int, show: str) -> list[dict]:
    """The items at another place, all under the rule `show` beside their own."""
    return [{**i, "X": i["X"] + x, "Y": i["Y"] + y, "Show": "&".join(s for s in (show, i.get("Show")) if s)} for i in items]


def frame(w: int, h: int, **more) -> list[dict]:
    """MC1's yellow line around the entry picked."""
    return [item("rect", *r, Color=FRAME, Show="{selected}", **more) for r in ((0, 0, w, 1), (0, h - 1, w, 1), (0, 0, 1, h), (w - 1, 0, 1, h))]


def scroll(name: str, x: int, y: int, h: int, **more) -> list[dict]:
    """A whole scroll bar 13 wide: MC1's track with its arrows, and the thumb."""
    return [item("image", x, y, 13, h, Art=f"track{h}.png", **more), item("thumb", x + 2, y + 13, 9, h - 26, Source=name, Color=0xA0A0A0, **more),
            item("button", x, y, 13, 13, Action=f"up:{name}", **more), item("button", x, y + h - 13, 13, 13, Action=f"down:{name}", **more)]


CAR = "{%sclass}=VEHICLE"


def weight(x: int, y: int, w: int, color: int, sel: str = "") -> list[dict]:
    """"25 Ton Light 'Mech", "5 Ton Vehicle"."""
    return [item("text", x, y, w, 9, Text=text % ((sel,) * text.count("%s")), Size=8, Color=color, Show="{%stons}&" % sel + rule % sel)
            for text, rule in (("{%stons} Ton {%sclass} 'Mech", "!" + CAR), ("{%stons} Ton Vehicle", CAR))]


def unit_panel(sel: str) -> list[dict]:
    """The 413x112 unit panel, places from its own corner; sel = '' in a list row, 'sel.' for the unit picked."""
    key, live = SEL if sel else KEY, "!{%scond.%%s}=" % sel
    skills = [("gunnery", 75), ("piloting", 84)]
    state = [("armor", 57), ("internal", 78), ("engine", 99)]
    parts = "".join(f"#ffffff@{c} {t}\\n{{{sel}{k}}}" for c, t, k in (("006400", "Short", "short"), ("003888", "Medium", "medium"), ("a80000", "Long", "long"), ("404040", "Equipment", "other")))
    name = "pay" + sel[:3]
    return [item("image", 0, 0, 413, ROW, Art="lsrupm00.png"),
            item("rect", 5, 4, 100, 12, Color=0x0C306C), item("image", 5, 4, 106, 12, Art=f"plate_{key}.png", Alt="{%smech}" % sel, Size=10, Color=YELLOW),
            *weight(5, 17, 108, CYAN, sel),
            item("image", 6, 37, 30, 30, Art="pilot_{%spilotfile}.png" % sel, Show="{%spilot}" % sel),
            item("text", 44, 42, 62, 9, Text="{%scallsign}" % sel, Size=8, Color=YELLOW, Shadow=1),
            item("text", 44, 60, 62, 9, Text="{%srank}" % sel, Size=8, Color=YELLOW, Shadow=1),
            item("text", 78, 60, 28, 9, Text="Hurt", Size=8, Color=0xF04040, Shadow=1, Align=1, Show="{%swounds}" % sel),
            *[item("bar", 46, y, 54, 3, Text="{%s%s}" % (sel, v), Color=BLUE, Show="{%spilot}" % sel) for v, y in skills],
            *[item("bar", 46, y, 54, 3, File="%s_{%spilotfile}.txt" % (v, sel), Color=BLUE, Show="{%spilot}" % sel) for v, y in (("jumping", 93), ("sensors", 102))],
            item("bar", 116, 7, 5, 81, Text="{%scost}" % sel, Max=240000, Color=BLUE),
            item("image", 140, 7, 76, 101, Art=f"rep_{key}.png", Alt="{%schassis}" % sel, Size=8, Color=GREEN), item("image", 216, 8, 14, 100, Art=f"tall_{key}.png"),
            item("image", 234, 3, 66, 16, Art="lsrupm01.png", ArtOver="lsrupm03.png", Action="refit"),
            item("image", 234, 23, 66, 16, Art="lsrupm07.png", Show="!{%sdamaged}" % sel), item("image", 234, 23, 66, 16, Art="lsrupm02.png", ArtOver="lsrupm04.png", Action="repair", Show="{%sdamaged}" % sel),
            item("text", 262, 46, 37, 9, Text="{%srepaircost} RP" % sel, Size=8, Align=1, Color=YELLOW, Show="{%sdamaged}" % sel),
            *[item("bar", 235, y, 64, 5, Text="{%scond.%s}" % (sel, k), Color=BLUE, Show=live % k) for k, y in state],
            *[item("rect", 235, y, 64, 5, Color=BLUE, Show=(live % k)[1:]) for k, y in state],
            item("bar", 351, 10, 53, 3, Text="{%sload}" % sel, Color=BLUE),
            item("text", 309, 18, 84, 87, Name=name, Text=parts, Size=8, Color=CYAN), *scroll(name, 394, 18, 87)]


def common() -> list[dict]:
    """The left menu column, the message line, the money and the clock: the same on all three screens."""
    out = [item("rect", 0, 1, 208, 13, Color=0x600000), item("text", 3, 2, 203, 12, Text="{note}", Size=10)]
    for i, (screen, action) in enumerate(MENU):
        y = 16 + 18 * i
        out += [item("image", 2, y, 207, 18, Art=f"lscbn0{i}.png", ArtOver=f"lscbh0{i}.png", Action=action, Show="!{screen}=" + screen),
                item("image", 2, y, 207, 18, Art=f"lscbg0{i}.png", Show="{screen}=" + screen)]
    return out + [item("text", 522, 3, 56, 11, Text="{cbills}", Size=10, Align=1), item("text", 588, 3, 47, 11, Text="{clock}", Size=10, Align=1)]


def hint(text: str) -> dict:
    return item("text", 3, 2, 203, 12, Text=text, Size=10, Show="!{note}")


def card(row: str) -> list[dict]:
    """A unit's small card: pilot above, the unit left, the face right."""
    f = "{mech}"
    return [item("image", 0, 0, 50, 43, Row=row, Art="lsbdf06.png", Show="{closed}"),
            item("rect", 1, 1, 50, 44, Row=row, Color=0x00303C, Show=f), item("image", 0, 0, 52, 46, Row=row, Art="lscupm00.png", Show=f),
            item("text", 2, 2, 48, 8, Row=row, Text="{callsign}", Size=8, Color=GREEN, Align=2, Show=f),
            item("image", 28, 14, 22, 30, Row=row, Art="face_{pilotfile}.png", Show="{pilot}"),
            item("image", 2, 14, 25, 30, Row=row, Art=f"unit_{KEY}.png", Alt="{chassis}", Size=8, Color=CYAN, Show=f), *frame(52, 46, Row=row)]


def briefing() -> list[dict]:
    op = "{var.tab}=op"
    out = [hint("Review current mission briefing."),
           item("image", 196, 101, 13, 231, Art="lsbdw01.png", Show="!" + op), item("image", 196, 101, 13, 231, Art="lsbdw00.png", Show=op),
           item("button", 196, 101, 13, 115, Action="set:tab=op"), item("button", 196, 217, 13, 115, Action="set:tab=mission"),
           item("text", 9, 107, 168, 218, Name="brief", File="brf_{mission}.txt", Size=8, Color=CYAN, Show="!" + op), *scroll("brief", 179, 105, 224, Show="!" + op),
           item("image", 7, 107, 176, 132, Art="op_{mission}.png", Show=op), item("movie", 7, 107, 176, 132, Show=op, Action="replay"),
           item("list", 10, 353, 168, 100, Name="ready", Source="bay", Cols=3, RowW=56, RowH=50, Action="again:deploy", Right="deploy", Drag=DRAG,
                Drop="group0>remove;group1>remove;group2>remove"), *card("ready"), *scroll("ready", 189, 350, 122)]
    for g in range(3):
        y = 24 + 112 * g
        out += [item("image", 214, y, 129, 14, Art=f"lsbdf0{2 + g}.png"), item("text", 300, y + 3, 24, 9, Text="{tons.%d}" % (4 * g), Size=8, Align=1, Color=0x101010),
                item("list", 223, y + 15, 108, 96, Name=f"group{g}", Source=f"lance:{4 * g}", Cols=2, RowW=54, RowH=48, Action="again:remove", Right="remove", Drag=DRAG,
                     Drop="ready>deploy"), *card(f"group{g}")]
    return out + [
        item("map", 344, 25, 285, 284, Art="map_{mission}.png", Size=11, Color=0xD01010),
        item("image", 343, 318, 157, 39, Art="lsbdf07.png"), item("text", 420, 318, 54, 9, Text="{limit}", Size=8, Color=YELLOW, Align=1),
        item("text", 420, 328, 54, 9, Text="{weight}", Size=8, Color=YELLOW, Align=1), item("bar", 347, 340, 149, 14, Text="{weight}/{limit}", Art="lsbdf05.png"),
        item("image", 525, 328, 94, 19, Art="lsbdf00a.png", Show="!{canlaunch}"), item("button", 525, 328, 94, 19, Action="launch", Show="!{canlaunch}"),
        item("button", 525, 328, 94, 19, Art="lsbdf00.png", ArtOver="lsbdf01.png", Action="launch", Show="{canlaunch}"),
        *moved(unit_panel("sel."), 212, 367, "{sel.mech}")]


def inventory(rows: str, drop: str = "") -> list[dict]:
    """The left listing with its 'Mech, pilot, component and vehicle tabs, and the box with the picked entry below it. rows: list name -> action when an entry is picked twice."""
    tab, cars, parts = "{var.list}=pilots", "{var.list}=vehicles", "{var.list}=parts"
    line = [item("image", 0, 0, 171, 43, Art="invblock.png"), item("image", 6, 1, 25, 30, Art=DRAG), item("text", 40, 5, 128, 9, Text="{mech}", File=f"name_{KEY}.txt", Size=8, Color=CYAN),
            *weight(40, 18, 128, GREEN), *frame(171, 34)]
    who = [item("image", 0, 0, 171, 43, Art="invblock.png"), item("image", 3, 2, 30, 30, Art="pilot_{pilotfile}.png"), item("text", 40, 5, 90, 9, Text="{callsign}", Size=8, Color=CYAN),
           item("text", 40, 18, 128, 9, Text="{rank}", Size=8, Color=GREEN), item("text", 120, 5, 48, 9, Text="Injured", Size=8, Color=0xF04040, Align=1, Show="{wounds}"), *frame(171, 34)]
    unit, value = "{sel.variant}&!" + tab, {"Size": 8, "Color": YELLOW, "Shadow": 1}
    tabs = [("lscdwm", "{var.list}="), ("lscdwp", tab), ("lscdwc", parts), ("lscdwv", cars)]
    return [*[item("image", 196, 101, 13, 281, Art=f"{art}.png", Show=show) for art, show in tabs],
            *[item("button", 196, y, 13, h, Action=f"set:list={to}") for y, h, to in ((101, 48, ""), (149, 93, "pilots"), (242, 76, "parts"), (318, 64, "vehicles"))],
            item("list", 8, 107, 171, 258, Name="own", Source="units:mechs", RowH=43, Action=rows, Drag=DRAG, Drop=drop, Show="{var.list}="), *[{**i, "Row": "own"} for i in line],
            item("list", 8, 107, 171, 258, Name="cars", Source="units:vehicles", RowH=43, Action=rows, Drag=DRAG, Drop=drop, Show=cars), *[{**i, "Row": "cars"} for i in line],
            item("list", 8, 107, 171, 258, Name="who", Source="pilots", RowH=43, Action="again:assign", Drag="pilot_{pilotfile}.png", Show=tab), *[{**i, "Row": "who"} for i in who],
            item("text", 9, 109, 168, 9, Text="Pick a 'Mech to see what it carries.", Size=8, Color=GREY, Show=parts + "&{sel.counted}="),
            item("text", 9, 109, 168, 250, Text="{sel.counted}", Size=8, Color=CYAN, Show=parts),
            *[t for name, show in (("own", "{var.list}="), ("cars", cars), ("who", tab)) for t in scroll(name, 181, 105, 273, Show=show)],
            item("image", 1, 394, 207, 84, Art="lsciim.png", Show="!" + tab), item("image", 1, 394, 207, 84, Art="lsciip.png", Show=tab),
            *moved([item("image", 9, 7, 25, 30, Art=f"unit_{SEL}.png"), item("text", 82, 9, 48, 9, Text="{sel.tons} Tons", **value), item("text", 82, 18, 48, 9, Text="{sel.class}", **value),
                    item("text", 82, 27, 48, 9, Text="{sel.speed}", **value), item("text", 168, 9, 38, 9, Text="{sel.armor}", **value), item("text", 168, 27, 38, 9, Text="{sel.jump}", **value),
                    item("text", 6, 41, 196, 40, Name="about", File=f"info_{SEL}.txt", Size=8, Color=CYAN, Shadow=1)], 1, 394, unit),
            *[item("bar", 85, y, 54, 3, Text="{sel.%s}" % v, Color=BLUE, Show=tab) for v, y in (("gunnery", 401), ("piloting", 410))],
            *[item("bar", 85, y, 54, 3, File="%s_{sel.pilotfile}.txt" % v, Color=BLUE, Show=tab) for v, y in (("jumping", 419), ("sensors", 428))],
            item("text", 178, 400, 30, 9, Text="{sel.rank}", Show=tab, **value), item("image", 7, 405, 30, 30, Art="pilot_{sel.pilotfile}.png", Show=tab)]


def button(x, y, w, text, action, **more) -> list[dict]:
    return [item("rect", x, y, w, 13, Color=0x303030, **more), item("rect", x, y, w - 1, 12, Color=0xC8C8C8, **more), item("rect", x + 1, y + 1, w - 2, 11, Color=0xA0A0A0, **more),
            item("button", x, y, w, 13, Text=text, Size=8, Align=2, Color=0x101010, Action=action, **more)]


def ask(kind: str, title: list[dict], words: str, action: str) -> list[dict]:
    """MC1's small window over the page: the picked unit, a sentence, ACCEPT and CANCEL."""
    show = "{var.ask}=" + kind
    inside = [item("rect", 2, 2, 174, 149, Color=0x202020), item("image", 0, 0, 178, 153, Art="lspcb00.png"), *title,
              item("image", 13, 28, 25, 30, Art=f"unit_{SEL}.png"), item("image", 48, 28, 200, 12, Art=f"shop_{SEL}.png", Show="!" + CAR % "sel."),
              item("text", 48, 28, 124, 12, Text="{sel.mech}", File=f"name_{SEL}.txt", Size=10, Color=YELLOW, Show=CAR % "sel."),
              *weight(48, 44, 120, CYAN, "sel."), item("rect", 122, 79, 36, 20, Color=0x202020),
              item("text", 16, 68, 146, 50, Text=words, Size=8, Color=W),
              item("image", 62, 129, 49, 14, Art="lspcb01.png", ArtOver="lspcb03.png", Action=f"set:ask=;{action}"), item("image", 117, 129, 49, 14, Art="lspcb02.png", ArtOver="lspcb04.png", Action="set:ask=")]
    return [item("rect", 0, 0, 640, 480, Color=0, Alpha=120, Action="set:ask=", Show=show), *moved(inside, 231, 163, show)]


def mechbay() -> list[dict]:
    # fitting weapons is done in our own 'Mech lab, which comes back to this page
    lab = button(234, 4, 66, "'MECH LAB", "refit", Show="!" + CAR % "")
    rows = [*(i for i in unit_panel("") if i.get("Action") != "refit"), *lab, item("rect", 0, 0, 306, 111, Color=0, Alpha=130, Show="!{selected}"), *frame(413, ROW)]
    return [hint("Outfit and repair units."), item("image", 213, 17, 412, 462, Art="lsrbk01.png"), *inventory(""),
            *button(385, 1, 108, "REPAIR ALL  {repairallcost} RP", "repairall", Show="{repairallcost}"),
            item("list", 212, 16, 413, 448, Name="force", Source="units", RowH=ROW, Drag=DRAG, Drop="who>assign"), *[{**i, "Row": "force"} for i in rows], *scroll("force", 625, 18, 456)]


def purchase() -> list[dict]:
    value = {"Size": 8, "Color": YELLOW, "Shadow": 1}
    cell = [item("image", 0, 0, 413, ROW, Art="lspbim00.png"), item("rect", 5, 4, 100, 12, Color=0x005C50), item("rect", 150, 2, 63, 22, Color=0x005C50, Show=CAR % ""), item("image", 5, 4, 200, 12, Art=f"shop_{KEY}.png", Alt="{mech}", Size=10, Color=YELLOW),
            item("text", 34, 17, 20, 9, Text="{avail}", **value), item("rect", 5, 17, 48, 8, Color=0x005C50, Show="{avail}="), item("text", 81, 17, 60, 9, Text="{cost}", Show="{affordable}", **value),
            item("text", 81, 17, 60, 9, Text="{cost}", Size=8, Color=0xF04040, Shadow=1, Show="!{affordable}"), item("image", 154, 4, 57, 18, Art=f"tabs_{KEY}.png"),
            item("image", 9, 34, 25, 30, Art=DRAG), item("text", 82, 35, 48, 9, Text="{tons} Tons", **value), item("text", 82, 44, 48, 9, Text="{class}", **value), item("text", 82, 53, 48, 9, Text="{speed} m/s", **value),
            item("text", 167, 35, 42, 9, Text="{armor}", **value), item("text", 167, 53, 42, 9, Text="{jump}", **value),
            item("text", 6, 70, 200, 36, File=f"info_{KEY}.txt", Size=8, Color=CYAN, Shadow=1), item("bar", 219, 7, 5, 81, Text="{cost}", Max=240000, Color=BLUE),
            item("image", 240, 7, 76, 101, Art=f"rep_{KEY}.png", Alt="{chassis}", Size=8, Color=GREEN), item("image", 316, 8, 14, 100, Art=f"tall_{KEY}.png"),
            item("text", 332, 6, 80, 80, Text="{counted}", Size=8, Color=GREEN), *button(350, 95, 56, "PURCHASE", "set:ask=buy", Show="{affordable}"), *frame(413, ROW)]
    lists = [("market", "market:mechs", "!{var.list}=vehicles"), ("cars_for_sale", "market:vehicles", "{var.list}=vehicles")]
    title, sell = ([item("image", 3, 3, 172, 17, Art=f"lspcb{family}0{n}.png", Show=no + CAR % "sel.") for family, no in (("m", "!"), ("v", ""))] for n in (0, 1))
    return [hint("Purchase from Battalion Inventory."), item("image", 213, 17, 412, 462, Art="lspbk01.png"), *inventory("again:set:ask=sell", "market>set:ask=buy;cars_for_sale>set:ask=buy"),
            *[i for name, source, show in lists for i in (item("list", 212, 16, 413, 448, Name=name, Source=source, RowH=ROW, Show=show, Action="again:set:ask=buy", Drag=DRAG, Drop="own>set:ask=sell;cars>set:ask=sell"),
                                                         *[{**c, "Row": name} for c in cell], *scroll(name, 625, 18, 456, Show=show))],
            *button(158, 462, 44, "SELL", "set:ask=sell", Show="{sel.tons}"),
            *ask("buy", title, "Cost: {sel.cost} RP\\nYou have {cbills} RP.", "buy"), *ask("sell", sell, "Sell this unit? Its pilot stays with you.", "sell")]


def result() -> list[dict]:
    stats = [item("text", 205, y, 45, 11, Text="{lost.%s}" % k, Size=10, Align=1) for k, y in (("enemy", 65), ("enemymechs", 78), ("enemypilots", 91), ("own", 104), ("ownmechs", 117))]
    second = "{done}={secondary}"
    goal = [item("rect", 2, 1, 7, 7, Color=GREY, Show="!{secondary}"), item("rect", 3, 2, 5, 5, Color=0x101010, Show="!{secondary}"), item("rect", 3, 2, 5, 5, Color=GREEN, Show="{done}"),
            item("text", 14, 1, 170, 18, Text="{name}", Size=8, Color=GREEN, Show="{done}"), item("text", 14, 1, 170, 18, Text="{name}", Size=8, Color=GREY, Show=second),
            item("text", 6, 8, 190, 12, Text="Secondary Objectives", Size=10, Color=CYAN, Show="{secondary}"),
            item("text", 20, 19, 180, 9, Text="{reward} RP", Size=8, Color=W, Show="{done}")]
    pilot = [item("text", 3, 4, 50, 9, Text="Active", Size=8, Show="{dead}{wounds}="), item("text", 3, 4, 50, 9, Text="Killed", Size=8, Color=0xF02020, Show="{dead}"), item("text", 3, 4, 50, 9, Text="Injured", Size=8, Color=0xF04040, Show="{wounds}"), item("text", 58, 4, 60, 9, Text="{rank}", Size=8),
             item("text", 142, 4, 18, 9, Text="{kills}", Size=8, Color=YELLOW), item("rect", 4, 16, 49, 10, Color=0xA00818), item("text", 5, 17, 47, 9, Text="{callsign}", Size=8, Color=W),
             item("image", 4, 28, 25, 30, Art=f"unit_{KEY}.png", Alt="{mech}", Size=8, Color=CYAN), item("image", 31, 28, 22, 30, Art="face_{pilotfile}.png"),
             item("bar", 98, 23, 54, 3, Text="{gunnery}", Color=BLUE), item("bar", 98, 32, 54, 3, Text="{piloting}", Color=BLUE),
             *[item("bar", 98, y, 54, 3, File="%s_{pilotfile}.txt" % v, Color=BLUE) for v, y in (("jumping", 41), ("sensors", 50))]]
    return [item("image", 40, 15, 560, 444, Art="mr_bkgd.png"), item("image", 44, 19, 552, 22, Art="mr_ms00.png", Show="{won}"), item("image", 44, 19, 552, 22, Art="mr_mf00.png", Show="!{won}"),
            item("text", 370, 25, 58, 11, Text="{reward}", Size=10, Show="{won}"), item("button", 484, 21, 107, 18, Art="mr_ms01.png", ArtOver="mr_ms02.png", Action="next", Show="{won}"),
            item("button", 484, 21, 107, 18, Art="mr_mf01.png", ArtOver="mr_mf02.png", Action="next", Show="!{won}"),
            *stats, item("text", 52, 132, 196, 9, Text="Bonus: {bonus} RP", Size=8, Color=YELLOW, Show="{bonus}"),
            item("list", 50, 157, 194, 180, Name="goal", Source="objectives", RowH=30), *[{**i, "Row": "goal"} for i in goal], *scroll("goal", 246, 155, 184),
            item("list", 50, 362, 190, 90, Name="salvage", Source="salvage", RowH=15), item("text", 2, 2, 130, 12, Text="{mech}", File=f"name_{KEY}.txt", Size=8, Color=GREEN, Row="salvage"), item("text", 130, 2, 50, 12, Text="{tons} Ton", Size=8, Align=1, Color=GREEN, Row="salvage"), *scroll("salvage", 246, 360, 92),
            item("list", 272, 58, 326, 396, Name="flown", Source="flown", Cols=2, RowW=163, RowH=66), *[{**i, "Row": "flown"} for i in pilot]]


def menu_window(art: str) -> list[dict]:
    return [item("image", 335, 93, 290, 339, Art=art), item("text", 347, 374, 250, 9, Text="{note}", Size=8, Color=YELLOW)]


def menu() -> list[dict]:
    """MC1's main menu, reached from its first tab; what it starts is our own (docs/campaign-shell.md, `menu:`)."""
    actions = ("menu:new", "page:save", "page:load", "menu:options", "menu:multiplayer", "", "go:briefing", "menu:quit")
    return [*menu_window("mm_wn00.png"), *[item("image", 393, 126 + 34 * i, 173, 26, Art=f"mm_ss{'h' if a else 'n'}{i:02d}.png", **({"ArtOver": f"mm_ssg{i:02d}.png", "Action": a} if a else {})) for i, a in enumerate(actions)]]


def saves(kind: str) -> list[dict]:
    """MC1's LOAD MISSION and SAVE MISSION windows."""
    save, over, gone = kind == "save", "{var.ask}=over", "{var.ask}=delete"
    top = 18 if save else 0
    line = [item("rect", 0, 0, 226, 12, Color=0x0C306C, Show="{selected}"), item("text", 3, 2, 140, 9, Text="{file}", Size=8, Color=CYAN), item("text", 143, 2, 81, 9, Text="{savetime}", Size=8, Color=GREEN, Align=1)]
    small = lambda x, y, n, a: item("image", x, y, 63, 14, Art=f"mm_bh{n:02d}.png", ArtOver=f"mm_bg{n:02d}.png", Action=a)
    name = [item("rect", 359, 172, 226, 13, Color=0x202020), item("text", 362, 174, 220, 9, Text="Name: {var.savename}_", Size=8, Color=YELLOW)] if save else []
    window = [item("rect", 0, 0, 640, 480, Color=0, Alpha=120, Action="set:ask="), item("rect", 380, 210, 200, 90, Color=0xA8A8A8), item("rect", 382, 212, 196, 86, Color=0x202020)]
    answer = lambda show, words, act: [{**i, "Show": show} for i in (*window, item("text", 392, 222, 176, 40, Text=words, Size=8, Color=W),
        item("image", 465, 278, 49, 14, Art="lspcb01.png", ArtOver="lspcb03.png", Action=act), item("image", 520, 278, 49, 14, Art="lspcb02.png", ArtOver="lspcb04.png", Action="set:ask="))]
    return [*menu_window("mm_wn02.png" if save else "mm_wn01.png"), *name, item("list", 359, 172 + top, 226, 144 - top, Name="saves", Source="saves", RowH=12, **({} if save else {"Action": "again:menu:load"})),
            *[{**i, "Row": "saves"} for i in line], *scroll("saves", 586, 170, 146), item("text", 360, 338, 50, 9, File="opno_{sel.savemissionfile}.txt", Size=8, Color=W),
            item("text", 433, 338, 50, 9, File="mno_{sel.savemissionfile}.txt", Size=8, Color=W), item("text", 504, 338, 90, 9, Text="{sel.savecbills}", Size=8, Color=W),
            item("text", 359, 356, 236, 9, Text="{sel.savemission}", Size=8, Color=CYAN), small(538, 391, 3 if save else 2, f"menu:{kind}"), small(467, 391, 1, "delete"), small(538, 110, 0, "page:menu"),
            *answer(over, "There is a saved game with this name. Replace it?", "menu:save"), *answer(gone, "Delete the saved game\\n{sel.file}?", "delete")]


SCREENS = {"briefing": (briefing, "lsbbk00.png"), "purchase": (purchase, "lspbk00.png"), "mechbay": (mechbay, "lsrbk00.png"), "result": (result, ""),
           "menu": (menu, "mm_bkgd.png"), "save": (lambda: saves("save"), "mm_bkgd.png"), "load": (lambda: saves("load"), "mm_bkgd.png")}
MENU_PAGES = {"menu": {"Escape": "go:briefing"}, "save": {"Escape": "page:menu", "Edit": "savename"}, "load": {"Escape": "page:menu"}}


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


def write(read_art, pilots: dict[str, str], briefings: dict[str, tuple[str, int]], out: Path, variants: dict, maps=None, art=None, misc=None, missions=None) -> int:
    """read_art(name) -> bytes or None; pilots: our file stem -> MC1 portrait stem; briefings: mission stem -> (text, operation); maps: mission stem -> MC1's briefing map;
    art, misc, missions: the opened ART.FST, MISC.FST and MISSION.FST (letters, drawings and descriptions of the units)."""
    out.mkdir(parents=True, exist_ok=True)
    pages = {"common": ({}, common())}
    pages |= {name: ({"Background": back, "Font": "agency", "Bullet": f" {chr(pic.BULLET)} ", **({"Salvage": 1, "Escape": "next"} if name == "result" else MENU_PAGES.get(name) or {"Include": "common.fit", "Escape": "page:menu"}),
                      **({"Start": "set:tab=op", "StartShow": "{newmovie}"} if name == "briefing" else {"Start": "set:list={onlysale}"} if name == "purchase" else {})}, make()) for name, (make, back) in SCREENS.items()}
    pages["selection"] = ({"Background": "lsbbk00.png", "Include": "common.fit", "Skip": "briefing"}, [hint("Choose a mission.")])
    (out / "start.fit").write_bytes(start_text(variants).encode("latin-1"))
    wanted = set()
    for name, (head, items) in pages.items():
        (out / f"{name}.fit").write_bytes(fit_text({"Width": 640, "Height": 480, **head}, items).encode("latin-1"))
        wanted |= {v for d in (head, *items) for k, v in d.items() if k in ("Background", "Art", "ArtOver") and v and "{" not in v}
    missing = 0
    for target in sorted(wanted):
        stem = Path(target).stem
        if stem.startswith("track"):
            pic.enlarge(pic.track(read_art, int(stem[5:]))).save(out / target)
        elif raw := read_art(stem):
            pic.enlarge(pic.covered(stem, pic.picture(raw), read_art)).save(out / target)
        else:
            missing += 1
    for ours, theirs in pilots.items():
        if raw := read_art(theirs):
            face = pic.picture(raw)
            pic.enlarge(face).save(out / f"pilot_{ours}.png")
            pic.enlarge(face.crop(((face.width - 22) // 2, 0, (face.width - 22) // 2 + 22, 30))).save(out / f"face_{ours}.png")
        if missions and missions.has(f"data/missions/warriors/{ours[4:]}.fit"):
            for skill in ("Jumping", "Sensors"):   # shown as in the original; our pilots do not use them
                (out / f"{skill.lower()}_{ours}.txt").write_text(str(pic.number(missions.read(f"data/missions/warriors/{ours[4:]}.fit").decode("latin-1"), skill)))
    numbers: dict = {}
    for stem, (text, op) in briefings.items():
        numbers[stem[:-2] if len(stem) > 8 else stem[:5], op] = no = numbers.get((stem[:-2] if len(stem) > 8 else stem[:5], op), 0) + 1
        (out / f"opno_{stem}.txt").write_text(str(op))
        (out / f"mno_{stem}.txt").write_text(str(no))
        (out / f"brf_{stem}.txt").write_bytes(briefing_text(text).encode("latin-1", "replace"))
        if raw := read_art(f"lsb_op{op}"):
            pic.enlarge(pic.picture(raw)).save(out / f"op_{stem}.png")
    for stem, im in (maps or {}).items():
        pic.enlarge(im).save(out / f"map_{stem}.png")
    if misc and missions and art:
        pic.letters(misc, out)
        missing += pic.units(read_art, art, misc, missions, variants, briefing_text, out)
    return missing
