"""1132: the editor-render-api row passes on the tree and rejects an editor definition that drifted from gos_render.h."""
import importlib.util
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
spec = importlib.util.spec_from_file_location("check_editor_render_api", ROOT / "scripts" / "check-editor-render-api.py")
chk = importlib.util.module_from_spec(spec)
spec.loader.exec_module(chk)

HEADER = """namespace graphics {
struct RenderWindow;
using RenderWindowHandle = RenderWindow*;
struct Stats { void begin(int now) { last = now; } int last = 0; };
inline int g_open{0};
RenderWindowHandle  create_window (const char* pwinname, int width, int height, bool windowed_hint);
bool                resize_window (RenderWindowHandle rw_handle, int width, int height, bool fullscreenMode = false);
void                show_window   (RenderWindowHandle rw_handle);
void                refresh_mouse_grab ();
void                window_checkpoint(std::string_view why, bool restore = false);
};
"""


def editor(resize):
    return ("namespace graphics {\n"
            "static bool helper(int x) { return x; }\n"
            "RenderWindow* create_window(const char* pwinname, int width, int height, bool windowed_hint)\n{\n"
            "    return nullptr;\n}\n"
            f"{resize}\n{{\n    return true;\n}}\n"
            "void refresh_mouse_grab(void) { }\n"
            "void set_editor_parent_window(void* hwnd) {}\n"
            "}\n")


def check(resize):
    return chk.mismatches(chk.strip(HEADER), {"ed.cpp": chk.strip(editor(resize))}, "h.h")


def test_tree_is_clean():
    assert chk.scan(ROOT) == []


def test_three_parameter_resize_window_is_rejected():
    assert check("bool resize_window(RenderWindowHandle rw_handle, int width, int height)") == [
        "ed.cpp:7: bool graphics::resize_window(RenderWindow *, int, int) does not match "
        "h.h:7: bool graphics::resize_window(RenderWindow *, int, int, bool)"]


def test_four_parameter_resize_window_passes_without_name_or_default():
    assert check("bool resize_window(RenderWindowHandle rw_handle, int width, int height, bool /*fullscreenMode*/)") == []
    assert check("bool resize_window(RenderWindow* rw, int w, int h, bool fs)") == []


def test_changed_return_or_parameter_type_is_rejected():
    assert check("void resize_window(RenderWindowHandle rw_handle, int width, int height, bool fs)")
    assert check("bool resize_window(RenderWindowHandle rw_handle, int width, float height, bool fs)")


def test_header_only_names_and_editor_only_names_are_not_checked():
    # show_window / window_checkpoint live in gos_render.cpp only; set_editor_parent_window is editor-only; static is local.
    names = {name for name, _line, _static, _sig in chk.functions(chk.strip(editor("bool resize_window(int)")), True)}
    assert {"helper", "create_window", "resize_window", "refresh_mouse_grab", "set_editor_parent_window"} <= names
    assert check("bool resize_window(RenderWindowHandle rw_handle, int width, int height, bool fs)") == []
