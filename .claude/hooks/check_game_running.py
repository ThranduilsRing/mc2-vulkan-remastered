import sys, json
from pathlib import Path
sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "scripts"))
import proc  # noqa: E402  (in-process Toolhelp snapshot: no tasklist child, which took ~78 s with hung GUI processes)

d = json.load(sys.stdin)
cmd = d.get('tool_input', {}).get('command', '')

needs_check = 'mc2.exe' in cmd and ('mc2-win64' in cmd or 'build64' in cmd)
if not needs_check:
    sys.exit(0)

running = proc.image_running('mc2.exe', timeout=5)
if running is None:
    print('check_game_running: process inventory UNKNOWN (timed out); not blocking', file=sys.stderr)
    sys.exit(0)
if running:
    print(json.dumps({
        'decision': 'block',
        'reason': 'mc2.exe is running — close the game first to avoid LNK1201 PDB lock errors'
    }))
    sys.exit(2)
