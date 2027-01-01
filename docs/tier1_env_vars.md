# Switches (MC2_* environment variables)

The full list is [flags.auto.yaml](flags.auto.yaml). It is generated from `Gates/gate_table.json` by `tools/gate_gen.py --write` at every change of the table, so it is the only list: name, kind, default and a one-line doc for each switch. Nothing here is copied from the table by hand. To add a switch, see `Gates/README.md` and `docs/CONTRIBUTING.md` ("Env-gate checklist").

## What a switch is

A switch is an environment variable whose name starts with `MC2_`. The game reads it when it starts. Most are developer controls: they turn a feature off, turn a log on, or pick a test fixture. Features ship ON; a switch is a temporary kill-switch, not a setting. Player settings live in the Options screen. Read the `kind`, `default` and `doc` of a row before you set one.

## MC2_DEV=1

Without `MC2_DEV=1` a normal run ignores most `MC2_*` switches. With it the shell and `launcher_env.json` can change the non-player switches, and the developer and cheat keys work. Use it to test, not to play. A mod you ship must not need it.

## Set one

Windows, Command Prompt in the game folder (lasts for that window only):

```
set MC2_DEV=1
set MC2_LOG=1
mc2.exe >stderr.log 2>&1
```

Windows, PowerShell: `$env:MC2_DEV = "1"` then `.\mc2.exe 2> stderr.log`.

Linux and macOS, one launch only: `MC2_DEV=1 MC2_LOG=1 ./mc2 2> stderr.log`.

## The ten a modder needs

Each is a row of the table; `docs/howto/README.md` and the pages it lists show them in use.

| Switch | Use |
|---|---|
| `MC2_DEV` | Lets the developer switches below work (see above) |
| `MC2_LOG` | Keeps the game log; without it the log is thrown away |
| `MC2_ACTIVE_MOD` | Folder name of the mod to make the active mod |
| `MC2_MOD_DEPS` | Mods the active mod depends on, in load order |
| `MC2_REBUILD_MOD_CACHE` | Rebuilds the list of files a mod holds after you add or edit files (needs `MC2_DEV`) |
| `MC2_LOG_FILE_RESOLVE` | Logs which mod or archive each file came from (needs `MC2_DEV`) |
| `MC2_MODOVERRIDE_TRACE` | Logs `[MODOVERRIDE]` lines for model and texture overrides (needs `MC2_DEV`) |
| `MC2_FX_FORCE_SPAWN` | Fires an effect at start so you can look at it (needs `MC2_DEV`) |
| `MC2_UNIT_PROFILE_DATA` | Reads unit and equipment definitions from mod data |
| `MC2_DEBUG_KEYS` | Turns on the Ctrl+Shift debug panels (`MC2_DEV=1` does too) |
| `MC2_SHADER_HOT_RELOAD` | Lets the game read `shader_reload.request` (from `scripts/vk_shader_reload.py`) once a second and swap that shader; off, it never looks for the file (needs `MC2_DEV`) |

`MC2_LOG`, `MC2_ACTIVE_MOD`, `MC2_MOD_DEPS` and `MC2_UNIT_PROFILE_DATA` work without `MC2_DEV`.

## The rest

Look a name up in [flags.auto.yaml](flags.auto.yaml). For where a switch is read in the code, use `tools/repo_intel` (`env_var`, `gate_status`). The command-line options of `mc2.exe` are in [BUILD-WIN.md](BUILD-WIN.md) ("Run and test").
