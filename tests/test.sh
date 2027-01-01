#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Host checks, no console or PS5 SDK needed. Run tools/build.sh sources first (it fetches
# the pinned prospero-win the checks build against).
#
#   tests/test.sh [--shots]      --shots: also draws every screen into .build/tests/shots/
#                                (PC5_SHOTS_LANG=de, ja, ...: in that language, tests/shots.c)
#
# PC5_BUILD_DIR names the build's folder when it isn't .build/, as for tools/build.sh.
#
# The checks are parts that run side by side (at the end, which waits for which); each part's
# output is shown when all are done, in the order below, and a part that fails fails the run,
# by name. Their logs stay in .build/tests/parts/. PC5_TEST_JOBS: compilers at once in a part
# (the processors by default).
#
# PC5 writes its files through to the disk (fsync), so on a disk test_pc5 mostly waits for the
# file system's journal: the games, saves and logs the checks make go into memory (/dev/shm)
# when it has room, and are removed at the end. PC5_TEST_IN_MEMORY=0 keeps them in
# .build/tests/work/, as they were, to look at after a run.
set -euo pipefail
here=$(realpath -- "$(dirname -- "$0")/..")
B=$(realpath -m -- "${PC5_BUILD_DIR:-$here/.build}")
PW=$B/prospero-win
out=$B/tests
[[ -f $PW/native/pc5_ui.c ]] || { echo "run tools/build.sh sources first" >&2; exit 2; }
rm -rf "$out" && mkdir -p "$out/parts"
cd "$here"
shots=0
[[ ${1:-} == --shots ]] && shots=1
parallel=${PC5_TEST_JOBS:-$(nproc 2>/dev/null || echo 4)}
logs=$out/parts

# Where the checks' games, saves and logs go: memory with 4 GB free, else the build's folder.
scratch=$out
if [[ ${PC5_TEST_IN_MEMORY:-1} != 0 && -d /dev/shm && -w /dev/shm ]] &&
    (( $(df -Pk /dev/shm | awk 'NR == 2 { print $4 }') > 4 * 1024 * 1024 )); then
    scratch=$(mktemp -d /dev/shm/pc5-tests.XXXXXX)
fi
work=$scratch/work
mkdir -p "$work"
trap 'kill $(jobs -p) 2>/dev/null || true; [[ $scratch == "$out" ]] || rm -rf "$scratch"' EXIT

# sce_sys/param.json's contentVersion is PC5's version (2.2.6 as 02.002.006): the console and the
# store see an update by it, and 2.2.5 was published with 2.2.4's.
version=$(sed -n 's/^#define PC5_VERSION "\(.*\)"/\1/p' title/pc5.h)
content=$(python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))["contentVersion"])' sce_sys/param.json)
IFS=. read -r major minor patch <<<"${version%%-*}"   # a test version's suffix: 2.3.1-programs-test is 2.3.1
[[ $content == "$(printf '%02d.%03d.%03d' "$major" "$minor" "$patch")" ]] ||
    { echo "sce_sys/param.json's contentVersion $content isn't PC5 $version's" >&2; exit 1; }

upstream=("$PW/src/pw_game_profile.c" "$PW/src/pw_app_profile.c" "$PW/src/pw_profile_catalog.c"
          "$PW/native/pw_wine_library.c" "$PW/src/pw_result.c")
common=(-std=c11 -Wall -Wextra -Wpedantic -Werror -D_DEFAULT_SOURCE -Ititle -I"$PW/src" -I"$PW/native" -I"$PW/include"
        -I"$PW/wine/ps5" -DFRIBIDI_LIB_STATIC -Ithird_party/fribidi-1.0.18/lib -Ithird_party/fribidi-1.0.18/pc5-config)
# All programs that draw text use the exact same joining and bidi implementation.
text_sources=(title/pc5_bidi.c "$out/fribidi/libfribidi-pc5.a")
# mbedTLS built for this computer: PC5's Steam code (its AES and RSA) and the HTTPS client's tests.
mbedtls=$(ls -d "$B"/mbedtls-*/ | head -1)
config='-DMBEDTLS_USER_CONFIG_FILE="pc5_mbedtls_config.h"'
# PC5's code, with every buffer on the heap so the sanitizers see it, against prospero-win's own
# profile parser and library loader: built once, for test_pc5, test_cleanup, test_net and the
# Steam checks, which build it the same way.
checked=("${common[@]}" -I"$mbedtls/include" "$config" -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -DPC5_HEAP_ONLY)
pc5_sources=(title/pc5_base.c title/pc5_controls.c title/pc5_cover.c title/pc5_draw.c title/pc5_game.c title/pc5_image.c title/pc5_json.c \
    title/pc5_library.c title/pc5_logs.c title/pc5_matrix.c title/pc5_pe.c title/pc5_settings.c title/pc5_source.c \
    title/pc5_stb.c title/pc5_ui.c title/pc5_update.c title/pc5_home.c title/pc5_psfwd.c title/pc5_zip.c title/pc5_qr.c title/pc5_report.c title/pc5_play.c \
    title/pc5_upgrade.c title/pc5_sound.c title/pc5_video.c title/pc5_appearance.c title/pc5_compat.c title/pc5_look.c title/pc5_backgrounds.c title/pc5_tile.c title/pc5_dds.c title/pc5_files.c title/pc5_textdoc.c title/pc5_parental.c title/pc5_ftp.c title/pc5_web.c title/pc5_cab.c title/pc5_msi.c title/pc5_steam.c title/pc5_gog.c title/pc5_gog_plan.c title/pc5_gog_fetch.c title/pc5_gog_job.c title/pc5_gog_play.c title/pc5_epic.c title/pc5_epic_manifest.c title/pc5_epic_job.c title/pc5_lzma.c title/pc5_inno.c title/pc5_gamezip.c title/pc5_zstd.c title/pc5_steam_wire.c title/pc5_steam_crypto.c title/pc5_steam_cm.c title/pc5_steam_online.c title/pc5_steam_auth.c title/pc5_steam_app.c title/pc5_steam_depot.c title/pc5_steam_job.c title/pc5_net.c title/pc5_identity.c title/pc5_i18n.c title/pc5_child_wire.c tests/pc5_ftp_host.c "${upstream[@]}" title/pc5_bidi.c)
# PC5's page for a browser (pc5_web.c) served alone, for Python's urllib.
web_flags=("${common[@]}" -I"$mbedtls/include" "$config" -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -DPC5_WEB_SERVE)
web_sources=(tests/pc5_ftp_host.c \
    title/pc5_web.c title/pc5_ftp.c title/pc5_base.c title/pc5_controls.c title/pc5_cover.c title/pc5_draw.c title/pc5_game.c \
    title/pc5_image.c title/pc5_json.c title/pc5_library.c title/pc5_logs.c title/pc5_matrix.c title/pc5_pe.c title/pc5_settings.c \
    title/pc5_source.c title/pc5_stb.c title/pc5_update.c title/pc5_home.c title/pc5_psfwd.c title/pc5_zip.c title/pc5_qr.c \
    title/pc5_report.c title/pc5_play.c title/pc5_upgrade.c title/pc5_sound.c title/pc5_video.c title/pc5_appearance.c title/pc5_compat.c title/pc5_look.c title/pc5_backgrounds.c title/pc5_tile.c title/pc5_dds.c \
    title/pc5_files.c title/pc5_textdoc.c title/pc5_cab.c title/pc5_msi.c title/pc5_steam.c title/pc5_gog.c title/pc5_gog_plan.c title/pc5_gog_fetch.c title/pc5_gog_job.c title/pc5_gog_play.c title/pc5_epic.c title/pc5_epic_manifest.c title/pc5_epic_job.c title/pc5_lzma.c title/pc5_inno.c title/pc5_gamezip.c title/pc5_zstd.c title/pc5_steam_wire.c title/pc5_steam_crypto.c title/pc5_steam_cm.c title/pc5_steam_online.c title/pc5_steam_auth.c title/pc5_steam_app.c title/pc5_steam_depot.c title/pc5_steam_job.c title/pc5_net.c title/pc5_identity.c title/pc5_i18n.c "${upstream[@]}" title/pc5_bidi.c)

# --- Running side by side --------------------------------------------------------------------

names=() pids=()
# part NAME [after PART...] -- COMMAND...: COMMAND in the background, once the parts named have
# passed, its output to parts/NAME.log; parts/NAME.status has its exit status when it ends.
part() {
    local name=$1 wanted=()
    shift
    if [[ $1 == after ]]; then
        shift
        while [[ $1 != -- ]]; do wanted+=("$1"); shift; done
    fi
    shift
    (
        trap 'status=$?; kill $(jobs -p) 2>/dev/null || true; echo "$status" > "$logs/$name.status"' EXIT
        after "${wanted[@]}"
        "$@"
    ) > "$logs/$name.log" 2>&1 &
    names+=("$name") pids+=($!)
}
after() {
    local other
    for other; do
        until [[ -s $logs/$other.status ]]; do sleep 0.2; done
        [[ $(<"$logs/$other.status") == 0 ]] || { echo "(not run: it needs $other, which failed)"; return 1; }
    done
}
# low COMMAND...: COMMAND on a lower priority, with all it starts.
low() { renice -n 10 -p "$BASHPID" >/dev/null; "$@"; }
# parts: waits for them all and shows their output in order; fails if one did, naming it.
parts() {
    local i failed=()
    for i in "${!pids[@]}"; do
        wait "${pids[$i]}" || failed+=("${names[$i]}")
        cat "$logs/${names[$i]}.log"
    done
    if (( ${#failed[@]} )); then
        echo "tests/test.sh: failed: ${failed[*]} (each one's output above, and in $logs/)" >&2
        exit 1
    fi
}
# each COMMAND...: COMMAND in the background, at most $parallel at once (inside a part);
# each_wait: waits for them, and fails if one did.
each() {
    local failed=$logs/$BASHPID.each
    while (( $(jobs -rp | wc -l) >= parallel )); do wait -n || true; done
    { "$@" || echo "failed: $*" >> "$failed"; } &
}
each_wait() {
    wait
    [[ ! -s $logs/$BASHPID.each ]] || { cat "$logs/$BASHPID.each"; return 1; }
}
# objects DIR FLAGS... -- SOURCES...: each source built into DIR/its name.o, $parallel at once.
objects() {
    local dir=$1 flags=() source
    shift
    while [[ $1 != -- ]]; do flags+=("$1"); shift; done
    shift
    mkdir -p "$dir"
    for source; do each cc "${flags[@]}" -c "$source" -o "$dir/$(basename "$source" .c).o"; done
    each_wait
}
# objects_of DIR SOURCES...: the objects' paths, in the sources' order (a library as it is).
objects_of() {
    local dir=$1 source
    shift
    for source; do
        case $source in *.c) echo "$dir/$(basename "$source" .c).o" ;; *) echo "$source" ;; esac
    done
}

# --- The parts -------------------------------------------------------------------------------

# What the tests read: Windows programs (MinGW), made-up covers, the font atlas.
make_programs() { python3 tests/make-test-programs.py "$out/programs" >/dev/null; }
make_covers() { python3 tests/make-sample-covers.py "$out/covers" >/dev/null; }
# The translations' template is the sources' and every lang/*.po is merged with it; the font
# atlas has their letters, and Chinese, Japanese and Korean their own files where the build
# fetched their fonts (tools/build.sh sources); the .po files beside it, as the app has them.
check_translations() { python3 tools/update-po.py --check; }
# The issue Actions' scripts (.github/scripts).
check_github_scripts() { python3 tests/test_github_scripts.py >/dev/null; }
make_fonts() {
    local cjk=()
    [[ -f $B/downloads/DroidSansFallbackFull.ttf ]] && cjk+=(--cjk "$B/downloads/DroidSansFallbackFull.ttf")
    [[ -f $B/downloads/NotoSansKR-Regular.otf && -f $B/downloads/NotoSansKR-Bold.otf ]] &&
        cjk+=(--korean "$B/downloads/NotoSansKR-Regular.otf" "$B/downloads/NotoSansKR-Bold.otf")
    python3 tools/make-font.py "$out/fonts.bin" --lang lang "${cjk[@]}" >/dev/null
    mkdir -p "$out/lang" && cp lang/*.po "$out/lang/"
    # PC5's own pictures beside the fonts, as the app has them (pc5/ui/)
    mkdir -p "$out/ui" && cp art/ui/* "$out/ui/"
}
make_fribidi() { bash tools/build-fribidi.sh "$out/fribidi" cc ar; }
make_mbedtls() {
    objects "$out/mbedtls" -std=c99 -O1 -I"$mbedtls/include" -I"$mbedtls/library" -Ititle "$config" -- "$mbedtls"/library/*.c
    ar rcs "$out/libmbedtls-pc5.a" "$out"/mbedtls/*.o
}
make_pc5_objects() {
    objects "$out/obj" "${checked[@]}" -- tests/test_pc5.c tests/test_cleanup.c tests/test_net.c tests/test_steam_download.c \
        tests/test_steam_online.c "${pc5_sources[@]}"
}
make_web_objects() { objects "$out/obj-web" "${web_flags[@]}" -- "${web_sources[@]}"; }
# link NAME SOURCES...: $out/NAME from the objects of SOURCES (made by make_pc5_objects).
link() {
    local name=$1 objects
    shift
    mapfile -t objects < <(objects_of "$out/obj" "$@")
    cc "${checked[@]}" "${objects[@]}" -lm -lpthread -o "$out/$name"
}

check_rtl() {
    cc "${common[@]}" -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -DPC5_HEAP_ONLY \
        tests/test_bidi.c title/pc5_base.c "${text_sources[@]}" -lm -lpthread -o "$out/test_bidi"
    cc "${common[@]}" -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all \
        tests/test_ui_rtl.c title/pc5_base.c title/pc5_draw.c title/pc5_image.c title/pc5_stb.c "${text_sources[@]}" -lm -lpthread -o "$out/test_ui_rtl"
    "$out/test_ui_rtl" "$out/fonts.bin"
    "$out/test_bidi"
}

check_pc5() {
    link test_pc5 tests/test_pc5.c "${pc5_sources[@]}" "$out/fribidi/libfribidi-pc5.a" "$out/libmbedtls-pc5.a"
    "$out/test_pc5" "$work" tests/fixtures "$out/programs" "$out/covers" "$out/fonts.bin"
    # Game maintenance › Clean up, and a game's own pictures going with it: nothing of an installed game goes.
    link test_cleanup tests/test_cleanup.c "${pc5_sources[@]}" "$out/fribidi/libfribidi-pc5.a" "$out/libmbedtls-pc5.a"
    "$out/test_cleanup" "$work"
    # The zip PC5 wrote (pc5_zip.c) opens as any zip does, with what was put in it.
    python3 -c "import sys, zipfile
z = zipfile.ZipFile(sys.argv[1]); assert z.testzip() is None
assert z.read('text.log') == bytes(b'PC5 log line, repeated.\\n'[i % 24] for i in range(40000))
assert z.read('game/users/prospero/noise.dmp') == bytes((((i * 2654435761) & 0xffffffff) >> 13) & 255 for i in range(3000))
assert z.read('empty.txt') == b'' and z.read('k\\u00e4ytt\\u00e4j\\u00e4.txt') == b'x'
for kept in sys.argv[2:]: assert zipfile.ZipFile(kept).testzip() is None" "$work/zip-test.zip" "$work"/logs-root/logs/*.zip
}

# The INSTALL folder's FTP server as a client sees it: Python's ftplib against a server of its own.
check_ftp() {
    cc "${common[@]}" -O2 -DPC5_FTP_SERVE tests/pc5_ftp_host.c title/pc5_ftp.c title/pc5_base.c -lm -lpthread -o "$out/ftp-serve"
    timeout 120 python3 -I tests/test_ftp.py "$out/ftp-serve" "$out"
}

# The HDMI mode for an ultrawide game, asked of a pretend uw-patcher (a port of its own).
check_hdmi() {
    cc "${common[@]}" -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -DUW_HDMI_PORT=19441 \
        tests/test_hdmi.c title/pc5_hdmi.c -lpthread -o "$out/test_hdmi"
    timeout 60 "$out/test_hdmi"
    # PC5's own screens on that output: the title's presenter against a pretend VideoOut.
    cc "${common[@]}" -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all \
        -Wno-misleading-indentation tests/test_screen.c "$PW/native/pw_videoout_ps5.c" "$PW/src/pw_present.c" -o "$out/test_screen"
    timeout 60 "$out/test_screen"
}

# PC5's page for a browser and the loading screen's art, in C, made from their files as they are now.
check_generated() {
    python3 tools/make-web-page.py "$out/pc5_web_page.h"
    cmp -s "$out/pc5_web_page.h" title/pc5_web_page.h || { echo "title/pc5_web_page.h is older than its .html: run tools/make-web-page.py" >&2; exit 1; }
    python3 tools/make-loading-art.py "$out/pc5_loading_art.h"
    cmp -s "$out/pc5_loading_art.h" title/pc5_loading_art.h || { echo "title/pc5_loading_art.h is older than art/loading.jpg: run tools/make-loading-art.py" >&2; exit 1; }
}
# PC5's page for a browser as one sees it: Python's urllib against a server of its own, on a
# copy of the games test_pc5 installed.
check_web() {
    local objects
    mapfile -t objects < <(objects_of "$out/obj-web" "${web_sources[@]}" "$out/fribidi/libfribidi-pc5.a" "$out/libmbedtls-pc5.a")
    cc "${web_flags[@]}" "${objects[@]}" -lm -lpthread -o "$out/web-serve"
    timeout 300 python3 -I tests/test_web.py "$out/web-serve" "$out" "$work/data/prospero-win"
    python3 tests/test_arabic_web.py "$out/web-serve" "$out" "$work/data/prospero-win" "$out/arabic-web"
}

# The HTTPS client, with mbedTLS built for this computer, against a local server: a
# certificate from a test CA (trusted), one from nobody (refused), redirects, chunks.
check_net() {
    mkdir -p "$out/tls"
    (
        cd "$out/tls"
        openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -keyout ca.key -out ca.pem -days 2 \
            -subj "/CN=PC5 Test CA" -addext "basicConstraints=critical,CA:TRUE" -addext "keyUsage=critical,keyCertSign" 2>/dev/null
        openssl req -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -keyout server.key -out server.csr \
            -subj "/CN=localhost" 2>/dev/null
        printf "subjectAltName=DNS:localhost\nbasicConstraints=CA:FALSE\nextendedKeyUsage=serverAuth\n" > ext.cnf
        openssl x509 -req -in server.csr -CA ca.pem -CAkey ca.key -CAcreateserial -out server.pem -days 2 \
            -extfile ext.cnf 2>/dev/null
        openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -nodes -keyout spare.key -out spare.pem -days 2 \
            -subj "/CN=PC5 Spare CA" -addext "basicConstraints=critical,CA:TRUE" 2>/dev/null
        openssl req -x509 -newkey rsa:2048 -nodes -keyout other.key -out other.pem -days 2 -subj "/CN=localhost" \
            -addext "subjectAltName=DNS:localhost" 2>/dev/null
    )
    link test_net tests/test_net.c title/pc5_net.c title/pc5_base.c "$out/libmbedtls-pc5.a"
    # The servers end with the part.
    python3 tests/https_server.py 18443 "$out/tls/server.pem" "$out/tls/server.key" "$out/tls/ready1" 2>/dev/null &
    python3 tests/https_server.py 18444 "$out/tls/other.pem" "$out/tls/other.key" "$out/tls/ready2" 2>/dev/null &
    for _ in $(seq 100); do [[ -f $out/tls/ready1 && -f $out/tls/ready2 ]] && break; sleep 0.1; done
    "$out/test_net" "$out/tls/spare.pem" "$out/tls/ca.pem" 18443 18444 2>/dev/null
}

# PC5's Steam download (several chunks at once) and its choice of content servers, against a depot
# made up in memory; the job's file is included by the test, as its download() is its own.
check_steam_download() {
    link test_steam_download tests/test_steam_download.c title/pc5_base.c title/pc5_json.c title/pc5_lzma.c title/pc5_zstd.c title/pc5_cab.c title/pc5_zip.c title/pc5_stb.c title/pc5_net.c title/pc5_steam_wire.c title/pc5_steam_crypto.c title/pc5_steam_cm.c title/pc5_steam_auth.c title/pc5_steam_app.c title/pc5_steam_depot.c "$out/libmbedtls-pc5.a"
    "$out/test_steam_download" "$scratch/steam-download"
}
# PC5's Steam Online bridge: the tickets it gives the steam_api64.dll proxy, with Steam made up.
check_steam_online() {
    link test_steam_online tests/test_steam_online.c title/pc5_base.c title/pc5_json.c title/pc5_lzma.c title/pc5_zstd.c title/pc5_cab.c title/pc5_zip.c title/pc5_stb.c title/pc5_net.c title/pc5_steam_wire.c title/pc5_steam_crypto.c title/pc5_steam_cm.c title/pc5_steam_auth.c title/pc5_steam_online.c "$out/libmbedtls-pc5.a"
    "$out/test_steam_online" "$scratch/steam-online"
}

check_wine() {
# Wine patch 0935: the MOVs through %fs: that Wine's handler does when the kernel didn't apply
# an FS base repair, taken from Wine's signal_x86_64.c with prospero-win's patches applied
# (tools/build.sh sources fetches Wine; without it the check is left out, and says so).
wine=$PW/.deps/wine/source
if [[ -f $wine/dlls/ntdll/unix/signal_x86_64.c ]]; then
    mkdir -p "$out/wine-fs/dlls/ntdll/unix"
    cp "$wine/dlls/ntdll/unix/signal_x86_64.c" "$wine/dlls/ntdll/unix/unix_private.h" "$out/wine-fs/dlls/ntdll/unix/"
    for patch in "$PW"/wine/patches/*.patch; do
        grep -q '^+++ b/dlls/ntdll/unix/\(signal_x86_64\.c\|unix_private\.h\)' "$patch" || continue
        # Not a repository's: inside one (a build folder in the PC5 repo), git apply would skip
        # every file outside the folder's path in it, quietly.
        GIT_CEILING_DIRECTORIES=$out git -C "$out/wine-fs" apply --include=dlls/ntdll/unix/signal_x86_64.c \
            --include=dlls/ntdll/unix/unix_private.h "$patch"
    done
    awk '/^static BOOL pw_has_modrm/{p=1} /^static BOOL pw_repair_guest_fs/{p=0} p' \
        "$out/wine-fs/dlls/ntdll/unix/signal_x86_64.c" > "$out/wine-fs/fs_funcs.c"
    grep -q pw_emulate_fs_mov "$out/wine-fs/fs_funcs.c" || { echo "test_wine_fs: Wine patch 0935 isn't applied" >&2; exit 1; }
    cc -std=c11 -Wall -Wextra -Werror -Wno-unused-function -I"$out/wine-fs" tests/test_wine_fs.c -o "$out/test_wine_fs"
    "$out/test_wine_fs"
else
    echo "test_wine_fs: left out, no Wine source at $wine (tools/build.sh sources fetches it)"
fi

# Wine patch 1006: the color converter and the video processor convert on one thread, so a
# game's videos aren't black when swscale's threads can't start (Sacred 2 Remastered, #441).
if [[ -f $wine/dlls/colorcnv/color_converter.c ]]; then
    video=(dlls/colorcnv/color_converter.c dlls/msvproc/video_processor.c)
    for file in "${video[@]}"; do mkdir -p "$out/wine-video/$(dirname "$file")"; cp "$wine/$file" "$out/wine-video/$file"; done
    for patch in "$PW"/wine/patches/*.patch; do
        grep -q '^+++ b/dlls/\(colorcnv/color_converter\|msvproc/video_processor\)\.c' "$patch" || continue
        GIT_CEILING_DIRECTORIES=$out git -C "$out/wine-video" apply --include="${video[0]}" --include="${video[1]}" "$patch"
    done
    for file in "${video[@]}"; do
        grep -q 'av_opt_set_int(impl->context, "threads", 1, 0);' "$out/wine-video/$file" &&
            ! grep -q '"threads", 0' "$out/wine-video/$file" ||
            { echo "test_wine_video: $file converts on more than one thread (Wine patch 1006, #441)" >&2; exit 1; }
    done
    echo "test_wine_video: the color converter and the video processor convert on one thread: passed"
else
    echo "test_wine_video: left out, no Wine source at $wine (tools/build.sh sources fetches it)"
fi

# Wine patch 1008: a video stream without an average frame rate gets FFmpeg's (Resident Evil 2's
# WMV movies, #454).
if [[ -f $wine/dlls/winedmo/unix_demuxer.c ]]; then
    mkdir -p "$out/wine-demuxer/dlls/winedmo"
    cp "$wine/dlls/winedmo/unix_demuxer.c" "$out/wine-demuxer/dlls/winedmo/unix_demuxer.c"
    for patch in "$PW"/wine/patches/*.patch; do
        grep -q '^+++ b/dlls/winedmo/unix_demuxer\.c' "$patch" || continue
        GIT_CEILING_DIRECTORIES=$out git -C "$out/wine-demuxer" apply --include=dlls/winedmo/unix_demuxer.c "$patch"
    done
    grep -q 'fps = stream->r_frame_rate' "$out/wine-demuxer/dlls/winedmo/unix_demuxer.c" ||
        { echo "test_wine_demuxer: a video's frame rate is 0 when its container gives none (Wine patch 1008, #454)" >&2; exit 1; }
    echo "test_wine_demuxer: a video without an average frame rate gets FFmpeg's: passed"
else
    echo "test_wine_demuxer: left out, no Wine source at $wine (tools/build.sh sources fetches it)"
fi

# Wine patch 1009 (Leo Lobato's 0975): a decommitted page beside protected ones is cleared through
# its whole host page, so VirtualFree doesn't fault inside the system call (NW.js games, #610).
if [[ -f $wine/dlls/ntdll/unix/virtual.c ]]; then
    mkdir -p "$out/wine-virtual/dlls/ntdll/unix"
    cp "$wine/dlls/ntdll/unix/virtual.c" "$out/wine-virtual/dlls/ntdll/unix/virtual.c"
    for patch in "$PW"/wine/patches/*.patch; do
        grep -q '^+++ b/dlls/ntdll/unix/virtual\.c' "$patch" || continue
        GIT_CEILING_DIRECTORIES=$out git -C "$out/wine-virtual" apply --include=dlls/ntdll/unix/virtual.c "$patch"
    done
    awk '/^static NTSTATUS clear_committed_pages/,/^}/' "$out/wine-virtual/dlls/ntdll/unix/virtual.c" |
        grep -q 'host_page = ROUND_ADDR( page, host_page_mask );' ||
        { echo "test_wine_decommit: a decommitted page beside protected ones isn't opened through its host page (Wine patch 1009, #610)" >&2; exit 1; }
    echo "test_wine_decommit: a decommitted page beside protected ones is cleared: passed"
else
    echo "test_wine_decommit: left out, no Wine source at $wine (tools/build.sh sources fetches it)"
fi

# Wine patches 1010-1012 (Leo Lobato's 1006, 1001 and fc7f6ba): raw input lists a mouse and a
# keyboard (Unreal Engine sees the pointer), the D3DX effect compiler compiles a function, and
# msvcp80/90's ctype<char>::narrow is native's vtable jump (games with rebuilt imports).
if [[ -f $wine/dlls/win32u/rawinput.c ]]; then
    leo=(dlls/win32u/rawinput.c dlls/d3dx9_36/effect.c dlls/msvcp90/locale.c dlls/msvcp90/msvcp90.spec dlls/msvcp80/msvcp80.spec)
    for file in "${leo[@]}"; do mkdir -p "$out/wine-leo/$(dirname "$file")"; cp "$wine/$file" "$out/wine-leo/$file"; done
    for patch in "$PW"/wine/patches/*.patch; do
        grep -q '^+++ b/dlls/\(win32u/rawinput\.c\|d3dx9_36/effect\.c\|msvcp90/locale\.c\|msvcp90/msvcp90\.spec\|msvcp80/msvcp80\.spec\)' "$patch" || continue
        GIT_CEILING_DIRECTORIES=$out git -C "$out/wine-leo" apply $(printf -- '--include=%s ' "${leo[@]}") "$patch"
    done
    grep -q 'add_driver_device( WINE_MOUSE_HANDLE, RIM_TYPEMOUSE' "$out/wine-leo/dlls/win32u/rawinput.c" ||
        { echo "test_wine_leo: raw input lists no mouse on the console (Wine patch 1010)" >&2; exit 1; }
    grep -q 'effect_compiler_has_function' "$out/wine-leo/dlls/d3dx9_36/effect.c" ||
        { echo "test_wine_leo: the D3DX effect compiler's CompileShader is a stub (Wine patch 1011)" >&2; exit 1; }
    grep -q 'ctype_char_narrow_vtbl' "$out/wine-leo/dlls/msvcp90/msvcp90.spec" &&
        grep -q 'ctype_char_narrow_vtbl' "$out/wine-leo/dlls/msvcp80/msvcp80.spec" ||
        { echo "test_wine_leo: ctype<char>::narrow isn't native's vtable jump (Wine patch 1012)" >&2; exit 1; }
    echo "test_wine_leo: raw input's mouse and keyboard, the effect compiler and narrow(): passed"
else
    echo "test_wine_leo: left out, no Wine source at $wine (tools/build.sh sources fetches it)"
fi

# Wine patch 1013: an ASF (WMV) video keeps the frame rate its file states, or FFmpeg's guess
# while it is a real one, instead of 0/1 (Resident Evil 2 crashed reading it at its films, #454).
if [[ -f $wine/dlls/winegstreamer/main.c ]]; then
    mkdir -p "$out/wine-gst/dlls/winegstreamer"
    for patch in "$PW"/wine/patches/*.patch; do
        grep -q '^+++ b/dlls/winegstreamer/ffmpeg_parser\.c' "$patch" || continue
        GIT_CEILING_DIRECTORIES=$out git -C "$out/wine-gst" apply --include=dlls/winegstreamer/ffmpeg_parser.c "$patch"
    done
    awk '/^static struct wg_parser_stream \*create_stream/,/^}/' "$out/wine-gst/dlls/winegstreamer/ffmpeg_parser.c" |
        grep -q 'av_q2d(fps) <= 240.0' ||
        { echo "test_wine_asf_rate: an ASF video's frame rate is still 0/1 (Wine patch 1013, #454)" >&2; exit 1; }
    echo "test_wine_asf_rate: an ASF video keeps its frame rate: passed"
else
    echo "test_wine_asf_rate: left out, no Wine source at $wine (tools/build.sh sources fetches it)"
fi

# Wine patch 1126: the MPEG-1 splitter takes MPEG-1 video and Video CD streams, which FFmpeg demuxes
# (The King of Fighters XIII's intro, #991), and gives a stream FFmpeg decodes itself decoded.
if [[ -f $wine/dlls/winegstreamer/quartz_parser.c ]]; then
    mkdir -p "$out/wine-mpeg1/dlls/winegstreamer"
    cp "$wine/dlls/winegstreamer/quartz_parser.c" "$out/wine-mpeg1/dlls/winegstreamer/"
    for patch in "$PW"/wine/patches/*.patch; do
        grep -q '^+++ b/dlls/winegstreamer/quartz_parser\.c' "$patch" || continue
        GIT_CEILING_DIRECTORIES=$out git -C "$out/wine-mpeg1" apply --include=dlls/winegstreamer/quartz_parser.c "$patch"
    done
    parser=$out/wine-mpeg1/dlls/winegstreamer/quartz_parser.c
    awk '/^static HRESULT mpeg_splitter_sink_query_accept/,/^}/' "$parser" > "$out/wine-mpeg1/mpeg1_accept.c"
    # Its video taken decoded: a comparison (patch 1126) or a case of its own (patch 1131).
    awk '/^static BOOL mpeg_splitter_filter_init_gst/,/^}/' "$parser" | grep -Eq 'WG_MAJOR_TYPE_VIDEO(\)|:)' ||
        { echo "test_wine_mpeg1: a stream FFmpeg decodes still fails an MPEG-1 file (Wine patch 1126, #991)" >&2; exit 1; }
    cc -std=c11 -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-parameter -I"$out/wine-mpeg1" \
        tests/test_wine_mpeg1.c -o "$out/test_wine_mpeg1"
    "$out/test_wine_mpeg1"
else
    echo "test_wine_mpeg1: left out, no Wine source at $wine (tools/build.sh sources fetches it)"
fi

# Wine patch 1007: a media sample refuses a null buffer instead of crashing on its reference
# (Sacred 2 Remastered's videos, #441).
if [[ -f $wine/dlls/mfplat/sample.c ]]; then
    mkdir -p "$out/wine-sample/dlls/mfplat"
    cp "$wine/dlls/mfplat/sample.c" "$out/wine-sample/dlls/mfplat/sample.c"
    for patch in "$PW"/wine/patches/*.patch; do
        grep -q '^+++ b/dlls/mfplat/sample\.c' "$patch" || continue
        GIT_CEILING_DIRECTORIES=$out git -C "$out/wine-sample" apply --include=dlls/mfplat/sample.c "$patch"
    done
    awk '/^static HRESULT WINAPI sample_AddBuffer/,/^}/' "$out/wine-sample/dlls/mfplat/sample.c" | grep -q 'if (!buffer)' ||
        { echo "test_wine_sample: IMFSample::AddBuffer takes a null buffer (Wine patch 1007, #441)" >&2; exit 1; }
    echo "test_wine_sample: a media sample refuses a null buffer: passed"
else
    echo "test_wine_sample: left out, no Wine source at $wine (tools/build.sh sources fetches it)"
fi

# Wine patches 0985 and 0986: a name missing from a game's system32 or syswow64 is Wine's own
# file, and an open that changes it copies it in first, taken from Wine's file.c with
# prospero-win's patches applied (as for 0935 above).
if [[ -f $wine/dlls/ntdll/unix/file.c ]]; then
    mkdir -p "$out/wine-system/dlls/ntdll/unix"
    cp "$wine/dlls/ntdll/unix/file.c" "$out/wine-system/dlls/ntdll/unix/"
    for patch in "$PW"/wine/patches/*.patch; do
        grep -q '^+++ b/dlls/ntdll/unix/file\.c' "$patch" || continue
        GIT_CEILING_DIRECTORIES=$out git -C "$out/wine-system" apply --include=dlls/ntdll/unix/file.c "$patch"
    done
    for func in "static void ps5_log_missing" "static NTSTATUS ps5_wine_system_file" "static BOOL ps5_is_wine_own" "static BOOL ps5_open_changes" \
                "static NTSTATUS ps5_copy_wine_own"; do
        awk -v head="^$func[(]" '$0 ~ head {p=1} p{print} p&&/^}/{exit}' "$out/wine-system/dlls/ntdll/unix/file.c"
    done > "$out/wine-system/system_func.c"
    grep -q ps5_copy_wine_own "$out/wine-system/system_func.c" ||
        { echo "test_wine_system: Wine patch 0986 isn't applied" >&2; exit 1; }
    grep -q ps5_wine_system_file "$out/wine-system/system_func.c" ||
        { echo "test_wine_system: Wine patch 0985 isn't applied" >&2; exit 1; }
    cc -std=c11 -Wall -Wextra -Werror -I"$out/wine-system" tests/test_wine_system.c -o "$out/test_wine_system"
    "$out/test_wine_system"
else
    echo "test_wine_system: left out, no Wine source at $wine (tools/build.sh sources fetches it)"
fi

# Wine patches 0934 and 0987: NSI answers without nsiproxy.sys, with the loopback interface and
# an unplugged wired adapter, taken from Wine's nsi.c with prospero-win's patches applied.
if [[ -f $wine/dlls/nsi/nsi.c ]]; then
    mkdir -p "$out/wine-nsi/dlls/nsi"
    cp "$wine/dlls/nsi/nsi.c" "$out/wine-nsi/dlls/nsi/"
    for patch in "$PW"/wine/patches/*.patch; do
        grep -q '^+++ b/dlls/nsi/nsi\.c' "$patch" || continue
        GIT_CEILING_DIRECTORIES=$out git -C "$out/wine-nsi" apply --include=dlls/nsi/nsi.c "$patch"
    done
    awk '/^#define NSI_FALLBACK_MS_MODULEID/{p=1} /end of the PS5 fallback/{exit} p' \
        "$out/wine-nsi/dlls/nsi/nsi.c" > "$out/wine-nsi/nsi_fallback.c"
    grep -q ETHERNET_IF_INDEX "$out/wine-nsi/nsi_fallback.c" ||
        { echo "test_wine_nsi: Wine patch 0987 isn't applied" >&2; exit 1; }
    cc -std=gnu11 -Wall -Wextra -Werror -Wno-unused-function -Wno-unused-parameter -Wno-unused-variable \
        -Wno-sign-compare -fshort-wchar -D__WINESRC__ -I"$out/wine-nsi" -I"$wine/include" \
        tests/test_wine_nsi.c -o "$out/test_wine_nsi"
    "$out/test_wine_nsi"
else
    echo "test_wine_nsi: left out, no Wine source at $wine (tools/build.sh sources fetches it)"
fi

# Wine patch 1127: a write reported beside a read-only page in its 16 KiB host page (Wine patch
# 0974) that no vectored handler takes runs again with the host page whole, as on Windows, where
# the write raises nothing (#971), taken from Wine's virtual.c, exception.c and unixlib.h with
# prospero-win's patches applied.
if [[ -f $wine/dlls/ntdll/unix/virtual.c ]]; then
    sub=$out/wine-subpage
    files=(dlls/ntdll/unix/virtual.c dlls/ntdll/exception.c dlls/ntdll/unixlib.h dlls/ntdll/unix/loader.c)
    for file in "${files[@]}"; do mkdir -p "$sub/$(dirname "$file")"; cp "$wine/$file" "$sub/$file"; done
    for patch in "$PW"/wine/patches/*.patch; do
        grep -q -e '^+++ b/dlls/ntdll/unix/virtual\.c' -e '^+++ b/dlls/ntdll/exception\.c' -e '^+++ b/dlls/ntdll/unixlib\.h' \
            -e '^+++ b/dlls/ntdll/unix/loader\.c' "$patch" || continue
        GIT_CEILING_DIRECTORIES=$out git -C "$sub" apply $(printf -- '--include=%s ' "${files[@]}") "$patch"
    done
    {
        awk '/^struct subpage_unclaimed_params/,/^};/' "$sub/dlls/ntdll/unixlib.h"
        awk '/^enum ntdll_unix_funcs/,/^};/' "$sub/dlls/ntdll/unixlib.h"
        grep '^static struct { const char \*page; unsigned int steps; BOOL whole; } subpage_heat\[' "$sub/dlls/ntdll/unix/virtual.c"
        for func in "static void subpage_forget" "static BOOL subpage_whole" "static void subpage_keep_whole" \
                    "NTSTATUS virtual_subpage_unclaimed"; do
            awk -v head="^$func[(]" '$0 ~ head {p=1} p{print} p&&/^}/{exit}' "$sub/dlls/ntdll/unix/virtual.c"
        done
        awk '/^static BOOL subpage_unclaimed[(]/ {p=1} p {print} p && /^}/ {exit}' "$sub/dlls/ntdll/exception.c"
    } > "$sub/subpage_funcs.c"
    grep -q 'subpage_unclaimed( const EXCEPTION_RECORD' "$sub/subpage_funcs.c" ||
        { echo "test_wine_subpage_unclaimed: Wine patch 1127 isn't applied" >&2; exit 1; }
    # the dispatcher asks after the vectored handlers and before the frames' handlers
    awk '/^NTSTATUS WINAPI dispatch_exception[(]/ {p=1} p && /call_vectored_handlers[(]/ {v=NR}
         p && /subpage_unclaimed[(] rec [)]/ {s=NR} p && /call_seh_handlers[(]/ {h=NR} p && /^}/ {exit}
         END {exit !(v && s && h && v < s && s < h)}' "$sub/dlls/ntdll/exception.c" ||
        { echo "test_wine_subpage_unclaimed: dispatch_exception doesn't ask between the vectored and the frames' handlers" >&2; exit 1; }
    # the fault keeps the report it made, and ntdll's unix calls (64-bit and WoW64) have the call where the enum says
    awk '/^NTSTATUS virtual_handle_fault[(]/ {p=1} p && /data->subpage_report = reported;/ {f=1} p && /^}/ {exit} END {exit !f}' \
        "$sub/dlls/ntdll/unix/virtual.c" ||
        { echo "test_wine_subpage_unclaimed: virtual_handle_fault doesn't keep its report" >&2; exit 1; }
    [[ $(grep -A1 '^    system_time_precise,$' "$sub/dlls/ntdll/unix/loader.c" | grep -c '^    virtual_subpage_unclaimed,$') == 2 ]] &&
        grep -A1 '^    unix_system_time_precise,$' "$sub/dlls/ntdll/unixlib.h" | grep -q '^    unix_subpage_unclaimed,$' ||
        { echo "test_wine_subpage_unclaimed: ntdll's unix calls don't have virtual_subpage_unclaimed after system_time_precise" >&2; exit 1; }
    cc -std=c11 -Wall -Wextra -Werror -I"$sub" tests/test_wine_subpage_unclaimed.c -o "$out/test_wine_subpage_unclaimed"
    "$out/test_wine_subpage_unclaimed"
else
    echo "test_wine_subpage_unclaimed: left out, no Wine source at $wine (tools/build.sh sources fetches it)"
fi

# Wine patch 1128: a file's view that is read in pieces, or dropped, never shows anything but the
# file, whatever memory is beside it (Path of Exile 2 found zeros at the end of a file), taken
# from Wine's virtual.c with prospero-win's patches applied, as the console compiles it; and the
# free memory it goes by, from prospero-win's own source. Wine patch 1129 in the same test: a
# large shared section's memory is taken a chunk at a time as its views use it, the same chunk
# for every view (Top Spin 4 Recomp froze the console, #1079).
if [[ -f $wine/dlls/ntdll/unix/virtual.c ]]; then
    fv=$out/wine-file-views
    mkdir -p "$fv/dlls/ntdll/unix"
    cp "$wine/dlls/ntdll/unix/virtual.c" "$fv/dlls/ntdll/unix/virtual.c"
    for patch in "$PW"/wine/patches/*.patch; do
        grep -q '^+++ b/dlls/ntdll/unix/virtual\.c' "$patch" || continue
        GIT_CEILING_DIRECTORIES=$out git -C "$fv" apply --include=dlls/ntdll/unix/virtual.c "$patch"
    done
    {
        echo '#define __PROSPERO__ 1'
        awk '/^struct file_copy$/ {p=1} /^\/\* before virtual_mutex is taken: what a view/ {exit} p' "$fv/dlls/ntdll/unix/virtual.c"
        for func in "static int demand_commit_range" "NTSTATUS virtual_handle_fault"; do
            awk -v head="^$func[(]" '$0 ~ head {p=1} p{print} p&&/^}/{exit}' "$fv/dlls/ntdll/unix/virtual.c"
        done
        echo '#undef __PROSPERO__'
    } > "$fv/file_views_funcs.c"
    grep -q '^static BOOL file_view_load(' "$fv/file_views_funcs.c" ||
        { echo "test_wine_file_views: Wine patch 1128 isn't applied" >&2; exit 1; }
    cc -std=gnu11 -Wall -Wextra -Werror -Wno-sign-compare -Wno-unused-function -I"$fv" -I"$wine/include" \
        tests/test_wine_file_views.c -o "$out/test_wine_file_views"
    "$out/test_wine_file_views"
else
    echo "test_wine_file_views: left out, no Wine source at $wine (tools/build.sh sources fetches it)"
fi
# Wine patch 1129: an anonymous section wineserver doesn't keep in direct memory from the start
# (over 2 GB, or reserved and over 512 MB) is kept there as its views use it, not in a shared
# memory object, whose pages a view took all at once from the console's system pool (#1079);
# the section gives its chunks back; wineserver and ntdll know the same table.
if [[ -f $wine/server/mapping.c ]]; then
    sm=$out/wine-mapping
    mkdir -p "$sm/server"
    cp "$wine/server/mapping.c" "$sm/server/mapping.c"
    for patch in "$PW"/wine/patches/*.patch; do
        grep -q '^+++ b/server/mapping\.c' "$patch" || continue
        GIT_CEILING_DIRECTORIES=$out git -C "$sm" apply --include=server/mapping.c "$patch"
    done
    grep -q 'mapping->dmem = create_ps5_dmem_lazy_mapping( mapping->size, &unix_fd );' "$sm/server/mapping.c" ||
        { echo "test_wine_shared_sections: a large anonymous section is still a shared memory object (Wine patch 1129, #1079)" >&2; exit 1; }
    awk '/^static void ps5_dmem_backing_destroy[(]/,/^}/' "$sm/server/mapping.c" | grep -q 'entries\[j\] & ~(int64_t)1, dmem->chunk' ||
        { echo "test_wine_shared_sections: a section doesn't give its chunks back (Wine patch 1129)" >&2; exit 1; }
    grep -q 'PS5_DMEM_LAZY_MAGIC 0x505335444D454D4CULL' "$sm/server/mapping.c" &&
        grep -q 'PS5_SHARED_MAGIC 0x505335444D454D4CULL' "$fv/dlls/ntdll/unix/virtual.c" ||
        { echo "test_wine_shared_sections: wineserver and ntdll don't know the same table (Wine patch 1129)" >&2; exit 1; }
    echo "test_wine_shared_sections: a large anonymous section is direct memory taken as it is used: passed"
else
    echo "test_wine_shared_sections: left out, no Wine source at $wine (tools/build.sh sources fetches it)"
fi
cc -std=gnu11 -Wall -Wextra -Werror -Wno-unused-function -pthread -I"$PW/wine/ps5" tests/test_ps5_free_memory.c \
    "$PW/wine/ps5/pw_wine_dmem.c" "$PW/wine/ps5/pw_wine_heap.c" -o "$out/test_ps5_free_memory"
"$out/test_ps5_free_memory"

# Wine patches 0911 and 0979: the windows that take the controller's dialog keys (a dialog box,
# and Spider-Man's launch window), taken from Wine's ps5drv.c with prospero-win's patches applied
# (the driver is prospero-win's own, so no Wine source is needed).
mkdir -p "$out/wine-dialog/dlls/win32u"
for patch in "$PW"/wine/patches/*.patch; do
    grep -q '^+++ b/dlls/win32u/ps5drv\.c' "$patch" || continue
    GIT_CEILING_DIRECTORIES=$out git -C "$out/wine-dialog" apply --include=dlls/win32u/ps5drv.c "$patch"
done
awk '/^static BOOL is_dialog\(/ {p=1} p {print} p && /^}/ {exit}' \
    "$out/wine-dialog/dlls/win32u/ps5drv.c" > "$out/wine-dialog/dialog_func.c"
grep -q GameNxApp "$out/wine-dialog/dialog_func.c" || { echo "test_wine_dialog: Wine patch 0979 isn't applied" >&2; exit 1; }
cc -std=c11 -Wall -Wextra -Werror -I"$out/wine-dialog" tests/test_wine_dialog.c -o "$out/test_wine_dialog"
"$out/test_wine_dialog"

}

check_videoout() {
# patches/radv 0003 and 0005: which window's picture has the console's display, with the
# swapchains games' logs showed (tests/test_videoout.c); the rules' header from the patch.
mkdir -p "$out/videoout"
for patch in patches/radv/*.patch; do
    grep -qE '^\+\+\+ b/src/vulkan/wsi/wsi_common_videoout_(takeover|ultrawide)\.h' "$patch" || continue
    GIT_CEILING_DIRECTORIES=$out git -C "$out/videoout" apply --include=src/vulkan/wsi/wsi_common_videoout_takeover.h \
        --include=src/vulkan/wsi/wsi_common_videoout_ultrawide.h "$(realpath -- "$patch")"
done
[[ -f $out/videoout/src/vulkan/wsi/wsi_common_videoout_takeover.h ]] ||
    { echo "test_videoout: no patches/radv patch adds wsi_common_videoout_takeover.h" >&2; exit 1; }
cc -std=c11 -Wall -Wextra -Wpedantic -Werror -I"$out/videoout/src/vulkan/wsi" tests/test_videoout.c -o "$out/test_videoout"
"$out/test_videoout"

}

check_radv_ps5_memory() {
# patches/radv 0015 and 0020: the console's device memory (RADV's PS5 winsys, included whole by
# tests/test_radv_ps5_memory.c with a kernel of its own) backs Attack on Titan 3's 1 GiB shadow
# texture from a pool the CPU's memory left in pieces of at most 24 MiB, a sparse range takes a
# piece of a buffer of several blocks, and a refusal says in the log how much was free (#887).
# The winsys and the Mesa headers it needs come from PS5_Mesa at the pinned revision with
# patches/radv applied (tools/build.sh sources fetches it).
local dir=$out/radv-ps5-memory pin src
pin=$(sed -n 's/^mesa_revision=//p' "$B/PS5_Vulkan/tools/build-radv.sh" 2>/dev/null | tr -d '"')
if [[ -z $pin ]] || ! git -C "$B/PS5_Mesa" cat-file -e "$pin^{commit}" 2>/dev/null; then
    echo "test_radv_ps5_memory: left out, no PS5_Mesa at $B/PS5_Mesa (tools/build.sh sources fetches it)"
    return 0
fi
mkdir -p "$dir/mesa" "$dir/include/ps5platform"
git -C "$B/PS5_Mesa" archive "$pin" src/util src/c11 include src/amd/vulkan/winsys/ps5 | tar -xf - -C "$dir/mesa"
for patch in patches/radv/*.patch; do
    grep -q '^+++ b/src/amd/vulkan/winsys/ps5/' "$patch" || continue
    GIT_CEILING_DIRECTORIES=$out git -C "$dir/mesa" apply --include='src/amd/vulkan/winsys/ps5/*' "$(realpath -- "$patch")"
done
: > "$dir/include/ps5platform/kernel.h"; : > "$dir/include/ps5platform/agc.h"   # the test declares what they give
src=$dir/mesa/src/amd/vulkan/winsys/ps5
cp tests/test_radv_ps5_memory.c "$src/"   # beside the winsys, whose .c it includes
cc -std=gnu11 -O1 -w -D__PROSPERO__ -DHAVE_PTHREAD -DHAVE_STRUCT_TIMESPEC -DHAVE_TIMESPEC_GET -DHAVE_ENDIAN_H \
    -I"$dir/include" -I"$src" -I"$dir/mesa/include" -I"$dir/mesa/src" -I"$dir/mesa/src/util" \
    "$src/test_radv_ps5_memory.c" "$dir/mesa/src/util/simple_mtx.c" "$dir/mesa/src/util/u_call_once.c" \
    "$dir/mesa/src/c11/impl/threads_posix.c" -o "$dir/test_radv_ps5_memory" -pthread -lm
"$dir/test_radv_ps5_memory" > "$dir/run.log" 2>&1 || { cat "$dir/run.log"; echo "test_radv_ps5_memory failed" >&2; exit 1; }
grep -E "^test_radv_ps5_memory|^radv/ps5: .*refused" "$dir/run.log"
# the winsys's own refusal line names the free memory the test left
local free
free=$(sed -n 's/^test_radv_ps5_memory: refused with \([0-9]*\) MiB free in all$/\1/p' "$dir/run.log")
grep -q "^radv/ps5: 1090535424 bytes of device memory refused .*, free in all $free MiB" "$dir/run.log" ||
    { echo "test_radv_ps5_memory: a refusal doesn't say in the log how much was free (patches/radv 0020)" >&2; exit 1; }
}

check_d3d_shared() {
# patches/dxvk 0012 and 0013, patches/vkd3d-proton 0007: a texture a Direct3D 11 device draws
# reaches a Direct3D 12 device that opens it (#887), whichever device was made first.
# tests/test_d3d_shared.c is built for Windows each time, and both patches must lay out the image
# they hand over alike. It runs under the PC's Wine with PC5's DXVK and VKD3D-Proton on Mesa's
# lavapipe once tools/build.sh dxvk vkd3d and prospero-win's PC Wine (tools/build.sh hostwine)
# were built here: lavapipe has external memory, so D3D11 is made to share D3D12's device
# (d3d11.shareD3D12Device = True) and VKD3D is kept from the extension, as on the PS5. What D3D12
# read goes to shots/d3d-shared.ppm (D3D12 first) and shots/d3d-shared-d3d11-first.ppm.
# patches/vkd3d-proton 0008: the game's 1 GiB shadow texture (D32, 4096x4096x16) is made and
# holds what was drawn, under tests/vk_layer_ps5_limits.c, a Vulkan layer that gives lavapipe
# the console's limits (no sparse depth, so it is committed; no allocation over 256 MiB).
local dir=$out/d3d-shared wine=$PW/.deps/wine-host/install/usr/bin/wine icd vkd3d layout order
mkdir -p "$dir/layer"
x86_64-w64-mingw32-gcc -std=c11 -O2 -Wall -Wextra -Werror tests/test_d3d_shared.c -o "$dir/test_d3d_shared.exe" \
    -ld3d12 -ld3d11 -ldxgi -ldxguid
cc -std=gnu11 -O2 -Wall -Wextra -Werror -shared -fPIC -fvisibility=hidden tests/vk_layer_ps5_limits.c \
    -o "$dir/layer/libVkLayer_PC5_ps5_limits.so" -pthread
cat > "$dir/layer/VkLayer_PC5_ps5_limits.json" <<'EOF'
{ "file_format_version": "1.0.0",
  "layer": { "name": "VK_LAYER_PC5_ps5_limits", "type": "GLOBAL", "library_path": "./libVkLayer_PC5_ps5_limits.so",
             "api_version": "1.3.0", "implementation_version": "1", "description": "PC5's tests: the PS5's memory limits" } }
EOF
layout() { sed -n "/$2/,/};/p" "$1" | grep -oE '(uint64_t|uint32_t) +[a-z]+;' | sed 's/  */ /g'; }
layout=$(layout patches/dxvk/0012-*.patch 'struct DxvkLocalShareVulkanImage {')
[[ -n $layout && $layout == "$(layout patches/vkd3d-proton/0007-*.patch '^+struct dxvk_local_share_vk_image')" ]] ||
    { echo "test_d3d_shared: DXVK's DxvkLocalShareVulkanImage and VKD3D's dxvk_local_share_vk_image differ" >&2; exit 1; }
vkd3d=$(ls "$B"/vkd3d/vkd3d-proton-*.tar.zst 2>/dev/null | head -1 || true)   # none built: "built, not run"
icd=$(ls /usr/share/vulkan/icd.d/lvp_icd*.json 2>/dev/null | head -1 || true)
if [[ ! -x $wine || ! -f $B/dxvk/x64/d3d11.dll || -z $vkd3d || -z $icd ]]; then
    echo "test_d3d_shared: built, not run (needs tools/build.sh hostwine dxvk vkd3d and Mesa's lavapipe)"
    return 0
fi
tar -I zstd -xf "$vkd3d" -C "$dir"
cp "$B"/dxvk/x64/d3d11.dll "$B"/dxvk/x64/dxgi.dll "$dir"/vkd3d-proton-*/x64/d3d12.dll "$dir"/vkd3d-proton-*/x64/d3d12core.dll "$dir/"
echo "d3d11.shareD3D12Device = True" > "$dir/dxvk.conf"
run() {   # run LOG ARGUMENTS...: the test under Wine on lavapipe, as on the PS5
    local log=$1; shift
    (cd "$dir" && env -u DISPLAY -u WAYLAND_DISPLAY WINEPREFIX="$dir/prefix" WINEDEBUG=-all WINEDLLOVERRIDES="d3d11,dxgi,d3d12,d3d12core=n;mscoree,mshtml=" \
        DXVK_CONFIG_FILE="$dir/dxvk.conf" DXVK_LOG_PATH=none VKD3D_DISABLE_EXTENSIONS=VK_KHR_external_memory_win32 \
        VK_DRIVER_FILES="$icd" VK_ICD_FILENAMES="$icd" timeout 600 "$wine" test_d3d_shared.exe "$@") > "$dir/$log" 2>&1 ||
        { grep -E "test_d3d_shared|D3D11: A |ps5-limits|err" "$dir/$log" | tail -20; echo "test_d3d_shared $* failed (its output: $dir/$log)" >&2; exit 1; }
}
for order in d3d12-first d3d11-first; do
    if [[ $order == d3d12-first ]]; then run run.log shot.ppm; else run run-d3d11-first.log shot-d3d11-first.ppm d3d11-first; fi
    log=$dir/run.log; [[ $order == d3d11-first ]] && log=$dir/run-d3d11-first.log
    grep -E "^test_d3d_shared|D3D11: A .*device shares" "$log"
    grep -q "shares the Direct3D 12 device's Vulkan device" "$log" ||
        { echo "test_d3d_shared ($order): the D3D11 device did not share D3D12's Vulkan device" >&2; exit 1; }
done
mkdir -p "$out/shots" && cp "$dir/shot.ppm" "$out/shots/d3d-shared.ppm" && cp "$dir/shot-d3d11-first.ppm" "$out/shots/d3d-shared-d3d11-first.ppm"
VK_ADD_LAYER_PATH="$dir/layer" VK_LAYER_PATH="$dir/layer" VK_INSTANCE_LAYERS=VK_LAYER_PC5_ps5_limits run run-shadow.log shadow
grep -E "^test_d3d_shared|^ps5-limits|bound in [0-9]+ pieces" "$dir/run-shadow.log" | awk '!seen[$0]++'
grep -q "^ps5-limits: an allocation of" "$dir/run-shadow.log" ||
    { echo "test_d3d_shared: the PS5 limits layer refused nothing: the 1 GiB texture wasn't tried as one allocation" >&2; exit 1; }
WINEPREFIX="$dir/prefix" "$PW/.deps/wine-host/install/usr/bin/wineserver" -k 2>/dev/null || true
rm -rf "$dir/prefix"
}

# Clang 18, as the console build uses it, finds nothing to warn about either.
check_clang() {
    local file
    for file in title/pc5*.c; do
        # The console's own system calls (FreeBSD headers): built by tools/build.sh only. pc5_console.c,
        # the rest of the console's side, is checked here too, as the console build's warnings stop it.
        case $file in *_ps5.c) continue ;; esac
        each clang-18 "${common[@]}" -I"$mbedtls/include" "$config" -O2 -fsyntax-only "$file"
    done
    each_wait
}

draw_shots() {
    cc "${common[@]}" -I"$mbedtls/include" "$config" -O2 tests/shots.c title/pc5_base.c title/pc5_controls.c title/pc5_cover.c title/pc5_draw.c title/pc5_game.c \
        title/pc5_image.c title/pc5_json.c title/pc5_library.c title/pc5_logs.c title/pc5_matrix.c title/pc5_pe.c \
        title/pc5_settings.c title/pc5_source.c title/pc5_stb.c title/pc5_ui.c title/pc5_update.c title/pc5_home.c \
        title/pc5_psfwd.c title/pc5_zip.c title/pc5_qr.c title/pc5_report.c title/pc5_play.c title/pc5_upgrade.c title/pc5_sound.c title/pc5_video.c title/pc5_appearance.c title/pc5_compat.c title/pc5_look.c title/pc5_backgrounds.c \
        title/pc5_tile.c title/pc5_dds.c title/pc5_files.c title/pc5_textdoc.c title/pc5_parental.c title/pc5_ftp.c title/pc5_web.c title/pc5_cab.c title/pc5_msi.c title/pc5_steam.c title/pc5_gog.c title/pc5_gog_plan.c title/pc5_gog_fetch.c title/pc5_gog_job.c title/pc5_gog_play.c title/pc5_epic.c title/pc5_epic_manifest.c title/pc5_epic_job.c title/pc5_lzma.c title/pc5_inno.c title/pc5_gamezip.c title/pc5_zstd.c title/pc5_steam_wire.c title/pc5_steam_crypto.c title/pc5_steam_cm.c title/pc5_steam_online.c title/pc5_steam_auth.c title/pc5_steam_app.c title/pc5_steam_depot.c title/pc5_steam_job.c title/pc5_net.c title/pc5_identity.c title/pc5_i18n.c "${upstream[@]}" "${text_sources[@]}" "$out/libmbedtls-pc5.a" -lm -lpthread -o "$out/draw-shots"
    mkdir -p "$out/shots" "$out/shotwork"
    "$out/draw-shots" "$out/shots" "$out/shotwork" "$out/covers" "$out/programs" "$out/fonts.bin"
    python3 -c "import sys, pathlib; from PIL import Image
for p in sorted(pathlib.Path(sys.argv[1]).glob('*.ppm')): Image.open(p).save(p.with_suffix('.png')); p.unlink()" "$out/shots"
}

check_prospero_win() {
# prospero-win's own host tests of the controllers PC5's patches change (patch 0050: the
# compatible vibration mode set as each one opens).
for t in test_pw_pad_ps5 test_pw_players_ps5; do
    make -s -C "$PW" "build/host/$t" >/dev/null
    "$PW/build/host/$t"
done
echo "controller tests passed"
# The console glue of ntdll's direct memory (Wine patch 1129: a large shared section's chunks,
# the same memory at two addresses, #1079), with libkernel replaced by a host model.
make -s -C "$PW" build/host/test_pw_wine_dmem_ps5 >/dev/null
"$PW/build/host/test_pw_wine_dmem_ps5" 2>&1 | grep -v '^wine-ps5: '   # without the log lines it makes
# The title id read from the app's own param.json (patch 0056: a copy of the app under
# another id, a home screen tile, finds its own sandbox).
make -s -C "$PW" build/host/test_pw_title_id >/dev/null
"$PW/build/host/test_pw_title_id"

# The patched prospero-win still passes its own checks on the files the patch changes.
(cd "$PW" && python3 tests/test_title_identity.py && python3 tests/test_native_contract.py &&
    python3 tests/test_package_release.py)

}

check_art() {
# The art is the one the script draws. Pillow's versions smooth edges a little differently
# (Ubuntu's 10.2 and a newer one from pip), so it is compared picture to picture, not byte
# for byte: at most 1 % of the pixels a little off, as an edge drawn by another Pillow is,
# and none far off, as a changed picture is.
python3 art/make-art.py "$out/art" >/dev/null
python3 - "$out/art" <<'ART'
import sys
from PIL import Image, ImageChops
for name in ("icon0.png", "pic0.png"):
    kept, made = (Image.open(f"{folder}/{name}").convert("RGB") for folder in ("art", sys.argv[1]))
    if kept.size != made.size:
        sys.exit(f"art/{name} is {kept.size[0]}x{kept.size[1]}; art/make-art.py draws it {made.size[0]}x{made.size[1]}")
    r, g, b = ImageChops.difference(kept, made).split()
    off = ImageChops.lighter(ImageChops.lighter(r, g), b).histogram()   # each pixel's largest difference
    if sum(off[65:]) or sum(off[5:]) * 100 > kept.size[0] * kept.size[1]:
        sys.exit(f"art/{name} isn't what art/make-art.py draws: run it and commit what it makes")
ART
# The home screen's background as the shell reads it (tools/make-dds.c): a DDS as the shell
# wants it (one 2D surface of BC7_UNORM behind a DX10 header, no mipmaps), and the picture in
# it, as Pillow decodes BC7, what went in (a corner of the background, so it is quick).
cc -std=c11 -O2 -Wall -Wextra -Wpedantic -Werror -o "$out/make-dds" tools/make-dds.c title/pc5_dds.c -lm
python3 -c "from PIL import Image; Image.open('art/pic0.png').convert('RGB').crop((960, 300, 1216, 444)).save('$out/corner.ppm')"
"$out/make-dds" "$out/corner.ppm" "$out/corner.dds" >/dev/null
python3 - "$out" <<'DDS'
import struct, sys
from PIL import Image, ImageChops, ImageStat
out = sys.argv[1]
data = open(f"{out}/corner.dds", "rb").read()
profile = (data[:4], struct.unpack_from("<I", data, 4)[0], struct.unpack_from("<II", data, 12), struct.unpack_from("<I", data, 28)[0],
           data[84:88], struct.unpack_from("<5I", data, 128), len(data))
if profile != (b"DDS ", 124, (144, 256), 1, b"DX10", (98, 3, 0, 1, 1), 148 + 64 * 36 * 16):
    sys.exit(f"make-dds: not the DDS the home screen reads: {profile}")
decoded = Image.open(f"{out}/corner.dds")
if decoded.mode != "RGBA" or decoded.getchannel("A").getextrema() != (255, 255):
    sys.exit("make-dds: the picture isn't opaque")
rms = ImageStat.Stat(ImageChops.difference(decoded.convert("RGB"), Image.open(f"{out}/corner.ppm").convert("RGB"))).rms
if max(rms) > 4:
    sys.exit(f"make-dds: the picture decoded is far from what went in (rms {rms})")
DDS
}

check_release_tools() {
# The release's list of its files (tools/make-app.py), its PE modules' one date, the Windows
# template's registry made the same each build (tools/make-prefix.py), and the update zip
# (tools/make-update.py): the files that changed and the list, as they are in the app's zip.
python3 - "$out/release-tools" <<'RELEASE'
import calendar, hashlib, importlib.util, struct, subprocess, sys, zipfile, zlib
from pathlib import Path
def tool(name):
    spec = importlib.util.spec_from_file_location(name.replace("-", "_"), f"tools/{name}.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module
app_tool, prefix_tool = tool("make-app"), tool("make-prefix")
out = Path(sys.argv[1])
def release(folder, files):
    for name, data in files.items():
        (folder / name).parent.mkdir(parents=True, exist_ok=True)
        (folder / name).write_bytes(data)
    (folder / "eboot.bin").chmod(0o755)
    app_tool.write_manifest(folder)
    return folder
def zip_app(folder, target):
    with zipfile.ZipFile(target, "w", zipfile.ZIP_DEFLATED) as archive:
        for path in sorted(p for p in folder.rglob("*") if p.is_file()):
            info = zipfile.ZipInfo(f"PPSA11018/{path.relative_to(folder).as_posix()}", app_tool.STAMP)
            info.create_system = 3
            info.external_attr = (0o100000 | (path.stat().st_mode & 0o777)) << 16
            archive.writestr(info, path.read_bytes(), zipfile.ZIP_DEFLATED)
def crc_alike(prefix, target):
    """prefix and 4 bytes whose CRC-32 is target: the CRC is linear in the bits, so solve for them."""
    base = zlib.crc32(prefix + b"\0" * 4)
    rows = [(zlib.crc32(prefix + (1 << bit).to_bytes(4, "little")) ^ base, 1 << bit) for bit in range(32)]
    want, chosen = target ^ base, 0
    for bit in range(32):
        pivot = next((r for r in rows if r[0] >> bit & 1), None)
        if pivot is None:
            continue
        rows.remove(pivot)
        rows = [(r[0] ^ pivot[0], r[1] ^ pivot[1]) if r[0] >> bit & 1 else r for r in rows]
        if want >> bit & 1:
            want, chosen = want ^ pivot[0], chosen ^ pivot[1]
    assert want == 0
    return prefix + chosen.to_bytes(4, "little")
alike_new = b"crc-alike B...."
alike_old = crc_alike(b"crc-alike A", zlib.crc32(alike_new))
assert len(alike_old) == len(alike_new) and zlib.crc32(alike_old) == zlib.crc32(alike_new) and alike_old != alike_new
old_files = {"eboot.bin": b"old eboot", "LICENSE": b"licence 1", "pc5/same.bin": b"same" * 1000,
             "pc5/gone.txt": b"gone", "win/x.dll": alike_old}
new_files = {"eboot.bin": b"new eboot!", "LICENSE": b"licence 2", "pc5/same.bin": b"same" * 1000,
             "pc5/new.txt": b"new", "win/x.dll": alike_new}
old, new = release(out / "old" / "PPSA11018", old_files), release(out / "new" / "PPSA11018", new_files)
# The list: every file but itself, sorted, its size and SHA-256, after a comment.
lines = (new / "pc5/manifest.txt").read_text().splitlines()
assert lines[0].startswith("# "), lines[0]
want = sorted((name, len(data), hashlib.sha256(data).hexdigest()) for name, data in new_files.items())
assert [tuple(line.split("\t")) for line in lines[1:]] == [(n, str(s), h) for n, s, h in want], lines
zip_app(old, out / "old.zip")
zip_app(new, out / "new.zip")
# A file whose size and CRC-32 are the old one's but whose bytes aren't (4 bytes chosen to
# give the CRC): still in the update zip, as the list's SHA-256 says.
made = subprocess.run([sys.executable, "tools/make-update.py", str(out / "old.zip"), str(out / "new.zip"),
                       str(out / "update.zip"), "--markdown", str(out / "summary.md")], capture_output=True, text=True)
assert made.returncode == 0, made.stderr
with zipfile.ZipFile(out / "update.zip") as update, zipfile.ZipFile(out / "new.zip") as full:
    assert update.testzip() is None
    names = sorted(update.namelist())
    assert names == sorted(f"PPSA11018/{n}" for n in ("eboot.bin", "LICENSE", "pc5/new.txt", "win/x.dll",
                                                      "pc5/manifest.txt")), names
    for info in update.infolist():
        other = full.getinfo(info.filename)
        assert (info.date_time, info.external_attr, info.create_system, info.compress_type) == \
            (other.date_time, other.external_attr, other.create_system, zipfile.ZIP_DEFLATED), info.filename
        assert update.read(info) == full.read(other), info.filename
assert "5 of 6 files" in made.stdout and "The update zip" in (out / "summary.md").read_text(), made.stdout
# A new zip without the list, or whose list isn't its files, makes none.
for name, data in (("pc5/manifest.txt", None), ("pc5/manifest.txt", b"# list\nLICENSE\t9\t" + b"0" * 64 + b"\n")):
    with zipfile.ZipFile(out / "new.zip") as full, zipfile.ZipFile(out / "odd.zip", "w") as odd:
        for info in full.infolist():
            if info.filename != "PPSA11018/" + name:
                odd.writestr(info, full.read(info))
            elif data is not None:
                odd.writestr(info, data)
    failed = subprocess.run([sys.executable, "tools/make-update.py", str(out / "old.zip"), str(out / "odd.zip"),
                             str(out / "odd-update.zip")], capture_output=True, text=True)
    assert failed.returncode and "make-update:" in failed.stderr, failed.stderr

# PE modules: one link time and the right checksum; a signed one left as it is.
def pe(stamp, signed=False):
    data = bytearray(1024)
    data[:2] = b"MZ"
    struct.pack_into("<I", data, 0x3c, 0x80)
    data[0x80:0x84] = b"PE\0\0"
    struct.pack_into("<HHI", data, 0x84, 0x8664, 0, stamp)
    struct.pack_into("<H", data, 0x94, 240)
    struct.pack_into("<H", data, 0x98, 0x20b)
    struct.pack_into("<I", data, 0x98 + 64, 1)            # a checksum, made again
    struct.pack_into("<I", data, 0x98 + 108, 16)
    if signed:
        struct.pack_into("<II", data, 0x98 + 112 + 4 * 8, 0x300, 8)
    return bytes(data)
stamp = calendar.timegm(app_tool.STAMP)
for name, first, second in (("a.dll", 1700000000, 1800000000), ("signed.dll", 1700000000, 1800000000)):
    one, two = out / f"1-{name}", out / f"2-{name}"
    one.write_bytes(pe(first, name == "signed.dll"))
    two.write_bytes(pe(second, name == "signed.dll"))
    changed = app_tool.steady_pe(one, stamp), app_tool.steady_pe(two, stamp)
    if name == "signed.dll":
        assert changed == (False, False) and one.read_bytes() != two.read_bytes(), name
        continue
    data = one.read_bytes()
    assert changed == (True, True) and data == two.read_bytes(), name
    assert struct.unpack_from("<I", data, 0x88)[0] == stamp
    assert struct.unpack_from("<I", data, 0x98 + 64)[0] == app_tool.pe_checksum(data, 0x98 + 64) != 1
assert not app_tool.steady_pe(Path("tools/make-app.py"), stamp)

# Two Wines' registries of one build: the same once made steady.
def registry(seconds, guid, host, msi):
    return (f"WINE REGISTRY Version 2\n;; All keys relative to \\\\Machine\n\n#arch=win64\n\n"
            f"[Software\\\\Microsoft\\\\Cryptography] {seconds}\n#time=1dd66{seconds:x}\n\"MachineGuid\"=\"{guid}\"\n\n"
            f"[Software\\\\Wine\\\\Mono] {seconds}\n\"InstallDate\"=\"2026102{seconds % 9}\"\n"
            f"\"LocalPackage\"=\"C:\\\\windows\\\\Installer\\\\{msi}.msi\"\n\n"
            f"[System\\\\Control\\\\ComputerName] {seconds}\n\"ComputerName\"=\"{host.upper()}\"\n"
            f"\"Hostname\"=\"{host}\"\n\"PROCESSOR_LEVEL\"=\"{seconds % 30}\"\n"
            f"\"ContainerId\"=\"{{0001845E-0000-FFFF-{guid[:4].upper()}-1B8F00000000}}\"\n"
            f"@=hex(ffff0010):{','.join(f'{(seconds >> i) & 255:02x}' for i in range(0, 64, 8))}\n")
one = prefix_tool.steady_registry(registry(1793102035, "8d10a469-e550-4f92-9e5e-7582228a161c", "23bd2c9ae97f", "ea81"))
two = prefix_tool.steady_registry(registry(1793174756, "b2d5c60e-791f-4682-b1b0-5091a729be73", "ed6c3038ba7e", "d2a4"))
assert one == two, "\n".join(a + "  |  " + b for a, b in zip(one.splitlines(), two.splitlines()) if a != b)
assert "1793102035" not in one and "23BD2C9AE97F" not in one and '"ComputerName"="PROSPERO"' in one
assert '"MachineGuid"="' in one and "8d10a469" not in one and "{0001845E-0000-FFFF-" in one
RELEASE
python3 -m py_compile tools/make-prefix.py tools/make-app.py tools/make-update.py tools/make-font.py tools/update-po.py art/make-art.py \
    tests/make-test-programs.py tests/make-sample-covers.py tests/make-test-msi.py
bash -n tools/build.sh
}

# --- What runs, and after what ---------------------------------------------------------------
# Building test_pc5 and running it take the longest, so its parts come first; the rest, on a
# lower priority, use the processors it leaves.

part programs -- make_programs
part covers -- make_covers
part fonts -- make_fonts
part fribidi -- make_fribidi
part mbedtls -- make_mbedtls
part pc5-objects -- make_pc5_objects
part test_pc5 after programs covers fonts fribidi mbedtls pc5-objects -- check_pc5
part translations -- check_translations
part github-scripts -- check_github_scripts
part rtl after fonts fribidi -- low check_rtl
part web-objects after pc5-objects -- low make_web_objects
part web after test_pc5 web-objects -- check_web
part generated -- low check_generated
part ftp -- low check_ftp
part hdmi -- low check_hdmi
part net after mbedtls pc5-objects -- low check_net
part steam-download after mbedtls pc5-objects -- low check_steam_download
part steam-online after mbedtls pc5-objects -- low check_steam_online
part wine -- low check_wine
part videoout -- low check_videoout
part d3d-shared -- low check_d3d_shared
part radv-ps5-memory -- low check_radv_ps5_memory
part clang after web-objects -- low check_clang
if (( shots )); then part shots after programs covers fonts fribidi mbedtls -- low draw_shots; fi
part prospero-win -- low check_prospero_win
part art -- low check_art
part release-tools -- low check_release_tools
parts
echo "host checks passed"
