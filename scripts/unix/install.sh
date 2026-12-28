#!/bin/sh
# Installs or updates MechCommander 2 Remastered from this package and the downloaded data zips. No root, no Python.
#   ./install.sh [--zips FOLDER] [--game FOLDER] [--check] [--no-menu]
# Exit: 0 done, 1 failed (with --check: something is to be done), 2 wrong use, 3 a data zip is missing (names are printed).
set -eu
engine=$(cd -- "$(dirname -- "$0")" && pwd -P)
game="$HOME/Games/MC2-Remastered"
zips= check= menu=1 finishonly=
while [ $# -gt 0 ]; do
    case $1 in
        --zips) zips=${2:?--zips needs a folder}; shift 2 ;;
        --game) game=${2:?--game needs a folder}; shift 2 ;;
        --check) check=1; shift ;;
        --no-menu) menu=; shift ;;
        --finish) finishonly=1; shift ;;   # used by run-mc2 and launch.sh: finish a program swap that was interrupted
        *) echo "usage: ./install.sh [--zips FOLDER] [--game FOLDER] [--check] [--no-menu]" >&2; exit 2 ;;
    esac
done
say() { printf '%s\n' "$*"; }
die() { printf 'install: %s\n' "$*" >&2; exit 1; }
# Puts the files of $1/.mc2-new in place, each by rename (the old file stays whole until its new one stands there), in the order
# of .mc2-new/.list: run-mc2 first, mc2 and the stamp last. Running it again continues where it was stopped.
finish_swap() {
    fs_new="$1/.mc2-new"
    [ -f "$fs_new/.ready" ] || return 0
    while IFS= read -r fs_file; do
        [ -e "$fs_new/$fs_file" ] || [ -L "$fs_new/$fs_file" ] || continue
        mkdir -p "$1/$(dirname -- "$fs_file")"
        mv -f "$fs_new/$fs_file" "$1/$fs_file" || die "putting the new program in place failed."
    done < "$fs_new/.list"
    # Shaders and libraries of the old program that the new one does not have.
    for fs_old in "$1"/shaders/vulkan/*.spv "$1"/lib/*; do
        [ -e "$fs_old" ] || [ -L "$fs_old" ] || continue
        grep -qxF -- "${fs_old#"$1"/}" "$fs_new/.list" || rm -f "$fs_old" 2>/dev/null || true
    done
    rm -f "$fs_new/.ready"
    rm -rf "$fs_new"
}
# A relative game or zip folder is taken from where the installer was started; ~/ is the home folder.
absolute() { case $1 in "~") printf '%s' "$HOME" ;; "~/"*) printf '%s' "$HOME/${1#"~/"}" ;; /*) printf '%s' "$1" ;; *) printf '%s' "$PWD/$1" ;; esac; }
game=$(absolute "$game")
[ -z "$zips" ] || zips=$(absolute "$zips")
[ -z "$finishonly" ] || { finish_swap "$game"; exit 0; }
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
    # Program and shaders belong together and a running program is never written to: the new files are copied beside the old
    # ones into .mc2-new first, then each is put in place by rename, mc2 last (finish_swap). An interrupted swap is finished by
    # run-mc2 and launch.sh at the next start.
    new="$game/.mc2-new"
    rm -rf "$new"
    mkdir -p "$new/.mc2-factory"
    for item in "$engine"/* "$engine"/.[!.]*; do
        [ -e "$item" ] || continue
        name=${item##*/}
        # The player's own files stay as they are; the factory settings are handled below.
        case $name in
            options.cfg|prefs*.cfg|orgprefs.cfg|mods.cfg|mods_active.cfg|imgui.ini|launcher_env.json|saved_bookmarks|editor_recent.txt|savegame|saves|cache|crashes|logs|debug_state|pipeline-warm)
                [ ! -e "$game/$name" ] || continue ;;
            system.cfg|hiprefs.cfg|minprefs.cfg|.mc2-engine|.mc2-new|.mc2-update) continue ;;
        esac
        cp -R "$item" "$new/" || { rm -rf "$new"; die "copying the program failed."; }
    done
    # Factory settings: replaced when the player never changed them, otherwise kept, with the new one beside it.
    for name in system.cfg hiprefs.cfg minprefs.cfg; do
        [ -f "$engine/$name" ] || continue
        rm -f "$game/$name.new"
        if [ ! -f "$game/$name" ]; then cp "$engine/$name" "$new/$name"
        elif ! cmp -s "$engine/$name" "$game/$name"; then
            if { [ -f "$game/.mc2-factory/$name" ] && cmp -s "$game/.mc2-factory/$name" "$game/$name"; } || stock_014 "$game/$name"; then
                cp "$engine/$name" "$new/$name"
            else
                cp "$engine/$name" "$new/$name.new"
                say "Kept your changed $name; the new version of this release is beside it as $name.new."
            fi
        fi
        cp "$engine/$name" "$new/.mc2-factory/$name"
    done
    cp "$engine/PACKAGE.txt" "$new/.mc2-engine"
    # The list: run-mc2 first, mc2 and the stamp last (then install.sh, the finisher itself). The swap starts once the list and .ready stand there.
    ( cd -- "$new" && find . \( -type f -o -type l \) | sed 's|^\./||' | LC_ALL=C sort | grep -vxF -e run-mc2 -e mc2 -e .mc2-engine -e install.sh ) > "$game/.mc2-list.tmp" || true
    { [ ! -e "$new/run-mc2" ] || echo run-mc2; cat "$game/.mc2-list.tmp"; [ ! -e "$new/mc2" ] || echo mc2; echo .mc2-engine; [ ! -e "$new/install.sh" ] || echo install.sh; } > "$new/.list.tmp"
    rm -f "$game/.mc2-list.tmp"
    mv "$new/.list.tmp" "$new/.list"
    : > "$new/.ready.tmp"
    mv "$new/.ready.tmp" "$new/.ready"
    finish_swap "$game"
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
