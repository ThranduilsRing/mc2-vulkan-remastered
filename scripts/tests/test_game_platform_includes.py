import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
INCLUDE = re.compile(
    r'^\s*#\s*include\s*[<"]([^>"]+)[>"]', re.MULTILINE
)
NATIVE_HEADER = re.compile(
    r'(?:^|/)(?:SDL3(?:_mixer)?/|lib(?:av\w+|swscale|swresample)/|sys/|'
    r'Platform/(?:win32|posix)/|(?:imgui_impl_sdl3|windows|winsock2?|'
    r'ws2tcpip|shellapi|shlobj|dbghelp|mmsystem|ddraw|winbase|mfcplatform|'
    r'platform_winbase|platform_io|fcntl|unistd|pthread|direct|io|malloc|alloca)\.(?:h|hpp)$)',
    re.IGNORECASE,
)
# The two GameOS compatibility headers own the legacy SDK ABI exposed by gameos.hpp.
LEGACY_INCLUDES = {
    ('GameOS/include/gameos.hpp', '../../Platform/win32/NativeSdk.hpp'),
    ('GameOS/include/platform_windows.h', '../../Platform/win32/NativeSdk.hpp'),
    ('GameOS/include/platform_windows.h', '../src/platform_winbase.h'),
    ('GameOS/include/platform_windows.h', 'platform_io.h'),
}


def test_game_sources_use_platform_interfaces():
    violations = []
    for directory in ('code', 'mclib', 'gui', 'GuiRuntime', 'GameOS/include'):
        for path in (ROOT / directory).rglob('*'):
            if path.suffix not in {'.c', '.cc', '.cpp', '.h', '.hpp', '.inc'}:
                continue
            relative = path.relative_to(ROOT).as_posix()
            text = path.read_text(encoding='utf-8', errors='replace')
            text = re.sub(r'/\*.*?\*/', '', text, flags=re.DOTALL)
            for match in INCLUDE.finditer(text):
                header = match[1].replace(chr(92), '/')
                if NATIVE_HEADER.search(header) and (relative, header) not in LEGACY_INCLUDES:
                    violations.append(f'{relative}: {header}')
    assert not violations, '\n' + '\n'.join(sorted(violations))
