"""check-windows-only-macros: the 12-18 Mac build red (NO_ERROR in code/logisticsdata_modify.cpp) is caught; guarded, shimmed and
opted-out uses are not."""
import importlib.util
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
_spec = importlib.util.spec_from_file_location("cwom", ROOT / "scripts" / "check-windows-only-macros.py")
cwom = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(cwom)


def hits(text):
    return [(no, t) for no, t, _ in cwom.scan(text)[0]]


def test_the_12_18_red_is_flagged(tmp_path):
    src = "if (file.create(scratchName.c_str()) != NO_ERROR)\n    failedStep = 1;\n"
    assert hits(src) == [(1, "NO_ERROR")]
    f = tmp_path / "logisticsdata_modify.cpp"
    f.write_text(src)
    assert cwom.main([str(f)]) == 1
    f.write_text(src.replace("NO_ERROR", "NO_ERR"))
    assert cwom.main([str(f)]) == 0


def test_windows_branches_are_skipped_and_their_else_is_not():
    src = ("#ifdef _WIN32\nr = NO_ERROR;\n#else\nr = NO_ERROR;\n#endif\n"
           "#ifndef LINUX_BUILD\nif (ERROR_SUCCESS == r) {}\n#endif\n"
           "#if !defined(_WIN32)\nn = _countof(a);\n#else\nn = _countof(a);\n#endif\n"
           "#if defined(_MSC_VER)\n#if X\nr = NO_ERROR;\n#endif\n#endif\n")
    assert hits(src) == [(4, "NO_ERROR"), (10, "_countof")]


def test_comments_strings_optout_and_shims():
    assert hits('// NO_ERROR here\n/* NO_ERROR\n NO_ERROR */ x = "NO_ERROR";\nr = NO_ERROR; // win-only: ok MSVC tool\n') == []
    found, shims = cwom.scan("constexpr auto ERROR_ALREADY_EXISTS = 183L;\n#define ERROR_SUCCESS 0\nr = ERROR_ALREADY_EXISTS;\n")
    assert shims == {"ERROR_ALREADY_EXISTS", "ERROR_SUCCESS"} and [t for _, t, _ in found] == ["ERROR_ALREADY_EXISTS"]


def test_the_tree_is_clean():
    assert cwom.main([]) == 0


def test_a_shim_exempts_only_files_that_include_it(tmp_path):
    # Astra HIGH 12-19: shims were unioned over every scanned file, so platform_winerror.h defining ERROR_ALREADY_EXISTS exempted the
    # token in any portable file, included or not
    shim = tmp_path / "platform_winerror.h"
    shim.write_text("#pragma once\nconstexpr auto ERROR_ALREADY_EXISTS = 183L;\n")
    mid = tmp_path / "platform_windows.h"
    mid.write_text('#pragma once\n#include "platform_winerror.h"\n')
    stray = tmp_path / "stray.cpp"
    stray.write_text("int f() { return ERROR_ALREADY_EXISTS; }\n")
    direct = tmp_path / "direct.cpp"
    direct.write_text('#include "platform_winerror.h"\nint f() { return ERROR_ALREADY_EXISTS; }\n')
    transitive = tmp_path / "transitive.cpp"
    transitive.write_text('#include <gameos/platform_windows.h>\nint f() { return ERROR_ALREADY_EXISTS; }\n')
    assert cwom.main([str(shim), str(mid), str(stray)]) == 1
    assert cwom.main([str(shim), str(mid), str(direct)]) == 0
    assert cwom.main([str(shim), str(mid), str(transitive)]) == 0
    assert cwom.main([str(shim), str(mid), str(direct), str(stray)]) == 1
