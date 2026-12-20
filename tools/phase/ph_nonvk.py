# Syntax-only compile of one TU with MC2_VULKAN_ISLAND undefined (the island is on in every shipped build; this
# proves the guarded phase helpers do not leave the non-island build referring to missing names).
# usage: py -3 tools/phase/ph_nonvk.py <ninja obj target> <source file name>
import re
import subprocess
import sys
sys.path.insert(0, 'scripts')
from configure_ninja import NINJA, under_vcvars, DEFAULT_TREE

def _cc_kw(redirected=False):
    """Console-child rule (scripts/console_child.py): no console window from a consoleless parent."""
    try:
        import os as _os, sys as _sys
        from pathlib import Path as _P
        for _d in [_P(__file__).resolve().parent, *_P(__file__).resolve().parents, _P("A:/Games/mc2-maintools")]:  # drive-path: ok PC-only maintools fallback
            if (_d / "scripts" / "console_child.py").is_file():
                _sys.path.insert(0, str(_d / "scripts")); break
        import console_child
        return console_child.child_kwargs(redirected=redirected)
    except Exception:
        return {"creationflags": 0x08000000} if __import__("os").name == "nt" else {}

_ISLAND_DEF = re.compile(r'[-/]D\s*"?MC2_VULKAN_ISLAND(?:=[^\s"]*)?"?(?=\s|$)')


def nonisland_command(cmd):
    """Compile command -> syntax-only command with MC2_VULKAN_ISLAND removed (all -D/ /D forms) and explicitly undefined."""
    cmd = _ISLAND_DEF.sub('', cmd)
    cmd = re.sub(r' -c ', ' /UMC2_VULKAN_ISLAND /Zs -c ', cmd, count=1) if ' -c ' in cmd else cmd + ' /UMC2_VULKAN_ISLAND /Zs'
    cmd = re.sub(r'/Fo\S+|-Fo\S+', '', cmd)
    cmd = re.sub(r'/Fd\S+|-Fd\S+', '', cmd)
    return cmd


if __name__ == "__main__":
    target, src = sys.argv[1], sys.argv[2]
    out = subprocess.check_output([NINJA, '-C', DEFAULT_TREE, '-t', 'commands', target], text=True, **_cc_kw(True))
    cmd = [l for l in out.splitlines() if src in l][-1]
    sys.exit(under_vcvars(nonisland_command(cmd)))
