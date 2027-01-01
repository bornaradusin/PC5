#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Builds small Windows programs for the host tests with MinGW (tools/packages.txt).

    tests/make-test-programs.py OUT_DIR

They import what real games import (d3d9, d3d11, d3d12, opengl32, mscoree for .NET, steam_api64, d3dx9_43, PhysXLoader, mfc80u, mfc140u), and one carries a
version resource and an icon, so PC5's PE reader is tested on real PE files.
"""
import subprocess
import sys
from pathlib import Path

from PIL import Image, ImageDraw

PROGRAMS = {
    # name: (compiler, source, libraries, gui, with resources)
    "game64.exe": ("x86_64-w64-mingw32-gcc", "d3d11", ["-ld3d11"], True, True),
    "game32.exe": ("i686-w64-mingw32-gcc", "d3d9", ["-ld3d9"], True, False),
    "launcher.exe": ("x86_64-w64-mingw32-gcc", "plain", [], True, False),
    "engine.dll": ("x86_64-w64-mingw32-gcc", "d3d12", ["-ld3d12", "-ldxgi"], True, False),
    "gl32.exe": ("i686-w64-mingw32-gcc", "opengl", ["-lopengl32"], True, False),
    "tool.exe": ("x86_64-w64-mingw32-gcc", "plain", [], False, False),
    "dotnet.exe": ("x86_64-w64-mingw32-gcc", "dotnet", ["-L.", "-lmscoree"], True, False),
    "agility.exe": ("x86_64-w64-mingw32-gcc", "agility", ["-ldxgi"], True, False),
    "steam64.exe": ("x86_64-w64-mingw32-gcc", "steam", ["-L.", "-lsteam_api64", "-ld3d11"], True, False),
    "d3dx.dll": ("i686-w64-mingw32-gcc", "d3dx", ["-ld3dx9_43"], True, False),
    "physx32.exe": ("i686-w64-mingw32-gcc", "physx", ["-L.", "-lPhysXLoader", "-ld3d9"], True, False),
    "mfc32.exe": ("i686-w64-mingw32-gcc", "mfc", ["-L.", "-lmfc80u"], True, False),
    "mfc140_32.exe": ("i686-w64-mingw32-gcc", "mfc", ["-L.", "-lmfc140u"], True, False),
}

SOURCES = {
    "d3d11": "#include <windows.h>\nextern HRESULT WINAPI D3D11CreateDevice();\nint WINAPI WinMain(HINSTANCE a, HINSTANCE b, LPSTR c, int d) { return (int)(INT_PTR)&D3D11CreateDevice; }\n",
    "d3d9": "#include <windows.h>\nextern void *WINAPI Direct3DCreate9(UINT);\nint WINAPI WinMain(HINSTANCE a, HINSTANCE b, LPSTR c, int d) { return Direct3DCreate9(32) != 0; }\n",
    "d3d12": "#include <windows.h>\nextern HRESULT WINAPI D3D12CreateDevice();\nextern HRESULT WINAPI CreateDXGIFactory1();\n__declspec(dllexport) int engine(void) { return (int)(INT_PTR)&D3D12CreateDevice + (int)(INT_PTR)&CreateDXGIFactory1; }\nBOOL WINAPI DllMain(HINSTANCE a, DWORD b, LPVOID c) { return TRUE; }\n",
    "opengl": "#include <windows.h>\nextern void WINAPI glClear(unsigned);\nint WINAPI WinMain(HINSTANCE a, HINSTANCE b, LPSTR c, int d) { glClear(0); return 0; }\n",
    "plain": "#include <windows.h>\nint main(void) { return 0; }\n",
    # The Direct3D 12 Agility SDK's exports, as an Unreal Engine 5 game's program has them; it
    # imports only DXGI, and loads d3d12.dll itself.
    "agility": "#include <windows.h>\nextern HRESULT WINAPI CreateDXGIFactory1();\n__declspec(dllexport) const UINT D3D12SDKVersion = 614;\n__declspec(dllexport) const char *D3D12SDKPath = \".\\\\D3D12\\\\\";\nint WINAPI WinMain(HINSTANCE a, HINSTANCE b, LPSTR c, int d) { return (int)(INT_PTR)&CreateDXGIFactory1; }\n",
    # A Steam game's program: it imports Steam's library (steam_api64.dll), as most do.
    "steam": "#include <windows.h>\nextern BOOL SteamAPI_Init(void);\nextern HRESULT WINAPI D3D11CreateDevice();\nint WINAPI WinMain(HINSTANCE a, HINSTANCE b, LPSTR c, int d) { return SteamAPI_Init() + (int)(INT_PTR)&D3D11CreateDevice; }\n",
    # A game's engine library that imports D3DX (d3dx9_43.dll) and loads d3d9.dll itself, as WRC
    # Powerslide's Engine.dll does.
    "d3dx": "#include <windows.h>\nextern void *WINAPI D3DXMatrixMultiply(void *, const void *, const void *);\n__declspec(dllexport) int engine(void) { return (int)(INT_PTR)&D3DXMatrixMultiply + (int)(INT_PTR)LoadLibraryA(\"d3d9.dll\"); }\nBOOL WINAPI DllMain(HINSTANCE a, DWORD b, LPVOID c) { return TRUE; }\n",
    # A 2008 game's program that imports NVIDIA's PhysX loader (PhysXLoader.dll, PhysX 2.x).
    "physx": "#include <windows.h>\nextern void *NxCreatePhysicsSDK(unsigned);\nextern void *WINAPI Direct3DCreate9(UINT);\nint WINAPI WinMain(HINSTANCE a, HINSTANCE b, LPSTR c, int d) { return NxCreatePhysicsSDK(0) != 0 && Direct3DCreate9(32) != 0; }\n",
    # A launcher made with Visual C++ 2005's MFC (mfc80u.dll), as Prince of Persia's (2008) is.
    "mfc": "#include <windows.h>\nextern int WINAPI AfxWinMain(HINSTANCE, HINSTANCE, LPWSTR, int);\nint WINAPI WinMain(HINSTANCE a, HINSTANCE b, LPSTR c, int d) { return AfxWinMain(a, b, 0, d); }\n",
    "dotnet": "#include <windows.h>\nextern int WINAPI _CorExeMain(void);\nint WINAPI WinMain(HINSTANCE a, HINSTANCE b, LPSTR c, int d) { return _CorExeMain(); }\n",
}

RC = """1 ICON "app.ico"
1 VERSIONINFO
FILEVERSION 1,2,0,59
PRODUCTVERSION 1,2,0,59
BEGIN
  BLOCK "StringFileInfo"
  BEGIN
    BLOCK "040904b0"
    BEGIN
      VALUE "FileDescription", "Neon Drift game client"
      VALUE "ProductName", "Neon Drift: Complete Edition"
    END
  END
  BLOCK "VarFileInfo"
  BEGIN
    VALUE "Translation", 0x409, 1200
  END
END
"""


def icon(path: Path) -> None:
    big = Image.new("RGBA", (256, 256), (0, 0, 0, 0))
    draw = ImageDraw.Draw(big)
    draw.rounded_rectangle((16, 16, 240, 240), 48, fill=(230, 60, 120, 255))
    draw.ellipse((70, 70, 186, 186), fill=(255, 220, 90, 255))
    big.save(path, sizes=[(256, 256), (48, 48), (32, 32)])


def main() -> int:
    out = Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    icon(out / "app.ico")
    (out / "app.rc").write_text(RC)
    subprocess.run(["x86_64-w64-mingw32-windres", "app.rc", "-O", "coff", "-o", "app.res"], cwd=out, check=True)
    # MinGW has no mscoree import library: one for _CorExeMain, which a .NET program imports.
    (out / "mscoree.def").write_text("LIBRARY mscoree.dll\nEXPORTS\n_CorExeMain\n")
    subprocess.run(["x86_64-w64-mingw32-dlltool", "-d", "mscoree.def", "-l", "libmscoree.a"], cwd=out, check=True)
    # ... nor one for Steam's library.
    (out / "steam_api64.def").write_text("LIBRARY steam_api64.dll\nEXPORTS\nSteamAPI_Init\n")
    subprocess.run(["x86_64-w64-mingw32-dlltool", "-d", "steam_api64.def", "-l", "libsteam_api64.a"], cwd=out, check=True)
    # ... nor one for NVIDIA's PhysX loader (32-bit).
    (out / "PhysXLoader.def").write_text("LIBRARY PhysXLoader.dll\nEXPORTS\nNxCreatePhysicsSDK\n")
    subprocess.run(["i686-w64-mingw32-dlltool", "-d", "PhysXLoader.def", "-l", "libPhysXLoader.a"], cwd=out, check=True)
    # ... nor one for Visual C++ 2005's MFC (32-bit).
    (out / "mfc80u.def").write_text("LIBRARY MFC80U.DLL\nEXPORTS\nAfxWinMain@16\n")
    subprocess.run(["i686-w64-mingw32-dlltool", "-k", "-d", "mfc80u.def", "-l", "libmfc80u.a"], cwd=out, check=True)
    # ... nor one for Visual C++ 2015-2022's MFC (32-bit), which ZULA's ZulaNotification.exe imports.
    (out / "mfc140u.def").write_text("LIBRARY mfc140u.dll\nEXPORTS\nAfxWinMain@16\n")
    subprocess.run(["i686-w64-mingw32-dlltool", "-k", "-d", "mfc140u.def", "-l", "libmfc140u.a"], cwd=out, check=True)
    for name, (cc, source, libs, gui, resources) in PROGRAMS.items():
        (out / f"{source}.c").write_text(SOURCES[source])
        args = [cc, "-O1", "-s", f"{source}.c", "-o", name]
        if name.endswith(".dll"):
            args.append("-shared")
        elif gui:
            args.append("-mwindows")
        if resources:
            args.append("app.res")
        subprocess.run(args + libs, cwd=out, check=True)
    print("make-test-programs:", " ".join(PROGRAMS))
    return 0


if __name__ == "__main__":
    sys.exit(main())
