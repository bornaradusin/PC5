#!/usr/bin/env python3
"""Generate steam_api64.def forwarding all exports to steam_api64_gbe.dll except hooked ones."""
import re
import subprocess
import sys

HOOKED = {
    "SteamUser",
    "SteamAPI_SteamUser_v020",
    "SteamAPI_SteamUser_v021",
    "SteamAPI_SteamUser_v022",
    "SteamAPI_SteamUser_v023",
    "SteamInternal_FindOrCreateUserInterface",
    "SteamAPI_ISteamClient_GetISteamUser",
    "SteamAPI_ISteamUser_BLoggedOn",
    "SteamAPI_ISteamUser_GetAuthSessionTicket",
    "SteamAPI_ISteamUser_CancelAuthTicket",
    "SteamAPI_ISteamUser_RequestEncryptedAppTicket",
    "SteamAPI_ISteamUser_GetEncryptedAppTicket",
}

def main():
    if len(sys.argv) != 3:
        sys.exit(f"usage: {sys.argv[0]} <steam_api64_gbe.dll> <out.def>")
    dll_path, out_path = sys.argv[1], sys.argv[2]
    out = subprocess.check_output(["x86_64-w64-mingw32-objdump", "-p", dll_path], text=True)
    in_table = False
    exports = []
    for line in out.splitlines():
        if "[Ordinal/Name Pointer] Table" in line:
            in_table = True
            continue
        if in_table:
            if not line.strip():
                break
            # "[   0] Name" (binutils 2.38), "[   0] +base[   1]  0000 Name" (2.44): the name is last
            m = re.match(r"\s*\[\s*\d+\].*\s(\S+)\s*$", line)
            if m:
                exports.append(m.group(1))
    if len(exports) < 100:
        sys.exit(f"unexpectedly few exports ({len(exports)})")
    with open(out_path, "w", newline="\n") as f:
        f.write("LIBRARY steam_api64.dll\nEXPORTS\n")
        for name in exports:
            if name in HOOKED:
                f.write(f"    {name}\n")
            else:
                f.write(f"    {name} = steam_api64_gbe.{name}\n")
    print(f"Wrote {out_path} ({len(exports)} exports, {len(HOOKED)} hooked)")

if __name__ == "__main__":
    main()
