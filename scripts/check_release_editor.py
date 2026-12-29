#!/usr/bin/env python3
"""Release cut guard: the staged "Mission Editor.exe" must be the editor launcher (tools/editor_launcher) built at mc2.exe's commit.

WHY: build_release.sh used to carry whatever "Mission Editor.exe" sat in $DEPLOY: a stale 2026-12-01 copy of the legacy standalone editor.
The supported editor is now the one inside mc2.exe (`mc2.exe --editor`); the shipped "Mission Editor.exe" is a small launcher for it,
built every cut. It embeds the game's MC2FP1 build fingerprint (cmake/gen_build_fingerprint.py) plus the marker MC2EDITORLAUNCHER1,
so "the launcher, built from the same commit" is a byte-level read, no launch needed.

A release is compiled from its sources: the shared compile cache handed out an object of an old header on 2026-12-22. So the staged binaries must
also be, byte for byte, those of build64-release, a tree of its own that has no compile cache (the everyday build64-ninja has one).

  check_release_editor.py <deploy dir>            exit 0 when the editor is present, clean and at mc2.exe's commit, and every
                                                  staged binary was built without the compile cache
"""
import hashlib
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import exe_fingerprint  # noqa: E402

EDITOR = "Mission Editor.exe"
MARKER = b"MC2EDITORLAUNCHER1"
RELEASE_TREE = Path(__file__).resolve().parent.parent / "build64-release"
BUILD = "MC2_COMPILE_CACHE=0 MC2_NINJA_TREE=build64-release py -3 scripts/ninja_build.py mc2 mc2_asset_viewer mc2_mod_load"
BUILT = {name: name for name in ("mc2.exe", "crashpad_handler.exe", "mc2res_64.dll")}   # staged name -> where the build tree makes it
BUILT[EDITOR] = "out/tools/editor_launcher/Mission Editor Launcher.exe"
BUILT["mc2_updater.exe"] = "out/tools/mc2_updater/mc2_updater.exe"   # 1560: the update helper, a stale copy would ship in the update zip
CACHED = re.compile(r"^(MC2_COMPILE_CACHE:\w+=(ON|TRUE|YES|Y|1)|CMAKE_\w+_COMPILER_LAUNCHER:\w+=.+)$", re.M | re.I)


def cached_problems(deploy, tree):
    """Why a staged binary may hold objects of the shared compile cache; [] when none can. In doubt it is a problem."""
    try:
        config = (tree / "CMakeCache.txt").read_text(encoding="utf-8", errors="replace")
        commands = (tree / "build.ninja").read_text(encoding="utf-8", errors="replace")
    except OSError:
        return ["%s is not a build tree. A release is built without the compile cache: %s" % (tree, BUILD)]
    if CACHED.search(config) or "sccache" in commands:
        return ["%s compiles through the compile cache. Delete it, then: %s" % (tree, BUILD)]

    def digest(path):
        return hashlib.sha256(path.read_bytes()).digest() if path.is_file() else None

    return ["%s is not the one built in %s, so it may hold objects of the compile cache. Build: %s; then stage that one" % (deploy / name, tree, BUILD)
            for name, built in BUILT.items() if (deploy / name).is_file() and digest(deploy / name) != digest(tree / built)]


def problems(deploy):
    deploy = Path(deploy)
    game, editor = deploy / "mc2.exe", deploy / EDITOR
    out = []
    if not game.is_file():
        return ["%s is missing" % game]
    if not editor.is_file():
        return ["%s is missing: the cut must build the editor launcher (mc2_editor_launcher) and stage it" % editor]
    g, e = exe_fingerprint.extract(game), exe_fingerprint.extract(editor)
    if MARKER not in editor.read_bytes():
        return ["%s is not the editor launcher (a stale legacy standalone editor binary?): the cut must stage mc2_editor_launcher's output" % editor]
    if not e.get("present"):
        return ["%s carries no build fingerprint: it was not built by this tree's build (stale copy?)" % editor]
    if not g.get("present"):
        return ["%s carries no build fingerprint" % game]
    if e.get("dirty"):
        out.append("%s was built from a dirty tree" % EDITOR)
    gs, es = g.get("sha", ""), e.get("sha", "")
    if not gs or not es or gs != es:
        out.append("%s was built from commit %s but mc2.exe from %s: rebuild the launcher at the release commit" % (EDITOR, es or "?", gs or "?"))
    return out + cached_problems(deploy, RELEASE_TREE)


def main(argv):
    if len(argv) != 2:
        print(__doc__)
        return 2
    bad = problems(argv[1])
    for b in bad:
        print("[editor] FAIL: " + b, file=sys.stderr)
    if not bad:
        print("[editor] OK: Mission Editor.exe is the editor launcher, built at the same commit as mc2.exe; both without the compile cache")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
