import csv
import importlib.util
import io
from pathlib import Path


SCRIPT = Path(__file__).resolve().parents[2] / 'tools' / 'provenance' / 'gpl_lines.py'
SPEC = importlib.util.spec_from_file_location('gpl_lines', SCRIPT)
gpl_lines = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(gpl_lines)


def test_attribution_across_rename_and_copy(tmp_path, monkeypatch, capsys):
    monkeypatch.chdir(tmp_path)

    def git(*args):
        return gpl_lines.git(*args).decode().strip()

    def commit(message):
        git('add', '--all')
        git('commit', '-qm', message)
        return git('rev-parse', 'HEAD')

    git('init', '-q')
    git('config', 'user.name', 'Same author for all histories')
    git('config', 'user.email', 'fixture@example.test')
    original = 'Microsoft original contribution to this fixture\n'
    port = 'Long upstream addition to the existing source survives into copies\n'
    Path('original.txt').write_text(original)
    monkeypatch.setattr(gpl_lines, 'MICROSOFT', commit('Original import'))
    Path('original.txt').write_text(original + port)
    monkeypatch.setattr(gpl_lines, 'FORK', commit('Fork contribution'))
    git('mv', 'original.txt', 'renamed, file.txt')
    commit('Rename downstream')
    Path('copied.txt').write_text(port + 'Downstream contribution\n')
    Path('renamed, file.txt').write_text(original + port + 'Another downstream line\n')
    Path('binary.dat').write_bytes(b'\0Binary\n')
    commit('Copy downstream')
    Path('copied.txt').write_text('Uncommitted edit\n')

    assert gpl_lines.main(['--check']) == 1
    assert list(csv.reader(io.StringIO(capsys.readouterr().out))) == [
        ['file', 'alariq_lines'], ['copied.txt', '1'],
        ['renamed, file.txt', '1'], ['TOTAL', '2'],
    ]
    Path('renamed, file.txt').write_text(original)
    git('rm', '-f', 'copied.txt')
    commit('Remove fork contributions')
    assert gpl_lines.main(['--check']) == 0
    assert capsys.readouterr().out == 'file,alariq_lines\nTOTAL,0\n'

    Path('restored.txt').write_text(port)
    monkeypatch.setattr(gpl_lines, 'FORK', commit('Add another upstream file'))
    monkeypatch.setattr(gpl_lines, 'BEFORE_DELETE', git('rev-parse', 'HEAD'))
    git('rm', 'restored.txt')
    commit('Delete file')
    Path('restored.txt').write_text(port)
    monkeypatch.setattr(gpl_lines, 'RESTORE', commit('Restore exact file').encode())
    git('mv', 'restored.txt', 'restored-renamed.txt')
    commit('Rename restored file')
    assert gpl_lines.main(['--check']) == 1
    assert capsys.readouterr().out == 'file,alariq_lines\nrestored-renamed.txt,1\nTOTAL,1\n'


def _repo(tmp_path, monkeypatch):
    monkeypatch.chdir(tmp_path)

    def commit(message):
        gpl_lines.git('add', '--all')
        gpl_lines.git('commit', '-qm', message)
        return gpl_lines.git('rev-parse', 'HEAD').decode().strip()
    gpl_lines.git('init', '-q')
    gpl_lines.git('config', 'user.name', 'n')
    gpl_lines.git('config', 'user.email', 'fixture@example.test')
    gpl_lines.git('config', 'core.autocrlf', 'false')
    gpl_lines.restored_blame.cache_clear()
    Path('a.c').write_bytes(b'int original_line_of_the_import;\n')
    monkeypatch.setattr(gpl_lines, 'MICROSOFT', commit('import'))
    return commit


FILLER = b'\n   \t\n{\n}\n};\n);\n/*\n*/\n//--------------------------------\n\r\n'
CONTENT_LINES = b'#else\n#endif\n#include "x.h"\nx\n7\n// \xc3\xa4\n'


def test_only_lines_with_a_letter_or_digit_count(tmp_path, monkeypatch, capsys):
    commit = _repo(tmp_path, monkeypatch)
    Path('filler.c').write_bytes(FILLER)
    Path('content.c').write_bytes(FILLER + CONTENT_LINES + FILLER)
    monkeypatch.setattr(gpl_lines, 'FORK', commit('fork'))
    # Own lines above and between move every fork line: the text is read at its place in the tip, not at its old place.
    Path('content.c').write_bytes(b'int own_line_one;\nint own_line_two;\n' + FILLER + CONTENT_LINES + b'int own_line_three;\n' + FILLER)
    commit('own work')
    assert gpl_lines.main(['--check']) == 1
    assert capsys.readouterr().out == 'file,alariq_lines\ncontent.c,6\nTOTAL,6\n'
    Path('content.c').write_bytes(b'int own_line_one;\n' + FILLER)
    commit('rewritten: only filler is left')
    assert gpl_lines.main(['--check']) == 0
    assert capsys.readouterr().out == 'file,alariq_lines\nTOTAL,0\n'


def test_a_restored_file_counts_only_its_fork_lines_with_content(tmp_path, monkeypatch, capsys):
    commit = _repo(tmp_path, monkeypatch)
    own, port = b'int a_line_of_our_own_in_the_restored_file;\n', b'int a_long_line_from_the_fork_in_the_restored_file;\n'
    Path('r.c').write_bytes(b'{\n' + port + b'}\n\n' + port.replace(b'long', b'second'))
    monkeypatch.setattr(gpl_lines, 'FORK', commit('fork'))
    Path('r.c').write_bytes(own + Path('r.c').read_bytes())
    monkeypatch.setattr(gpl_lines, 'BEFORE_DELETE', commit('own line on top'))
    kept = Path('r.c').read_bytes()
    gpl_lines.git('rm', '-q', 'r.c')
    commit('delete')
    Path('r.c').write_bytes(kept)
    monkeypatch.setattr(gpl_lines, 'RESTORE', commit('restore').encode())
    Path('r.c').write_bytes(b'int own_line_added_after_the_restore;\n' + kept)
    commit('own line above the restored text')
    assert gpl_lines.main(['--check']) == 1
    assert capsys.readouterr().out == 'file,alariq_lines\nr.c,2\nTOTAL,2\n'
