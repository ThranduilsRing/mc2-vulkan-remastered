#!/usr/bin/env python3
"""Release cut guard: the staged "Mission Editor.exe" must be the editor launcher (tools/editor_launcher) built at mc2.exe's commit.

WHY: build_release.sh used to carry whatever "Mission Editor.exe" sat in $DEPLOY: a stale 2026-12-01 copy of the legacy standalone editor.
The supported editor is now the one inside mc2.exe (`mc2.exe --editor`); the shipped "Mission Editor.exe" is a small launcher for it,
built every cut. It embeds the game's MC2FP1 build fingerprint (cmake/GenerateBuildFingerprint.cmake) plus the marker MC2EDITORLAUNCHER1,
so "the launcher, built from the same commit" is a byte-level read, no launch needed.

  check_release_editor.py <deploy dir>            exit 0 when the editor is present, clean and at mc2.exe's commit
Escape hatch (emergencies only, the cut warns loudly): MC2_RELEASE_STALE_EDITOR_OK=1 in build_release.sh skips the build and this check.
"""
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import exe_fingerprint  # noqa: E402

EDITOR = "Mission Editor.exe"
MARKER = b"MC2EDITORLAUNCHER1"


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
    return out


def main(argv):
    if len(argv) != 2:
        print(__doc__)
        return 2
    bad = problems(argv[1])
    for b in bad:
        print("[editor] FAIL: " + b, file=sys.stderr)
    if not bad:
        print("[editor] OK: Mission Editor.exe is the editor launcher, built at the same commit as mc2.exe")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
