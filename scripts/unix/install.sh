#!/bin/sh
# Installs or updates MechCommander 2 Remastered from this package and the downloaded data zips. No root, no Python.
#   ./install.sh [--zips FOLDER] [--game FOLDER] [--check] [--no-menu]
#   ./install.sh --finish --game FOLDER   (run-mc2 and launch.sh: finish a program swap that was cut off)
# Exit: 0 done, 1 failed (with --check: something is to be done), 2 wrong use, 3 a data zip is missing (names are printed).
set -eu
engine=$(cd -- "$(dirname -- "$0")" && pwd -P)
game="$HOME/Games/MC2-Remastered"
zips= check= menu=1 finish=
while [ $# -gt 0 ]; do
    case $1 in
        --zips) zips=${2:?--zips needs a folder}; shift 2 ;;
        --game) game=${2:?--game needs a folder}; shift 2 ;;
        --check) check=1; shift ;;
        --no-menu) menu=; shift ;;
        --finish) finish=1; shift ;;
        *) echo "usage: ./install.sh [--zips FOLDER] [--game FOLDER] [--check] [--no-menu]" >&2; exit 2 ;;
    esac
done
say() { printf '%s\n' "$*"; }
die() { printf 'install: %s\n' "$*" >&2; exit 1; }
# A relative game or zip folder is taken from where the installer was started; ~/ is the home folder.
absolute() { case $1 in "~") printf '%s' "$HOME" ;; "~/"*) printf '%s' "$HOME/${1#"~/"}" ;; /*) printf '%s' "$1" ;; *) printf '%s' "$PWD/$1" ;; esac; }
game=$(absolute "$game")
[ -z "$zips" ] || zips=$(absolute "$zips")

# The program is never deleted first. The new one is copied whole beside the old one (.mc2-engine-new, with the list of its files), then
# put in place file by file, each by one replacing rename with the old file kept in .mc2-engine-old, mc2 last; then the old pieces the new
# program does not have go (no old library or shader stays to be written over). An interrupted copy starts over and leaves the old program
# whole; an interrupted swap is finished by the next start of run-mc2 or launch.sh (--finish) or by the next install.
staged="$game/.mc2-engine-new"
aside="$game/.mc2-engine-old"
stop_after=${MC2_SWAP_STOP_AFTER:-}   # tests only: the swap ends after this many renames, as a kill would
moved=0
step() { moved=$((moved + 1)); [ -z "$stop_after" ] || [ "$moved" -lt "$stop_after" ] || exit 9; }
keep_old() {   # the old file stays reachable in .mc2-engine-old until the swap is complete
    { [ -e "$game/$1" ] || [ -L "$game/$1" ]; } || return 0
    [ ! -e "$aside/$1" ] || return 0
    mkdir -p "$aside/$(dirname -- "$1")"
    ln -- "$game/$1" "$aside/$1" 2>/dev/null || cp -P -p -- "$game/$1" "$aside/$1"
}
finish_swap() {
    [ -f "$staged/.mc2-swap/complete" ] || return 0
    while IFS= read -r rel; do
        [ "$rel" != mc2 ] || continue
        { [ -e "$staged/$rel" ] || [ -L "$staged/$rel" ]; } || continue   # already in place
        keep_old "$rel"
        mkdir -p "$game/$(dirname -- "$rel")"
        mv -f -- "$staged/$rel" "$game/$rel"; step
    done < "$staged/.mc2-swap/files"
    if [ -e "$staged/mc2" ]; then
        keep_old mc2
        mv -f -- "$staged/mc2" "$game/mc2"; step   # one replacing rename: there is always an mc2
    fi
    for item in "$game"/lib/* "$game"/shaders/vulkan/*.spv "$game/crashpad_handler" "$game/run-mc2"; do
        { [ -e "$item" ] || [ -L "$item" ]; } || continue
        grep -qxF -- "${item#"$game/"}" "$staged/.mc2-swap/files" || rm -f -- "$item"
    done
    rm -rf -- "$staged" "$aside"
}
if [ -n "$finish" ]; then
    [ -d "$game" ] || die "$game does not exist."
    finish_swap
    exit 0
fi
update=$(sed -n 's/^update=//p' "$engine/PACKAGE.txt")
[ -n "$update" ] || die "PACKAGE.txt is damaged; extract the package again."
base="mc2-base-pt1 mc2-base-pt2"
campaigns="mc2-campaigns-pt1 mc2-campaigns-pt2"
busy="$game/.mc2-base-unfinished"      # there while the base zips are unpacked: an interrupted install starts over

# What is still to do. A 0.1.4 install has the stock pak and no stamp: it needs the update only.
data_ok= engine_ok= need_base=1
[ -f "$game/paks/stock.mc2pak" ] && [ ! -e "$busy" ] && need_base=
[ -z "$need_base" ] && [ "$(sed -n 1p "$game/.mc2-data" 2>/dev/null)" = "$update" ] && data_ok=1
cmp -s "$engine/PACKAGE.txt" "$game/.mc2-engine" && engine_ok=1
# Line 2 of .mc2-data says the campaign zips are unpacked. Campaign zips downloaded later are found and unpacked on a later run.
camp_have= camp_dir=
[ "$(sed -n 2p "$game/.mc2-data" 2>/dev/null)" = campaigns ] && camp_have=1
# Safari unpacks a downloaded zip by itself, so a folder of the same name counts too.
has() { [ -f "$1/$2.zip" ] || [ -d "$1/$2" ]; }
try_camp() { [ -n "$camp_dir" ] || { has "$1" mc2-campaigns-pt1 && has "$1" mc2-campaigns-pt2 && has "$1" "$update" && camp_dir=$1; }; return 0; }
if [ -n "$data_ok" ] && [ -z "$camp_have" ]; then
    if [ -n "$zips" ]; then try_camp "$zips"
    else for d in "$PWD" "$engine" "$(dirname -- "$engine")" "$HOME/Downloads"; do try_camp "$d"; done; fi
fi
if [ -n "$check" ] && [ -n "$data_ok" ]; then
    [ -z "$camp_dir" ] || { say "the campaign data is ready to install"; exit 1; }
    [ -n "$engine_ok" ] && exit 0
    say "the program files are to be updated"; exit 1
fi

# The factory settings of 0.1.4 (sha256), so that an untouched 0.1.4 file is replaced although no record of it exists.
stock_014() {
    sum=$( { sha256sum "$1" 2>/dev/null || shasum -a 256 "$1"; } | awk '{print $1}')
    case $sum in
        db1451481e64df0ad53bbd53d4a3b990c638413681312f6aebe784989fe4bd82|fa2c99f657f64241d3a8d567b100f20f6d27340cd8f749a357139c4ab4ee242c|5527d13a5ea6014ae39fb789e704e154dbc5172aecc5e9476b2666cda2736855) return 0 ;;
    esac
    return 1
}

needed=$update
[ -n "$need_base" ] && needed="$base $update"
missing_in() { for z in $needed; do has "$1" "$z" || printf '%s.zip\n' "$z"; done; }
if [ -z "$data_ok" ]; then
    if [ -z "$zips" ]; then
        for d in "$PWD" "$engine" "$(dirname -- "$engine")" "$HOME/Downloads"; do
            [ -z "$(missing_in "$d")" ] && { zips=$d; break; }
        done
        zips=${zips:-$HOME/Downloads}
    fi
    missing=$(missing_in "$zips")
    if [ -n "$missing" ]; then
        printf '%s\n' "These files are missing in $zips:" "$missing"
        exit 3
    fi
    [ -n "$check" ] && { say "ready to install"; exit 1; }
    command -v unzip >/dev/null 2>&1 || die "the program unzip is missing; install it with your package manager."
fi

# A system that cannot run the game is told why before gigabytes are unpacked.
if [ "$(uname -s)" = Linux ] && [ -x "$engine/mc2" ] && [ -x "$engine/run-mc2" ]; then
    "$engine/run-mc2" --check-system || exit 1
fi

# Never unpack over a folder that holds something else.
if [ -n "$need_base" ] && [ ! -e "$busy" ] && [ -d "$game" ] && [ "$(cd -- "$game" && pwd -P)" != "$engine" ] \
        && [ -n "$(ls -A "$game")" ]; then
    die "$game is not empty and holds no game. Choose another folder with --game."
fi
mkdir -p "$game"
game=$(cd -- "$game" && pwd -P)
busy="$game/.mc2-base-unfinished"

unpack() {
    say "Unpacking $1 ..."
    if [ -f "$zips/$1.zip" ]; then
        rc=0
        # Some unzip builds (WILD_STOP_AT_DIR) need ** to reach into subfolders; for the others it is the same as *.
        unzip -oq "$zips/$1.zip" 'data/**' 'paks/**' 'mods/**' 'art/**' -d "$game" 2>"$game/install.log" || rc=$?
        # 1 = a warning, 11 = this zip lacks one of the four folders
        case $rc in 0|1|11) ;; *) cat "$game/install.log" >&2; die "$1.zip could not be unpacked (error $rc): download it again, or free some disk space." ;; esac
    else
        for d in data paks mods art; do
            [ ! -d "$zips/$1/$d" ] || cp -R "$zips/$1/$d" "$game/" || die "copying $1 failed."
        done
    fi
}

if [ -z "$data_ok" ]; then
    want=2; [ -n "$need_base" ] && want=5          # GB, unpacked; the campaigns add 6
    more=
    if has "$zips" mc2-campaigns-pt1 && has "$zips" mc2-campaigns-pt2; then more=1; want=$((want + 6)); fi
    free=$(df -Pk "$game" | awk 'NR==2 {print int($4 / 1048576)}')
    [ "$free" -ge "$want" ] || die "about $want GB free are needed in $game; there are $free GB."
    if [ -n "$need_base" ]; then
        : > "$busy"
        for z in $base; do unpack "$z"; done
        [ -f "$game/paks/stock.mc2pak" ] || die "the base zips hold no game data: download them again."
        rm -f "$busy"
    fi
    [ -z "$more" ] || for z in $campaigns; do unpack "$z"; done
    unpack "$update"                               # last: it replaces files of the zips above
    [ -z "$more" ] || camp_have=1
    printf '%s\n' "$update" > "$game/.mc2-data"
    [ -z "$camp_have" ] || printf 'campaigns\n' >> "$game/.mc2-data"
fi

# Campaign zips that came after the first install: unpack them, then the update again (it replaces files of the campaigns).
if [ -n "$camp_dir" ]; then
    command -v unzip >/dev/null 2>&1 || die "the program unzip is missing; install it with your package manager."
    free=$(df -Pk "$game" | awk 'NR==2 {print int($4 / 1048576)}')
    [ "$free" -ge 8 ] || die "about 8 GB free are needed in $game; there are $free GB."
    zips=$camp_dir
    for z in $campaigns; do unpack "$z"; done
    unpack "$update"
    printf '%s\ncampaigns\n' "$update" > "$game/.mc2-data"
fi

if [ "$game" != "$engine" ] && [ -z "$engine_ok" ]; then
    say "Copying the program ..."
    # Program and shaders belong together: the new ones replace the old ones as a whole (see finish_swap), never written into a running program.
    finish_swap   # a swap an earlier run left unfinished
    rm -rf -- "$staged" "$aside"
    rm -f "$game/.mc2-engine"
    mkdir -p "$game/.mc2-factory" "$staged/.mc2-swap"
    for item in "$engine"/* "$engine"/.[!.]*; do
        [ -e "$item" ] || continue
        name=${item##*/}
        # The player's own files stay as they are; the factory settings are handled below.
        case $name in
            options.cfg|prefs*.cfg|orgprefs.cfg|mods.cfg|mods_active.cfg|imgui.ini|launcher_env.json|saved_bookmarks|editor_recent.txt|savegame|saves|cache|crashes|logs|debug_state|pipeline-warm)
                [ ! -e "$game/$name" ] || continue ;;
            system.cfg|hiprefs.cfg|minprefs.cfg) continue ;;
        esac
        cp -R "$item" "$staged/" || die "copying the program failed."
    done
    # install.sh and run-mc2 go first: from then on the next start of the game can finish a cut-off swap.
    (cd -- "$staged" && find . ! -type d ! -path './.mc2-swap/*' | sed 's|^\./||' | LC_ALL=C sort) > "$staged/.mc2-swap/all" \
        || die "copying the program failed."
    { grep -xE 'install\.sh|run-mc2' "$staged/.mc2-swap/all" || true; grep -vxE 'install\.sh|run-mc2' "$staged/.mc2-swap/all" || true; } \
        > "$staged/.mc2-swap/files"
    : > "$staged/.mc2-swap/complete"
    finish_swap
    # Factory settings: replaced when the player never changed them, otherwise kept, with the new one beside it.
    for name in system.cfg hiprefs.cfg minprefs.cfg; do
        [ -f "$engine/$name" ] || continue
        rm -f "$game/$name.new"
        if [ ! -f "$game/$name" ]; then cp "$engine/$name" "$game/$name"
        elif ! cmp -s "$engine/$name" "$game/$name"; then
            if { [ -f "$game/.mc2-factory/$name" ] && cmp -s "$game/.mc2-factory/$name" "$game/$name"; } || stock_014 "$game/$name"; then
                cp "$engine/$name" "$game/$name"
            else
                cp "$engine/$name" "$game/$name.new"
                say "Kept your changed $name; the new version of this release is beside it as $name.new."
            fi
        fi
        cp "$engine/$name" "$game/.mc2-factory/$name"
    done
fi
cp "$engine/PACKAGE.txt" "$game/.mc2-engine"
rm -f "$game/install.log"

if [ -n "$menu" ] && [ "$(uname -s)" = Linux ]; then
    apps="${XDG_DATA_HOME:-$HOME/.local/share}/applications"
    case $game in
        *[\"\\\$\`%]*) say "No menu entry: the folder name has a character that menus cannot use." ;;
        *)  mkdir -p "$apps"
            cat > "$apps/mechcommander2-remastered.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=MechCommander 2 Remastered
Comment=Real-time tactics with BattleMechs
Exec="$game/run-mc2"
Path=$game
Icon=$game/icons/mc2.png
Terminal=false
Categories=Game;StrategyGame;
EOF
            say "Menu entry: MechCommander 2 Remastered" ;;
    esac
fi
printf '%s\n' "Done. The game is in $game" "Start it with:  \"$game/run-mc2\""
