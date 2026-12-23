#!/usr/bin/env python3
"""link_launcher.py -- run one link or archive step of the game at below-normal priority, also in a lane build (which is idle otherwise).

usage (cmake/Mc2LinkPriority.cmake, RULE_LAUNCH_LINK):  python -S -E link_launcher.py <program> <args...>

WHY: everything of a build waits for the link of mc2.exe, and one link is about 20 CPU seconds on 3 threads with nothing to share out. At idle
priority beside busy CPUs it took 60 to 650 s in lane builds on 12-21/22, against 6 to 9 s alone. The merge keeps its right of way: it has the
same class, and a lane links for seconds, not minutes.
The class comes from console_child.take_hold(): its mark also tells the 30 s sweep (smoke_lib/lane_pin.py) to leave this step alone. A merge
build already runs at below normal: nothing changes there. The command line, and so the exe, is the same with and without this launcher.
Before the link it frees the names of the pdbs that this link writes (held_file.py): a running game may hold the old one open.
"""
import re
import subprocess
import sys

import console_child  # same directory: python puts the script dir on sys.path even under -S -E
import held_file


def pdbs(argv):
    """The files that /pdb: and /PDBSTRIPPED: of a link command name."""
    return [m[1] for m in (re.match(r"[/-]pdb(?:stripped)?:(.+)", a, re.I) for a in argv) if m]


def main(argv):
    console_child.take_hold()   # never raises; ends with this process
    for pdb in pdbs(argv):
        note = held_file.move_aside(pdb)
        if note:
            print("[link_launcher] " + note, flush=True)
    return subprocess.run(argv, **console_child.child_kwargs()).returncode


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
