import csv
import importlib.util
import io
from pathlib import Path


SCRIPT = Path(__file__).resolve().parents[2] / 'tools' / 'provenance' / 'rewrite_overlap.py'
SPEC = importlib.util.spec_from_file_location('rewrite_overlap', SCRIPT)
rewrite_overlap = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(rewrite_overlap)
gpl_lines = rewrite_overlap.gpl_lines

MS = 'int stock_value = compute_stock_value(argument_one);\n'
FORK_A = 'const char* port_text = translate_port_path(input_path);\n'
FORK_B = 'static bool port_flag_enabled = query_port_flag("fixture");\n'


def _repo(tmp_path, monkeypatch):
    monkeypatch.chdir(tmp_path)

    def git(*args):
        return gpl_lines.git(*args).decode().strip()

    def commit(message):
        git('add', '--all')
        git('commit', '-qm', message)
        return git('rev-parse', 'HEAD')

    git('init', '-q')
    git('config', 'user.name', 'Fixture author')
    git('config', 'user.email', 'fixture@example.test')
    Path('stock.cpp').write_text('{\n' + MS + '}\n')
    monkeypatch.setattr(gpl_lines, 'MICROSOFT', commit('Original import'))
    Path('stock.cpp').write_text('{\n' + MS + FORK_A + '}\n')
    Path('port.cpp').write_text(FORK_B + '}\n')
    monkeypatch.setattr(gpl_lines, 'FORK', commit('Fork contribution'))
    # Downstream lines above a fork line: blame's origin line (3) is no longer its line at base (5).
    Path('stock.cpp').write_text('// downstream header one\n// downstream header two\n{\n' + MS + FORK_A + '}\n')
    commit('Downstream edit')
    return git, commit


def _rows(capsys, argv):
    rc = rewrite_overlap.main(argv)
    return rc, list(csv.reader(io.StringIO(capsys.readouterr().out)))[1:]


def test_retyped_fork_line_is_listed_even_when_reindented_or_moved(tmp_path, monkeypatch, capsys):
    git, commit = _repo(tmp_path, monkeypatch)
    base = git('rev-parse', 'HEAD')
    # Rewrite: the stock line is re-indented (Microsoft text: allowed), FORK_A is re-typed with other spacing
    # (blame calls it new, so gpl_lines misses it), FORK_B moves to another file, and only trivial lines repeat.
    Path('stock.cpp').write_text('{\n    ' + MS + '  const  char *port_text =\ttranslate_port_path( input_path );\n}\n')
    Path('port.cpp').unlink()
    Path('moved.cpp').write_text('int fresh_value = 7 * written_from_spec;\n    ' + FORK_B + '}\n')
    commit('Rewrite')
    rc, rows = _rows(capsys, [base, 'HEAD', '--check'])
    assert rc == 1
    assert [(r[0], r[1], r[2], r[3]) for r in rows] == [('moved.cpp', '2', 'port.cpp', '1'), ('stock.cpp', '3', 'stock.cpp', '5')]


def test_clean_rewrite_and_path_filter_pass(tmp_path, monkeypatch, capsys):
    git, commit = _repo(tmp_path, monkeypatch)
    base = git('rev-parse', 'HEAD')
    Path('stock.cpp').write_text('{\n' + MS + 'const std::string portText = PortPath::fromInput(inputPath);\n}\n')
    Path('port.cpp').write_text('static const bool kPortFlag = flags::lookup("fixture");\n}\n')
    commit('Clean rewrite')
    assert _rows(capsys, [base, 'HEAD', '--check']) == (0, [])
    # --counts: what the range removes, by gpl_lines' own rule (port.cpp's untouched fork '}' has no content: not counted).
    assert _rows(capsys, [base, 'HEAD', '--counts']) == (0, [
        ['port.cpp', 'port.cpp', '1', '0'], ['stock.cpp', 'stock.cpp', '1', '0'], ['TOTAL', '', '2', '0']])
    # A copy outside the filtered paths is not reported; the filter is how a lane checks one commit's files.
    Path('other.cpp').write_text(FORK_A)
    commit('Copy elsewhere')
    assert _rows(capsys, [base, 'HEAD', '--check', '--', 'stock.cpp', 'port.cpp']) == (0, [])
    rc, rows = _rows(capsys, [base, 'HEAD', '--check'])
    assert rc == 1 and [r[0] for r in rows] == ['other.cpp']


def test_trivial_lines_are_never_evidence():
    for text in ('}', '};', '#endif // PATHS_H', '#include <stdio.h>', 'return true;', '} else {', '#define PATHS_H',
                 'break;', 'short_line();'):
        assert rewrite_overlap.is_trivial(rewrite_overlap.normalize(text), 16), text
    assert not rewrite_overlap.is_trivial(rewrite_overlap.normalize(FORK_A), 16)
