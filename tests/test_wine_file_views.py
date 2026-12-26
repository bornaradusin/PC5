#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Files' views read in pieces and dropped when memory runs short (Wine patch 1128).

Runs tests/wine_file_views.c under a host build of the patched Wine that has the
console's file views and memory committed on demand, with 4 and 16 KiB host
pages, with room for all the files and with far too little. Path of Exile 2
read zeros at the end of a file when memory of its own was beside the view.

Not part of test.sh, as it needs that build; tests/test_wine_file_views.c is the
part of this that is. From a copy of the patched tree, as for
tests/test_wine_mapped_files.py:

    SOURCE/configure --enable-win64 --disable-tests
    make -j"$(nproc)" CFLAGS="-g -O2 -DPS5_FILE_VIEWS_HOST"

then:

    python3 tests/test_wine_file_views.py BUILD [SECONDS]
"""
import concurrent.futures
import os
import re
import shutil
import subprocess
import sys
import tempfile

here = os.path.dirname(os.path.abspath(__file__))
build = os.path.abspath(sys.argv[1])
seconds = sys.argv[2] if len(sys.argv) > 2 else "20"
wine = os.path.join(build, "wine")
server = os.path.join(build, "server", "wineserver")
work = os.path.realpath(tempfile.mkdtemp(prefix="pc5-views-"))
exe = os.path.join(work, "wine_file_views.exe")

# name: host page size, memory for files (MB), least kept free, read in pieces below; what must have happened
CASES = {
    "roomy-16k": (16384, 3000, 100, 100000, "read"),
    "tight-16k": (16384, 300, 100, 100000, "dropped"),
    "tight-4k": (4096, 300, 100, 160, "dropped"),
}


def run(name):
    page, pool, keep, lazy, must = CASES[name]
    env = dict(os.environ, WINEPREFIX=os.path.join(work, name), WINESERVER=server, WINEDEBUG="-all",
               WINEDLLOVERRIDES="mscoree,mshtml=", WINE_HOST_PAGE_SIZE=str(page))
    env.pop("DISPLAY", None)
    try:
        subprocess.run([wine, "wineboot", "--init"], env=env, check=True, timeout=300, capture_output=True)
        env.update(WINE_PS5_READ_VIEWS="1", PS5_TEST_POOL_MB=str(pool), WINE_PS5_FILE_KEEP_FREE_MB=str(keep),
                   WINE_PS5_FILE_LAZY_MB=str(lazy))
        done = subprocess.run([wine, exe, seconds], env=env, timeout=int(seconds) + 120, text=True, errors="replace",
                              stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        out, status = done.stdout, done.returncode
    except (subprocess.TimeoutExpired, subprocess.CalledProcessError) as error:
        out, status = f"FAIL {error}", 1
    finally:
        subprocess.run([server, "-k"], env=env, check=False)
    told = re.findall(r"(\d+) MB dropped and (\d+) MB read in pieces", out)
    dropped, read = (int(n) for n in told[-1]) if told else (0, 0)
    ok = status == 0 and "PASS " in out and {"read": read, "dropped": dropped}[must] > 0
    result = [line for line in out.splitlines() if line.startswith(("FAIL", "PASS"))]
    print(f"{name:10s} {'ok  ' if ok else 'FAIL'} {read} MB read in pieces, {dropped} MB dropped: "
          + "; ".join(result[:4] if ok else (result or out.splitlines()[-3:])[:6]), flush=True)
    return ok


try:
    subprocess.run(["x86_64-w64-mingw32-gcc", "-O2", "-Wall", "-Wextra", "-o", exe,
                    os.path.join(here, "wine_file_views.c")], check=True)
    with concurrent.futures.ThreadPoolExecutor() as pool:
        results = list(pool.map(run, CASES))
finally:
    shutil.rmtree(work, ignore_errors=True)
sys.exit(0 if all(results) else 1)
