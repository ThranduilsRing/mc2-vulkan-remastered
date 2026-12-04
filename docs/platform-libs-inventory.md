# Platform library inventory

Before migration at `56aaebee3`. Scope is `code/`, `mclib/`, `gui/`, `GuiRuntime/` and the public `GameOS/include/` headers. Native backends in `Platform/`, `GameOS/src/` and `GameOS/gameos/` are excluded.

Counts use function-like identifiers with the library prefixes, excluding comments, strings and preprocessor lines. The OS count uses known CRT and compatibility function names and includes ambiguous C names. There are zero exact `_WIN32` preprocessor sites in the scanned roots.

## FFmpeg

77 call sites by lexical count.

`code/mc2video.cpp` (77).

- `code/mc2video.cpp:34` `#include <libavformat/avformat.h>`
- `code/mc2video.cpp:35` `#include <libavcodec/avcodec.h>`
- `code/mc2video.cpp:36` `#include <libavutil/avutil.h>`
- `code/mc2video.cpp:37` `#include <libavutil/imgutils.h>`
- `code/mc2video.cpp:38` `#include <libavutil/time.h>`
- `code/mc2video.cpp:39` `#include <libswscale/swscale.h>`
- `code/mc2video.cpp:40` `#include <libswresample/swresample.h>`

## SDL3

53 call sites by lexical count.

`GuiRuntime/GuiRuntime.cpp` (4), `GuiRuntime/PlayerFrontEnd.cpp` (3), `code/loadscreen.cpp` (6), `code/logisticsdata.cpp` (1), `code/logisticsdata_init.cpp` (1), `code/logisticsdialog.cpp` (5), `code/mc2video.cpp` (2), `code/missionbegin.cpp` (1), `code/mploadmap.cpp` (1), `code/mpprefs.cpp` (1), `mclib/soundsys.cpp` (10), `mclib/userinput.cpp` (6), `mclib/vfs.cpp` (11), `mclib/vfs_index.cpp` (1).

- `GuiRuntime/GuiRuntime.cpp:2` `#include <SDL3/SDL_filesystem.h>`
- `GuiRuntime/GuiRuntime_internal.h:13` `#include "imgui_impl_sdl3.h"`
- `GuiRuntime/PlayerFrontEnd.cpp:18` `#include <SDL3/SDL.h>`
- `GuiRuntime/UiScript.cpp:18` `#include <SDL3/SDL.h>`
- `code/logisticsdata.cpp:9` `#include <SDL3/SDL_filesystem.h>`
- `code/logisticsdialog.cpp:2` `#include <SDL3/SDL_filesystem.h>`
- `code/logisticsdialog.cpp:4` `#include <SDL3/SDL_dialog.h>`
- `code/mc2video.cpp:17` `#include <SDL3/SDL_timer.h>`
- `code/mploadmap.cpp:2` `#include <SDL3/SDL_filesystem.h>`
- `code/mpprefs.cpp:2` `#include <SDL3/SDL_filesystem.h>`
- `gui/UiDefs_parse.cpp:3` `#include <SDL3/SDL_filesystem.h>`
- `mclib/soundsys.cpp:32` `#include <SDL3/SDL_atomic.h>`
- `mclib/vfs.cpp:2` `#include <SDL3/SDL_filesystem.h>`
- `mclib/vfs.cpp:3` `#include <SDL3/SDL_iostream.h>`
- `mclib/vfs_index.cpp:4` `#include <SDL3/SDL_filesystem.h>`

## SDL3_mixer

15 call sites by lexical count.

`mclib/soundsys.cpp` (15).

- `mclib/soundsys.cpp:30` `#include <SDL3_mixer/SDL_mixer.h>`

## OS and compatibility

220 call sites by lexical count.

`GameOS/include/platform_io.h` (2), `GameOS/include/platform_winbase.h` (12), `GameOS/include/platform_winuser.h` (3), `GuiRuntime/PlayerFrontEnd.h` (2), `code/chassis_layout.cpp` (12), `code/combat_trace.h` (1), `code/comndr.cpp` (2), `code/controlgui.cpp` (1), `code/controlgui_objectives.cpp` (1), `code/gamecam.cpp` (2), `code/gameobj.h` (1), `code/logisticsdialog.cpp` (1), `code/mech.h` (1), `code/mechlabscreen.cpp` (1), `code/missiongui_uicmd.cpp` (1), `code/net/session.h` (1), `code/objective.cpp` (1), `code/objective_text.cpp` (7), `code/objective_text.h` (2), `code/order_menu.h` (5), `code/pilotreviewarea.cpp` (2), `code/salvagemecharea.cpp` (1), `code/saved_objects_check.h` (4), `code/tactical_order_queue.h` (1), `mclib/ablenv.h` (6), `mclib/ablfile.cpp` (4), `mclib/ablscan.h` (5), `mclib/camera.cpp` (12), `mclib/csvfile.cpp` (4), `mclib/csvfile.h` (3), `mclib/debugging.h` (4), `mclib/ffile.cpp` (6), `mclib/ffile.h` (3), `mclib/file.cpp` (33), `mclib/file.h` (8), `mclib/gamelog.h` (5), `mclib/inifile.cpp` (25), `mclib/inifile.h` (4), `mclib/mission_catalog.h` (2), `mclib/move.h` (2), `mclib/packet.cpp` (16), `mclib/packet.h` (3), `mclib/pak_zip.cpp` (2), `mclib/pak_zip.h` (1), `mclib/stuff/filestream.hpp` (1), `mclib/vfs.cpp` (3), `mclib/vfs_index.cpp` (1).

- `GameOS/include/gameos.hpp:44` `#include "platform_windows.h"`
- `GameOS/include/mfcplatform.hpp:11` `#include<windows.h>`
- `GameOS/include/platform_io.h:5` `#include <sys/types.h>`
- `GameOS/include/platform_io.h:6` `#include <sys/stat.h>`
- `GameOS/include/platform_io.h:9` `#include <io.h>`
- `GameOS/include/platform_io.h:12` `#include <unistd.h>`
- `GameOS/include/platform_io.h:55` `#include <direct.h>`
- `GameOS/include/platform_windows.h:12` `#include "platform_io.h"`
- `GameOS/include/platform_windows.h:13` `#include"platform_windef.h"`
- `GameOS/include/platform_windows.h:14` `#include"platform_winbase.h"`
- `GameOS/include/platform_windows.h:15` `#include"platform_winuser.h"`
- `GameOS/include/platform_windows.h:16` `#include"platform_winnls.h"`
- `GameOS/include/platform_windows.h:17` `#include"platform_mmsystem.h"`
- `code/componentlistbox.cpp:14` `#include"malloc.h"`
- `code/controlgui_internal.h:50` `#include"malloc.h"`
- `code/gamecam.cpp:58` `#include "platform_io.h" // _mkdir (mc2_save_camera_bookmark output dir)`
- `code/gamerulesdialog.cpp:14` `#include "platform_windows.h"`
- `code/gametacmap.cpp:23` `#include"platform_windows.h"`
- `code/logisticsdata_internal.h:16` `#include"malloc.h"`
- `code/logisticsdialog.cpp:36` `#include"platform_windows.h"`
- `code/logisticsdialog.cpp:41` `#include<malloc.h>`
- `code/mainmenu.cpp:10` `#include "platform_windows.h"`
- `code/mc2movie.h:24` `#include"platform_windows.h"`
- `code/mechbayscreen_internal.h:15` `#include"platform_windows.h"`
- `code/mechicon.cpp:29` `#include"platform_windows.h"`
- `code/mechicon_package_hud.h:2` `#include "platform_windows.h"`
- `code/mechlabscreen.cpp:23` `#include"platform_windows.h"`
- `code/mechlabscreen.cpp:27` `#include<malloc.h>`
- `code/missiongui_internal.h:124` `#include"platform_windows.h"`
- `code/missiongui_internal.h:141` `#include <sys/stat.h>  // UI-COMMAND-CHANNEL-1: cheap per-frame size probe (_stat64)`
- `code/missiongui_internal.h:142` `#include "platform_io.h" // UI-COMMAND-CHANNEL-1: _mkdir (dev_shell_out for screenshots)`
- `code/mploadmap.cpp:19` `#include"platform_windows.h"`
- `code/multplyr.h:70` `#include"platform_windows.h"`
- `code/pilotreviewarea.cpp:19` `#include<malloc.h>`
- `code/pilotreviewarea.cpp:21` `#include"platform_windows.h"`
- `code/prefs.cpp:6` `#include"platform_io.h" // for _chmod()`
- `code/prefs_io.cpp:4` `#include "platform_io.h"`
- `code/salvagemecharea.cpp:24` `#include<malloc.h>`
- `code/warrior_internal.h:104` `#include"platform_windows.h"`
- `gui/abutton.cpp:10` `#include"platform_windows.h"`
- `gui/aedit.cpp:14` `#include"platform_windows.h"`
- `mclib/bdactor_sidecar.cpp:11` `#include "platform_io.h"`
- `mclib/cident.cpp:20` `#include"platform_windows.h"`
- `mclib/ffile.cpp:47` `#include"platform_windows.h"`
- `mclib/ffile.cpp:48` `#include"platform_io.h"`
- `mclib/ffile.h:27` `#include<sys/types.h>`
- `mclib/ffile.h:28` `#include<sys/stat.h>`
- `mclib/file.cpp:46` `#include"platform_io.h"`
- `mclib/file.cpp:51` `#include "platform_windows.h"`
- `mclib/lzcomp.cpp:17` `#include<malloc.h>`
- `mclib/mouse.cpp:48` `#include"platform_windows.h"`
- `mclib/msl.h:34` `#include "platform_windows.h"`
- `mclib/resizeimage.h:20` `#include<malloc.h>`
- `mclib/routines.cpp:13` `#include "platform_windows.h"`
- `mclib/stuff/mstring.cpp:10` `#include"platform_windows.h"`
- `mclib/terrtxm.cpp:48` `#include"platform_windows.h"`
- `mclib/terrtxm2_internal.h:46` `#include"platform_io.h"`
- `mclib/terrtxm2_internal.h:47` `#include<sys/stat.h>`
- `mclib/timing.cpp:14` `#include"platform_windows.h"`
- `mclib/userinput.cpp:44` `#include"platform_windows.h"`
- `mclib/vfs.cpp:25` `#include "platform_io.h"`
- `mclib/vfs.cpp:28` `#include "platform_windows.h"`
- `mclib/vfs_index.cpp:10` `#include "platform_io.h"`
- `mclib/vfs_index.cpp:13` `#include "platform_windows.h"`

## After migration

Direct FFmpeg, SDL3 and SDL3_mixer calls and includes in the scanned roots are zero. The cursor type is forward declared. FFmpeg lives under `Platform/`, SDL services live under `Platform/`, and video PCM uses the GameOS mixer backend. Direct OS filesystem calls now use `Platform/NativeFile.hpp`. The native editor-window operations use `Platform/Window.hpp`.

`GameOS/include/gameos.hpp` and `GameOS/include/platform_windows.h` still expose the legacy GameOS compatibility ABI through its Platform and GameOS backend headers. `platform_winbase.h` belongs to the GameOS backend and the unused MFC compatibility header is editor-local. Win32 preprocessor sites in the scanned roots remain zero. The Windows SDK ABI, standard C library and third-party libraries outside the lane brief are outside the new include check.
