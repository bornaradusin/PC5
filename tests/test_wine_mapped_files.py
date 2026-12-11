#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""A game that keeps hundreds of files mapped (Wine patch 1095).

Runs tests/wine_mapped_files.c under a host build of the patched Wine whose
server parks descriptors as the console's does, with 512 descriptors, and says
how many of the test's files the server holds open while all are mapped.
Without patch 1095 every mode fails near the 300th of 600 files: too many open
files.

Not part of test.sh, as it needs that build. From a copy of the patched tree
(tools/build.sh tools leaves one at
.build/prospero-win/.deps/wine-tools/source), in an empty build folder:

    SOURCE/configure --enable-win64 --disable-tests
    make -j"$(nproc)" CFLAGS="-g -O2 -DPS5_PARK_DIRECTORIES -DPS5_PARK_FILES"

then:

    python3 tests/test_wine_mapped_files.py BUILD [COUNT] [LIMIT]
"""
import os
import resource
import shutil
import signal
import subprocess
import sys
import tempfile

here = os.path.dirname(os.path.abspath(__file__))
build = os.path.abspath(sys.argv[1])
count = sys.argv[2] if len(sys.argv) > 2 else "600"
limit = int(sys.argv[3]) if len(sys.argv) > 3 else 512
wine = os.path.join(build, "wine")
server = os.path.join(build, "server", "wineserver")
work = os.path.realpath(tempfile.mkdtemp(prefix="pc5-mapped-"))
exe = os.path.join(work, "wine_mapped_files.exe")
env = dict(os.environ, WINEPREFIX=os.path.join(work, "prefix"), WINESERVER=server, WINEDEBUG="-all",
           WINEDLLOVERRIDES="mscoree,mshtml=")
env.pop("DISPLAY", None)


def lower_limit():
    resource.setrlimit(resource.RLIMIT_NOFILE, (limit, limit))


def held_by_server():
    """Descriptors of this prefix's wineserver that lead into the test's folder."""
    total = 0
    for pid in os.listdir("/proc"):
        if not pid.isdigit():
            continue
        try:
            if os.path.realpath(f"/proc/{pid}/exe") != os.path.realpath(server):
                continue
            for fd in os.listdir(f"/proc/{pid}/fd"):
                total += os.readlink(f"/proc/{pid}/fd/{fd}").startswith(os.path.join(work, "mapped") + "/")
        except OSError:
            pass
    return total


def stop_server():
    subprocess.run([server, "-k"], env=env, check=False)
    subprocess.run([server, "-w"], env=env, check=False)


def run(mode):
    shutil.rmtree(os.path.join(work, "mapped"), ignore_errors=True)
    child = subprocess.Popen([wine, exe, mode, count], cwd=work, env=env, text=True, stdin=subprocess.PIPE,
                             stdout=subprocess.PIPE, preexec_fn=lower_limit, start_new_session=True)
    signal.signal(signal.SIGALRM, lambda *_: os.killpg(child.pid, signal.SIGKILL))
    signal.alarm(300)
    first = child.stdout.readline().strip()
    held = held_by_server() if first.startswith("mapped ") else None
    try:
        child.stdin.write("\n")
        child.stdin.close()
    except OSError:
        pass
    rest = child.stdout.read().strip()
    status = child.wait()
    signal.alarm(0)
    stop_server()
    ok = status == 0 and f"PASS {mode} {count}" in rest
    print(f"{mode:10s} {'ok  ' if ok else 'FAIL'} server holds {'-' if held is None else held} of the files"
          f"{'' if ok else '  ' + (first + ' ' + rest)[:200]}", flush=True)
    return ok


try:
    subprocess.run(["x86_64-w64-mingw32-gcc", "-O2", "-Wall", "-Wextra", "-o", exe,
                    os.path.join(here, "wine_mapped_files.c"), "-lpsapi"], check=True)
    subprocess.run([wine, "wineboot", "--init"], env=env, check=True, timeout=600)
    stop_server()
    results = [run(mode) for mode in ("keep", "closefile", "views", "write", "rename")]
finally:
    stop_server()
    shutil.rmtree(work, ignore_errors=True)
sys.exit(0 if all(results) else 1)
