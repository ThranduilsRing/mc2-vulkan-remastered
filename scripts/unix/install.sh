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
swap_lock= new_open= install_lock=
release_lock() { [ -z "$swap_lock" ] || rm -rf "$swap_lock"; swap_lock=; }
release_install() {
    [ -n "$install_lock" ] || return 0
    rmdir "$install_lock/owner.$ti_owner" "$install_lock" 2>/dev/null || true
    install_lock=
}
die() { printf 'install: %s\n' "$*" >&2; release_lock; [ -z "$new_open" ] || rm -rf "$new_open"; release_install; exit 1; }
# A pid can be reused, so its start is recorded too. Linux: boot id and ticks since boot (ps shows clock time there, which moves
# when the clock is set). macOS keeps the start itself.
process_start() {
    if [ -d /proc/self ]; then
        ps_boot=$(tr -cd '[:alnum:]' 2>/dev/null < /proc/sys/kernel/random/boot_id) || return 0
        ps_tick=$(sed 's/.*) //' "/proc/$1/stat" 2>/dev/null | awk 'NR == 1 {print $20}')
        [ -z "$ps_boot" ] || [ -z "$ps_tick" ] || printf 'L%sT%s' "$ps_boot" "$ps_tick"
    else
        LC_ALL=C TZ=UTC0 ps -p "$1" -o lstart= 2>/dev/null | tr -cd '[:alnum:]'
    fi
}
owner_alive() {   # pid.start, or just a pid from an older installer. What cannot be compared counts as alive.
    oa_pid=${1%%.*}
    case $oa_pid in ""|0|*[!0-9]*) return 0 ;; esac
    oa_start=$(process_start "$oa_pid")
    if [ -z "$oa_start" ]; then kill -0 "$oa_pid" 2>/dev/null; return; fi
    case $1 in "$oa_pid"|"$oa_pid."|"$oa_pid.$oa_start") return 0 ;; esac
    case $oa_start in L*T*) case ${1#*.} in L*) ;; *) return 0 ;; esac ;; esac
    return 1
}
# Remove only the observed owner's marker. A late second reclaimer cannot rmdir a new, occupied lock.
take_install_lock() {   # game
    [ -z "$install_lock" ] || return 0
    ti_lock="$1/.mc2-install.lock"; ti_try=0
    ti_owner="$$.$(process_start "$$")"
    until mkdir "$ti_lock" 2>/dev/null; do
        ti_try=$((ti_try + 1))
        [ "$ti_try" -le 8 ] && [ ! -L "$ti_lock" ] || die "cannot take the installation lock in $1; check the game folder and start again."
        if [ ! -d "$ti_lock" ]; then [ "$ti_try" -le 3 ] || die "the game folder $1 cannot be written; nothing was changed. Make it writable, then start again."; continue; fi
        # An older installer may still be writing its pid.
        if [ "$ti_try" -le 2 ] && [ ! -s "$ti_lock/pid" ]; then sleep 1; continue; fi
        for ti_mark in "$ti_lock"/owner.* "$ti_lock/pid"; do
            [ -e "$ti_mark" ] || continue
            if [ "$ti_mark" = "$ti_lock/pid" ]; then
                ti_old=$(cat "$ti_mark" 2>/dev/null) || continue
                [ -n "$ti_old" ] || { rm -f "$ti_mark"; continue; }
            else
                ti_old=${ti_mark##*/owner.}
            fi
            if owner_alive "$ti_old"; then die "another installation into $1 is running; nothing was changed. Start again when it is done. If none is running, delete the folder .mc2-install.lock in the game folder."; fi
            if [ "$ti_mark" = "$ti_lock/pid" ]; then rm -f "$ti_mark"; else rmdir "$ti_mark" 2>/dev/null || true; fi
        done
        rmdir "$ti_lock" 2>/dev/null || sleep 1
    done
    mkdir "$ti_lock/owner.$ti_owner" 2>/dev/null || die "cannot mark the installation lock in $1; start again."
    install_lock=$ti_lock
    trap release_install EXIT
    # Another starter may have removed an empty lock between the two mkdir calls.
    set -- "$ti_lock"/*
    [ "$#" = 1 ] && [ "$1" = "$ti_lock/owner.$ti_owner" ] || die "another installation is starting; try again later."
}
# One finisher at a time: the lock is a folder holding its owner's pid. The lock of a dead owner is moved away (one mv wins) and retaken.
take_lock() {
    tl_lock="$1/.mc2-swap.lock"; tl_wait=0; tl_nopid=0; tl_stale=0; tl_gone=0
    until mkdir "$tl_lock" 2>/dev/null; do
        if [ ! -d "$tl_lock" ]; then tl_gone=$((tl_gone + 1)); [ "$tl_gone" -le 3 ] || die "the game folder $1 cannot be written, so the update cannot be finished; everything was kept. Make the folder writable, then start the game again."; continue; fi
        tl_pid=$(cat "$tl_lock/pid" 2>/dev/null || true)
        if [ -z "$tl_pid" ]; then tl_nopid=$((tl_nopid + 1)); else tl_nopid=0; fi
        if { [ -n "$tl_pid" ] && ! kill -0 "$tl_pid" 2>/dev/null; } || [ "$tl_nopid" -ge 5 ]; then
            # a lock that turns out to be a live one is not harmful: the swap below is repeatable and deletes nothing unproven
            tl_stale=$((tl_stale + 1)); [ "$tl_stale" -le 20 ] || die "the lock of an earlier update step cannot be removed; everything was kept. Delete .mc2-swap.lock in the game folder, then start the game again."
            mv "$tl_lock" "$tl_lock.dead.$$" 2>/dev/null && rm -rf "$tl_lock.dead.$$"
            continue
        fi
        tl_wait=$((tl_wait + 1)); [ "$tl_wait" -le 600 ] || die "another update step is still running; start the game again in a minute."
        sleep 1
    done
    printf '%s\n' "$$" > "$tl_lock/pid"
    swap_lock=$tl_lock
    trap 'release_lock; release_install; exit 1' INT TERM HUP
}
sync_disk() { if command -v sync >/dev/null 2>&1; then sync; fi; }
# Nothing is put in place or deleted through a link: lib and shaders must be real folders.
no_links() { for nl_d in lib shaders shaders/vulkan; do [ ! -L "$1/$nl_d" ] || return 1; done; }
# .sums holds one line per staged file: "crc size name" (cksum of the new file), or "- - name" for a link.
placed() {   # game, file, sums
    pl_rec=$(FILE=$2 awk '{ k = $1 " " $2; sub(/^[^ ]+ [^ ]+ /, ""); if ($0 == ENVIRON["FILE"]) { print k; exit } }' "$3" 2>/dev/null) || return 1
    case $pl_rec in
        "") return 1 ;;
        "- -") [ -L "$1/$2" ] ;;
        *) [ ! -L "$1/$2" ] && [ -f "$1/$2" ] && [ "$(cksum < "$1/$2")" = "$pl_rec" ] ;;
    esac
}
# Puts the files of $1/.mc2-new in place, each by rename (the old file stays whole until its new one stands there), in the order
# of .mc2-new/.list: run-mc2 first, mc2 and the stamps last. Running it again continues where it was stopped; two at once are safe.
finish_swap() {
    fs_new="$1/.mc2-new"
    [ -f "$fs_new/.ready" ] || return 0
    take_lock "$1"
    [ -f "$fs_new/.ready" ] || { release_lock; return 0; }      # the finisher that held the lock before us did it
    if ! no_links "$1"; then die "lib or shaders in $1 is a symbolic link; the update does not follow links. Make it a real folder, then start the game again; the update files are kept."; fi
    fs_list=$(cat "$fs_new/.list" 2>/dev/null) || fs_list=
    case "
$fs_list
" in *"
.mc2-engine
"*) ;; *) die "the update list cannot be read or is damaged; nothing was changed and the update files are kept. Make .mc2-new/.list readable, or delete the folder .mc2-new in the game folder, then start the game again." ;; esac
    fs_ifs=$IFS; IFS='
'
    set -f
    fs_dir=
    for fs_file in $fs_list; do
        if [ ! -e "$fs_new/$fs_file" ] && [ ! -L "$fs_new/$fs_file" ]; then
            # Put in place by an earlier run, or lost: it counts only when the installed file is the recorded one (.sums).
            placed "$1" "$fs_file" "$fs_new/.sums" && continue
            IFS=$fs_ifs; set +f
            die "the new file $fs_file is missing and the installed one is not the new one; everything was kept. Download the update again and start the game again."
        fi
        case $fs_file in */*) fs_to=${fs_file%/*} ;; *) fs_to= ;; esac
        [ "$fs_to" = "$fs_dir" ] || { mkdir -p "$1/$fs_to"; fs_dir=$fs_to; }
        mv -f "$fs_new/$fs_file" "$1/$fs_file" || { IFS=$fs_ifs; set +f; die "putting the new program in place failed."; }
    done
    # Shaders and libraries that an earlier version shipped and this one does not (.mc2-shipped is that earlier list; a game
    # without it is pruned by the old rule). A file goes only when the name was searched for and found in no line. Only a swap
    # that carries a program (.prune) prunes: a data-only swap has no shader list to compare with.
    fs_cands=
    if [ ! -f "$fs_new/.prune" ]; then :
    elif [ -f "$1/.mc2-shipped" ]; then fs_cands=$(cat "$1/.mc2-shipped") || fs_cands=
    else fs_cands=$(cd -- "$1" && set +f && for fs_g in shaders/vulkan/*.spv lib/*; do if [ -e "$fs_g" ] || [ -L "$fs_g" ]; then printf '%s\n' "$fs_g"; fi; done); fi
    for fs_file in $fs_cands; do
        case $fs_file in shaders/vulkan/*.spv|lib/*) ;; *) continue ;; esac
        fs_rc=0; printf '%s\n' "$fs_list" | grep -qxF -- "$fs_file" || fs_rc=$?
        [ "$fs_rc" -eq 1 ] || continue
        rm -f "$1/$fs_file" 2>/dev/null || true
    done
    IFS=$fs_ifs; set +f
    if [ -f "$fs_new/.prune" ]; then printf '%s\n' "$fs_list" > "$1/.mc2-shipped.tmp" && mv -f "$1/.mc2-shipped.tmp" "$1/.mc2-shipped"; fi
    rm -f "$fs_new/.ready"
    rm -rf "$fs_new"
    release_lock
}
# A relative game or zip folder is taken from where the installer was started; ~/ is the home folder.
absolute() { case $1 in "~") printf '%s' "$HOME" ;; "~/"*) printf '%s' "$HOME/${1#"~/"}" ;; /*) printf '%s' "$1" ;; *) printf '%s' "$PWD/$1" ;; esac; }
game=$(absolute "$game")
[ -z "$zips" ] || zips=$(absolute "$zips")
# A swap that run-mc2 or launch.sh finished, or an unpacking that was killed, leaves state.txt at "applying" with nobody to end it:
# written here (done: the folder holds the version whose working folder is here; failed: anything else). A live helper is left alone.
settle_state() {   # game, rc of the finish
    ss_root="$1/.mc2-update"
    [ "$(sed -n 1p "$ss_root/state.txt" 2>/dev/null)" = applying ] || return 0
    if helper_alive "$1"; then return 0; fi
    [ ! -f "$1/.mc2-new/.ready" ] || return 0
    ss_ver=$(sed -n 's/^version=//p' "$1/.mc2-engine" 2>/dev/null) || ss_ver=   # a manual installation has no such file
    if [ "$2" -eq 0 ] && [ -n "$ss_ver" ] && [ -d "$ss_root/$ss_ver" ]; then ss_text=done
    else ss_text="failed
The update was interrupted. Install it again."; fi
    printf '%s\n' "$ss_text" > "$ss_root/state.tmp" && mv -f "$ss_root/state.tmp" "$ss_root/state.txt" || true
}
# A partial .mc2-new without .ready comes from a killed unpacking. The next update or start removes it, but never under a live helper.
helper_alive() {   # game
    ha_file="$1/.mc2-update/helper.pid"
    [ -n "$(find "$ha_file" -mmin -1440 2>/dev/null)" ] || return 1
    for ha_pid in $(cat "$ha_file" 2>/dev/null); do
        case $ha_pid in ""|*[!0-9]*) continue ;; esac
        kill -0 "$ha_pid" 2>/dev/null || continue
        ha_args=$(ps -o args= -p "$ha_pid" 2>/dev/null || true)
        case $ha_args in
            *apply_update*|*install.sh*) return 0 ;;
            "") return 0 ;;   # no answer from ps: the pid is taken for the helper
        esac
    done
    return 1
}
clear_stale_new() {   # game
    cs_new="$1/.mc2-new"
    [ -d "$cs_new" ] || return 0
    [ ! -f "$cs_new/.ready" ] || return 0
    if helper_alive "$1"; then return 0; fi
    # An older unpacker wrote just its pid. Without an owner, keep the day-old rule.
    cs_pid=$(cat "$cs_new/.owner" 2>/dev/null || true)
    if [ -n "$cs_pid" ]; then
        if owner_alive "$cs_pid"; then return 0; fi
    else
        [ -n "$(find "$cs_new" -maxdepth 0 -mmin +1440 2>/dev/null)" ] || return 0
    fi
    cs_gone="$1/.mc2-new.stale.$$"   # one mv, then .ready is looked at again: a .ready that came meanwhile puts the folder back
    mv "$cs_new" "$cs_gone" 2>/dev/null || return 0
    if [ -f "$cs_gone/.ready" ]; then mv "$cs_gone" "$cs_new" 2>/dev/null || true; return 0; fi
    rm -rf "$cs_gone"
}
[ -z "$finishonly" ] || { ss_rc=0; if ! (set -e; finish_swap "$game"); then ss_rc=1; fi; settle_state "$game" "$ss_rc"; clear_stale_new "$game"; exit "$ss_rc"; }
[ -n "$check" ] || [ ! -d "$game" ] || take_install_lock "$game"   # before any look at .mc2-new: no other installer stages under this one
[ -n "$check" ] || finish_swap "$game"      # an unfinished swap is finished first
clear_stale_new "$game"
update=$(sed -n 's/^update=//p' "$engine/PACKAGE.txt")
[ -n "$update" ] || die "PACKAGE.txt is damaged; extract the package again."
base="mc2-base-pt1 mc2-base-pt2"
campaigns="mc2-campaigns-pt1 mc2-campaigns-pt2"

# What is still to do. A 0.1.4 install has the stock pak and no stamp: it needs the update only.
data_ok= engine_ok= need_base=1
# Match the startup checks, including installations with loose textures or sound.
base_whole() {
    [ -f "$1/paks/stock.mc2pak" ] &&
    { [ -f "$1/paks/loose.mc2pak" ] || [ -n "$(ls -A "$1/data/tgl/128" 2>/dev/null)" ]; } &&
    { [ -f "$1/paks/sound.mc2pak" ] || [ -n "$(ls -A "$1/data/sound" 2>/dev/null)" ]; }
}
base_whole "$game" && [ ! -e "$game/.mc2-base-unfinished" ] && need_base=   # the marker is left by an older installer that stopped half way
[ -z "$need_base" ] && [ -s "$game/paks/extras.mc2pak" ] &&
    [ "$(sed -n 1p "$game/.mc2-data" 2>/dev/null)" = "$update" ] && data_ok=1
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
# A name beside the player's file $1 ("$1.$2", then .1, .2 ...) that holds nothing of the player's yet; sc_name is empty when a file
# with the content $3 is already there. Nothing is ever put over an existing file.
sidecar() {
    sc_name="$1.$2"; sc_i=0
    while [ -e "$game/$sc_name" ] || [ -L "$game/$sc_name" ]; do
        if [ ! -L "$game/$sc_name" ] && [ "$(sha_of "$game/$sc_name")" = "$3" ]; then sc_name=; return 0; fi
        sc_i=$((sc_i + 1)); sc_name="$1.$2.$sc_i"
    done
}
sha_of() { { sha256sum "$1" 2>/dev/null || shasum -a 256 "$1"; } | awk '{print $1}'; }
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
if [ -n "$need_base" ] && [ ! -e "$game/.mc2-base-unfinished" ] && [ ! -f "$game/paks/stock.mc2pak" ] && [ -d "$game" ] && [ "$(cd -- "$game" && pwd -P)" != "$engine" ] \
        && [ -n "$(ls -A "$game" | grep -v -e '^\.mc2-new$' -e '^\.mc2-swap\.lock$' -e '^\.mc2-install\.lock$' || true)" ]; then
    die "$game is not empty and holds no game. Choose another folder with --game."
fi
mkdir -p "$game"
game=$(cd -- "$game" && pwd -P)
no_links "$game" || die "lib or shaders in $game is a symbolic link; the update does not follow links. Make it a real folder, then update again."
new="$game/.mc2-new"

# Everything (data and program) is unpacked or copied into .mc2-new, checked, and only then put in place by finish_swap: a stop,
# a full disk or a bad zip leaves the game as it was.
unpack() {
    say "Unpacking $1 ..."
    if [ -f "$zips/$1.zip" ]; then
        rc=0
        # Some unzip builds (WILD_STOP_AT_DIR) need ** to reach into subfolders; for the others it is the same as *.
        unzip -oq "$zips/$1.zip" 'data/**' 'paks/**' 'mods/**' 'art/**' -d "$new" 2>"$new/.unzip.log" || rc=$?
        # 1 = a warning, 11 = this zip lacks one of the four folders
        case $rc in 0|1|11) ;; *) cat "$new/.unzip.log" >&2; die "$1.zip could not be unpacked (error $rc): download it again, or free some disk space." ;; esac
    else
        for d in data paks mods art; do
            [ ! -d "$zips/$1/$d" ] || cp -R "$zips/$1/$d" "$new/" || die "copying $1 failed."
        done
    fi
}
free_gb() { df -Pk "$game" | awk 'NR==2 {print int($4 / 1048576)}'; }

data_list= stamp=
if [ -z "$data_ok" ]; then
    want=2; [ -n "$need_base" ] && want=5          # GB, unpacked; the campaigns add 6
    more=
    if has "$zips" mc2-campaigns-pt1 && has "$zips" mc2-campaigns-pt2; then more=1; want=$((want + 6)); fi
    free=$(free_gb)
    [ "$free" -ge "$want" ] || die "about $want GB free are needed in $game; there are $free GB."
    data_list=$update; [ -z "$more" ] || data_list="$campaigns $data_list"; [ -z "$need_base" ] || data_list="$base $data_list"   # the update last: it replaces files of the zips above
    [ -z "$more" ] || camp_have=1
    stamp=$update; [ -z "$camp_have" ] || stamp="$update
campaigns"
elif [ -n "$camp_dir" ]; then
    # Campaign zips that came after the first install: unpack them, then the update again (it replaces files of the campaigns).
    command -v unzip >/dev/null 2>&1 || die "the program unzip is missing; install it with your package manager."
    free=$(free_gb)
    [ "$free" -ge 8 ] || die "about 8 GB free are needed in $game; there are $free GB."
    zips=$camp_dir
    data_list="$campaigns $update"
    stamp="$update
campaigns"
fi

new_engine=; [ "$game" != "$engine" ] && [ -z "$engine_ok" ] && new_engine=1
if [ -n "$new_engine" ] || [ -n "$data_list" ]; then
    [ -n "$data_list" ] || [ "$(free_gb)" -ge 1 ] || die "about 1 GB free is needed in $game; there are $(free_gb) GB."
    take_install_lock "$game"
    # Whatever the lock says, a staging folder that a living installer unpacks into is never deleted.
    ow_pid=$(cat "$new/.owner" 2>/dev/null || true)
    if [ -n "$ow_pid" ] && owner_alive "$ow_pid"; then die "another installation is unpacking into $game; nothing was changed. Start again when it is done."; fi
    [ ! -f "$new/.ready" ] || die "an earlier update is still waiting to be finished; everything was kept. Start the game again, then update again."
    rm -rf "$new"
    mkdir -p "$new/.mc2-factory"
    new_open=$new
    printf '%s\n' "$ti_owner" > "$new/.owner"
    for z in $data_list; do unpack "$z"; done
    [ -z "$need_base" ] || [ -z "$data_list" ] || base_whole "$new" || die "the base zips are incomplete (stock, textures and sound are needed): download mc2-base-pt1 and mc2-base-pt2 again, or extract them completely."
    [ -z "$data_list" ] || [ -s "$new/paks/extras.mc2pak" ] || die "The update is incomplete. Download $update.zip or extract it completely."
    [ -z "$stamp" ] || printf '%s\n' "$stamp" > "$new/.mc2-data"
    [ -z "$new_engine" ] || say "Copying the program ..."
    # Program and shaders belong together and a running program is never written to: the new files are copied beside the old
    # ones into .mc2-new first, then each is put in place by rename, mc2 last (finish_swap). An interrupted swap is finished by
    # run-mc2 and launch.sh at the next start.
    [ -z "$new_engine" ] || for item in "$engine"/* "$engine"/.[!.]*; do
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
    [ -z "$new_engine" ] || for name in system.cfg hiprefs.cfg minprefs.cfg; do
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
    # Bundled mods: .mc2-mods.sha records the sha256 of every mod file this installer shipped. A file the player changed stays and the new
    # one is laid beside it as .new; a file with no record (installed by 0.2.1 or older) is replaced and the old one kept beside it as .old.
    if [ -d "$new/mods" ]; then
        ( cd -- "$new" && find mods -type f ) > "$new/.mods.list" || die "the list of mod files could not be built."
        : > "$new/.mc2-mods.sha"
        while IFS= read -r mf; do
            new_sum=$(sha_of "$new/$mf")
            printf '%s  %s\n' "$new_sum" "$mf" >> "$new/.mc2-mods.sha"
            [ -f "$game/$mf" ] && [ ! -L "$game/$mf" ] || continue
            have_sum=$(sha_of "$game/$mf")
            [ "$have_sum" != "$new_sum" ] || continue
            old_sum=$(FILE=$mf awk '{ n = $0; sub(/^[^ ]+  /, "", n); if (n == ENVIRON["FILE"]) { print $1; exit } }' "$game/.mc2-mods.sha" 2>/dev/null || true)
            if [ -z "$old_sum" ]; then
                sidecar "$mf" old "$have_sum"
                [ -z "$sc_name" ] || cp "$game/$mf" "$new/$sc_name" || die "keeping the old $mf failed."
            elif [ "$have_sum" != "$old_sum" ]; then
                sidecar "$mf" new "$new_sum"
                if [ -n "$sc_name" ]; then mv "$new/$mf" "$new/$sc_name" || die "keeping your changed $mf failed."; else rm -f "$new/$mf"; sc_name=$mf.new; fi
                say "Kept your changed $mf; the new version of this release is beside it as $sc_name."
            fi
        done < "$new/.mods.list"
        # A campaign-only pass does not stage the engine's bundled mods.
        if [ -f "$game/.mc2-mods.sha" ]; then
            awk 'FILENAME == ARGV[1] { seen[$0]=1; next } !(substr($0,67) in seen)' \
                "$new/.mods.list" "$game/.mc2-mods.sha" >> "$new/.mc2-mods.sha" || die "Keeping the mod file records failed."
        fi
        rm -f "$new/.mods.list"
    fi
    cp "$engine/PACKAGE.txt" "$new/.mc2-engine"
    [ -z "$new_engine" ] || : > "$new/.prune"
    # The list: run-mc2 first, mc2 and the stamps last (then install.sh, the finisher itself). A list that cannot be built stops the update.
    ( cd -- "$new" && find . \( -type f -o -type l \) ) > "$new/.list.raw" || die "the list of new files could not be built."
    [ -s "$new/.list.raw" ] || die "the list of new files is empty."
    # sed, sort and grep run as separate checked steps: a failed sort must not leave an empty list that prunes every old file.
    sed 's|^\./||' "$new/.list.raw" > "$new/.list.sed" || die "the list of new files could not be built."
    LC_ALL=C sort "$new/.list.sed" > "$new/.list.sorted" || die "the list of new files could not be sorted."
    [ "$(wc -l < "$new/.list.sorted")" -eq "$(wc -l < "$new/.list.raw")" ] || die "the sorted list of new files lost entries."
    grep -vxF -e run-mc2 -e mc2 -e .mc2-engine -e .mc2-data -e install.sh -e .list.raw -e .list.sed -e .list.sorted -e .unzip.log -e .owner -e .prune "$new/.list.sorted" > "$new/.list.body" || [ $? -eq 1 ] || die "the list of new files could not be filtered."
    { [ ! -e "$new/run-mc2" ] || echo run-mc2; cat "$new/.list.body"; [ ! -e "$new/mc2" ] || echo mc2; [ ! -e "$new/.mc2-data" ] || echo .mc2-data; echo .mc2-engine; [ ! -e "$new/install.sh" ] || echo install.sh; } > "$new/.list.tmp" || die "the list of new files could not be written."
    # Every staged file but the bookkeeping ones must be in the final list before .ready lets the swap prune anything.
    listed=$(wc -l < "$new/.list.tmp"); staged=$(grep -cvxF -e .list.raw -e .list.sed -e .list.sorted -e .unzip.log -e .owner -e .prune "$new/.list.sorted" || true)
    [ "$listed" -ge "$staged" ] || die "the list of new files does not cover every staged file."
    rm -f "$new/.list.raw" "$new/.list.sed" "$new/.list.sorted" "$new/.list.body"
    ( cd -- "$new" && while IFS= read -r sum_name; do
        if [ -L "$sum_name" ]; then printf '%s %s\n' "- -" "$sum_name"; else printf '%s %s\n' "$(cksum < "$sum_name")" "$sum_name"; fi
    done < .list.tmp ) > "$new/.sums" || die "the checksums of the new files could not be built."
    mv "$new/.list.tmp" "$new/.list"
    sync_disk                                          # the new files and the list reach the disk before .ready says they are whole
    : > "$new/.ready.tmp"
    mv "$new/.ready.tmp" "$new/.ready"
    sync_disk
    new_open=
    finish_swap "$game"
    rm -f "$game/.mc2-base-unfinished"                 # the base data stands whole now
    release_install
fi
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
