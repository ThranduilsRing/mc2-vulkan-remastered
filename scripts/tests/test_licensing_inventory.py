import importlib.util
from pathlib import Path


SCRIPT = Path(__file__).resolve().parents[2] / 'tools' / 'provenance' / 'licensing_inventory.py'
SPEC = importlib.util.spec_from_file_location('licensing_inventory', SCRIPT)
inventory = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(inventory)
gpl_lines = inventory.gpl_lines

PORT = 'Long upstream port line that survives into the current tree\n'


def _row(text, path):
    line = next(l for l in text.splitlines() if l.startswith(f'| {path} |'))
    return [cell.strip() for cell in line.strip('|').split('|')]


def test_every_candidate_gets_one_row_and_fate(tmp_path, monkeypatch, capsys):
    monkeypatch.chdir(tmp_path)

    def git(*args):
        return gpl_lines.git(*args).decode().strip()

    def commit(message):
        git('add', '--all')
        git('commit', '-qm', message)
        return git('rev-parse', 'HEAD')

    git('init', '-q', '-b', 'main')
    git('config', 'user.name', 'Fixture author')
    git('config', 'user.email', 'fixture@example.test')
    Path('stock.cpp').write_text('Microsoft original line one\n')
    Path('port_at_root.cpp').write_text('#ifdef LINUX_BUILD\n#endif\n')    # root import already ported
    Path('license.txt').write_text('GNU General Public License text\n')
    monkeypatch.setattr(gpl_lines, 'MICROSOFT', commit('Original import'))
    Path('stock.cpp').write_text('Microsoft original line one\n' + PORT)
    Path('replaced.cpp').write_text('fork line later rewritten downstream\n')
    Path('deleted.cpp').write_text('fork file deleted downstream\n')
    monkeypatch.setattr(gpl_lines, 'FORK', commit('Fork contribution'))
    Path('replaced.cpp').write_text('downstream rewrite\n')
    Path('deleted.cpp').unlink()
    Path('CREDITS.txt').write_text('Thanks to alariq for the port\n')
    Path('3rdparty/lib').mkdir(parents=True)
    Path('3rdparty/lib/COPYING').write_text('GNU Lesser General Public License\n')
    Path('notes.md').write_text('the Vulkan GPL extension stays off\n')
    commit('Downstream')
    git('checkout', '-q', '-b', 'rewrite')
    Path('stock.cpp').write_text('Microsoft original line one\nrewritten port line\n')
    pending = commit('Rewrite stock')
    git('checkout', '-q', 'main')

    assert inventory.main(['--branch', '2a=rewrite']) == 0
    text = capsys.readouterr().out
    assert '- Checker: 1 files, 1 attributed lines. `gpl_lines.py --check` exits 1.' in text
    short = git('log', '-1', '--format=%h', pending)
    assert _row(text, 'stock.cpp')[1:] == ['CHECKER FORK-TOUCHED', '1', 'present', f'PENDING M {short}', 'REWRITE',
                                          'checker 1 lines']
    assert _row(text, 'replaced.cpp')[5] == 'CLEAN'
    assert _row(text, 'deleted.cpp')[1:4] == ['FORK-TOUCHED-GONE', '-', 'absent'] and _row(text, 'deleted.cpp')[5] == 'REMOVED'
    assert _row(text, 'port_at_root.cpp')[1] == 'INIT-BOUNDARY' and _row(text, 'port_at_root.cpp')[5] == 'UNRESOLVED'
    assert _row(text, 'CREDITS.txt')[1] == 'ALARIQ-MENTION' and _row(text, 'CREDITS.txt')[5] == 'NOTICE'
    assert _row(text, '3rdparty/lib/COPYING')[1] == 'THIRD-PARTY' and _row(text, '3rdparty/lib/COPYING')[5] == 'KEEP'
    assert _row(text, 'license.txt')[5] == 'LICENSE-TEXT'
    assert _row(text, 'notes.md')[1] == 'LICENCE-MENTION' and _row(text, 'notes.md')[5] == 'KEEP'
    rows = [l for l in text.splitlines() if l.startswith('| ') and not l.startswith('| path')]
    assert len(rows) == len({r.split('|')[1] for r in rows}) == 8   # one row per path, none dropped

    # Rerun from the checker CSV gives the same note (the lane path: run gpl_lines once, reuse it).
    csv_path = tmp_path / 'gpl.csv'
    csv_path.write_text('file,alariq_lines\nstock.cpp,1\nTOTAL,1\n')
    assert inventory.main(['--branch', '2a=rewrite', '--checker-csv', str(csv_path)]) == 0
    assert capsys.readouterr().out == text
