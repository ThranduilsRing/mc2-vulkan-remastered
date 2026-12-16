"""Save/data-loss pins (1213 batch). The sites are menu, dialog and mission-load code that no unit target links, so each row pins the
guarded source shape; the base-text rows require the old shape to FAIL the same pattern (git show HEAD~ is not used: the old text is inlined)."""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def text(rel):
    return (ROOT / rel).read_text(encoding="utf-8", errors="replace")


MAINMENU_NAME = r"std::string typed = std::string\( savePath \) \+ .*nameFits = typed\.size\(\) < sizeof\(name\)"
MAINMENU_SAVE = r"scratchName.*const long saved = LogisticsData::instance->save\( file \);.*saved == 0 && mc2::platform::ReplaceNativeFile\( scratchName, name \)"
DELETE_PROMPT = r"save_delete::resolve\( tmpName, listed \);\s*if \( !resolved \)\s*return 0;.*deleteTargetName = \*resolved;.*const std::string promptString"
LOAD_FAILS = r"!restored\) \{.*f\.incompatibleSave = true;.*return;"
LOAD_CALLER = r"loadLogistics\(f\);\s*if \(f\.incompatibleSave\) \{.*destroy\(\);"
AUTOSAVE_STAGED = r"mc2::saveStaged\(.*file\.createWithCase\(.*ReplaceNativeFile"
SAVE_VOLUME = r"parent_path\(\)\.string\(\);.*gos_GetDriveFreeSpace\(saveDir\.empty\(\) \? currentPath : saveDir\.data\(\)\)"

ROWS = [
    ("code/mainmenu.cpp", MAINMENU_NAME, "strcpy( name, savePath );\n\t\t\t\tstrcat( name, getFileName().c_str() );"),
    ("code/mainmenu.cpp", MAINMENU_SAVE, "LogisticsData::instance->save( file );\n\t\t\t\t\tLogisticsSaveDialog::instance()->end();"),
    ("code/logisticsdialog.cpp", DELETE_PROMPT, "selectedName = from_c( pFileName );\n\t\t\t\t\tbreak;\n\t\t}\n\t\t\tconst std::string promptString"),
    ("code/saveload_load.cpp", LOAD_FAILS, "MC2_LOG(Io, Error, \"in-mission save: the logistics data could not be fully restored (code {}), continuing\""),
    ("code/saveload.cpp", LOAD_CALLER, "loadInterface(f);\n\tloadLogistics(f);\n\tloadActivateAndFinalize();"),
    ("code/saveload.cpp", SAVE_VOLUME, "gos_GetDriveFreeSpace(currentPath);"),
    ("code/missionresults.cpp", AUTOSAVE_STAGED, "if ( NO_ERR == file.create( path ) )\n\t\t\tLogisticsData::instance->save( file );"),
    ("code/logistics.cpp", AUTOSAVE_STAGED, "file.create( path );\n\t\t\t\t\tLogisticsData::instance->save(file);"),
]


def test_current_source_has_each_guard():
    for rel, pattern, _ in ROWS:
        assert re.search(pattern, text(rel), re.S), f"{rel}: guard missing: {pattern[:60]}"


def test_old_shape_fails_each_pattern():
    for rel, pattern, old in ROWS:
        assert not re.search(pattern, old, re.S), f"{rel}: pattern would pass on the pre-fix shape"
