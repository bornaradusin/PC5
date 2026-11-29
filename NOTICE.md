# Notice

PC5 also links the project's pinned LGPL FFmpeg libraries into the
title for silent H.264 background playback, using custom file IO and the same
title-safe libc/thread adapters used by the Wine media modules. FFmpeg source
and license texts remain in the standard source bundle and LICENSES/ffmpeg/.

Library music vendors dr_mp3 v0.7.4 (David Reid,
based on minimp3 by lieff), under MIT No Attribution / public domain. The exact
revision and unchanged header are in `title/third_party/dr_mp3.NOTICE` and
`dr_mp3.h`; license texts are in `dr_mp3.LICENSE` and packaged in
`LICENSES/dr_mp3/`.

PC5's own code (`title/`, `tools/`, `tests/`, `art/`) is under the GNU GPL 3.0 or later, since
2.5.6 (before, the GNU LGPL 2.1 or later, which allows the move). Its patches to prospero-win
and Wine (`patches/`) stay under the LGPL 2.1 or later, as prospero-win and Wine are. Parts from
elsewhere, each under its own licence:

| Part | From | Licence | Where |
| --- | --- | --- | --- |
| prospero-win v0.2.0 (644e32e) | <https://github.com/mpereiraesaa/prospero-win> | LGPL 2.1 or later | fetched by `tools/build.sh`, patched by `patches/prospero-win/`; its later commits 2ccffbb, f0c5ddd, 91615eb, 22f0d48, d393828, 404cac6, 959b2d1 and df3e85f are that folder's 0087 to 0094 (their authors kept; its Wine patch 0986 is 0975 there) |
| Wine, RADV/Mesa, Mesa Zink, the PS5 SDK and boilerplate, Lapy | as prospero-win's `THIRD_PARTY.md` and the app's `SOURCES.txt` list them | their own | fetched by `tools/build.sh` at pinned commits; RADV's (PS5_Mesa, MIT) patched by `patches/radv/`, Mesa Zink's (MIT) by `patches/zink/` |
| DXVK 2.6.2-prospero3 (4228f2e) | <https://github.com/mpereiraesaa/dxvk> | zlib | fetched by `tools/build.sh`, patched by `patches/dxvk/` (marked as changed by PC5) and built for the Windows template |
| OpenAL Soft 1.24.3 (dc7d705) | <https://github.com/kcat/openal-soft> | LGPL 2.0 or later | fetched by `tools/build.sh` and built unchanged as the Windows template's `openal32.dll` (64- and 32-bit): Wine has no OpenAL of its own |
| PS5 Forwarder Format (22e8762) | <https://github.com/heydemoura/ps5-forwarder-format> | GPL 3.0 or later | `title/third_party/psfwd/` (psfwd, unchanged, built into the eboot); its `template/eboot.bin` and `sce_module/libc.prx`, unchanged, in the app's `pc5/forwarder/` for the home screen tiles |
| FFmpeg 8.1.3 (1041abd) | <https://github.com/FFmpeg/FFmpeg> | LGPL 2.1 or later (only its LGPL parts are built) | fetched by `tools/build.sh`, built into `winedmo.prx` and `winegstreamer.prx` for games' videos and sound |
| ps5-framegen (6436210) | <https://github.com/Swordpdf/ps5-framegen> | GPL 3.0 or later; its shaders (from AMD's FSR3) MIT | fetched by `tools/build.sh`, built into `libvulkan.prx` for Frame generation |
| PS5 MihawkGen (c57232a), by Mihawk | <https://github.com/mihawk-99/PS5_MihawkGen> | GPL 3.0 or later | vendored by prospero-win (345a71b) in `third_party/mihawkgen/` and brought in by `patches/prospero-win/` 0097, unchanged, with its shim as `wine/ps5/pw_mihawkgen.cpp`; built into `libvulkan.prx` for Frame generation's 40 → 120 fps choice |
| VKD3D-Proton 3.0.1 | <https://github.com/HansKristian-Work/vkd3d-proton> | LGPL 2.1 or later | built by `tools/build.sh` from its release's commit with `patches/vkd3d-proton` (Direct3D 12 feature level 12_0 with tiled resources tier 1, and shared resources without Win32 memory export); its source is in `PPSA11018-sources.tar.xz` |
| Wine Mono 11.3.0 | <https://gitlab.winehq.org/mono/wine-mono> (its release on <https://github.com/madewokherd/wine-mono>) | MIT for its own code; Mono's parts LGPL or MIT X11 (some GPL), FNA Ms-PL and MIT, its libraries zlib and MIT, as its `COPYING` says | its release's MSI, unchanged, pinned by the SHA-256 Wine's appwiz.cpl names, installed into the template by `tools/make-prefix.py`; its runtime in the app's `pc5/mono`, its `COPYING` in `LICENSES/wine-mono/`, its source `wine-mono-11.3.0-src.tar.xz`, released beside the app and its sources archive |
| gbe_fork (release-2026_09_27, 7103add) | <https://github.com/Detanup01/gbe_fork> | LGPL 3.0 | its release's `emu-win-release-vs22.7z`, pinned by SHA-256, its regular `steam_api.dll` and `steam_api64.dll` unchanged in the app's `pc5/steam` (PC5 puts one in place of Valve's in a game that has it, `title/pc5_steam.c`); its `LICENSE` in `LICENSES/gbe_fork/`; its source in `PPSA11018-sources.tar.xz` |
| Mbed TLS 3.6.7 | <https://github.com/Mbed-TLS/mbedtls> | Apache 2.0 | its release archive, unchanged, pinned by SHA-256 and built into the eboot with `title/pc5_mbedtls_config.h` |
| GnuTLS 3.8.13 and nettle 3.10.2 | <https://www.gnutls.org>, <https://www.lysator.liu.se/~nisse/nettle/> | LGPL 2.1 or later, LGPL 3 or later | their release archives, unchanged, pinned by SHA-256 (prospero-win's `tools/build_tls_ps5.sh`) and linked into Wine's `libgnutls.prx` for schannel; licences in `LICENSES/gnutls` and `LICENSES/nettle` |
| Mozilla's root certificates | Debian's `ca-certificates` package (`/usr/share/ca-certificates/mozilla`) on the build machine | MPL 2.0 | the app's `pc5/ca-certificates.crt`, unchanged |
| QR Code generator, C (3c6d0b3) | <https://github.com/nayuki/QR-Code-generator> | MIT | `title/third_party/qrcodegen/` (`qrcodegen.c` and `.h`, unchanged, built into the eboot for Report on GitHub; its notice in `LICENSE` there) |
| stb_image 2.30 and stb_image_write 1.16 (a7d4c21) | <https://github.com/nothings/stb> | public domain or MIT | `title/third_party/stb_image.h` and `stb_image_write.h`, unchanged |
| Liberation 2.1.5 | <https://github.com/liberationfonts/liberation-fonts> | SIL Open Font License 1.1 | its 12 fonts as Ubuntu 24.04's `fonts-liberation` 1:2.1.5-3 ships them (pinned by SHA-256), unchanged, in the app's `win/wine/share/wine/fonts`; its `LICENSE` in `LICENSES/liberation-fonts/` |
| Droid Sans Fallback | <https://android.googlesource.com/platform/frameworks/base/+/refs/tags/android-7.1.2_r39/data/fonts/> | Apache 2.0 | `DroidSansFallbackFull.ttf` from Android 7.1.2, pinned by SHA-256, unchanged, in the app's `win/wine/share/wine/fonts`, and the Chinese and Japanese letters PC5's text uses rendered from it into `pc5/fonts-ja.bin`, `fonts-zh-Hans.bin` and `fonts-zh-Hant.bin`; its `NOTICE` in `LICENSES/droid-sans-fallback/` |
| Inter 4.1 | <https://github.com/rsms/inter> | SIL Open Font License 1.1 | `fonts/` (three of its files, unchanged, and `OFL.txt`) |
| FriBidi 1.0.18 | <https://github.com/fribidi/fribidi> | LGPL 2.1 or later | `third_party/fribidi-1.0.18/`: its library sources from the release archive (SHA-256 in `PC5-NOTICE`), unchanged, with `pc5-config/fribidi-config.h`; built into the eboot by `tools/build-fribidi.sh` for Arabic's joining and right-to-left order; its licence in `LICENSES/fribidi/` |
| Noto Naskh Arabic (ffebf8c) | <https://github.com/notofonts/noto-fonts> | SIL Open Font License 1.1 | `fonts/arabic/` (Regular and Bold, unchanged, pinned by SHA-256 in its `NOTICE`), its Arabic letters in `fonts.bin`; licence in `LICENSES/noto-naskh-arabic/` |
| Noto Sans KR 2.004 | <https://github.com/notofonts/noto-cjk> (tag Sans2.004, `Sans/SubsetOTF/KR`) | SIL Open Font License 1.1 | its regular and bold OTFs, pinned by SHA-256, read by `tools/make-font.py` at build time: the Korean letters PC5's text uses, rendered into the app's `pc5/fonts-ko.bin`; its `LICENSE` in `LICENSES/noto-sans-kr/` |
| Wine patches of PS5_MihawkOS v3.0.0-alpha-3, by mihawk-99 | <https://github.com/mihawk-99/PS5_MihawkOS> (`wine/patches/`) | LGPL 2.1 or later, as Wine | its patches 0910, 0913, 0914, 0965 and 1170, unchanged but for their context, as prospero-win's Wine patches 0915 and 0917 to 0920 (in `patches/prospero-win/`); patch 0914's free-memory count follows its patch 0912 |
| NFS Black Box's prospero-win patch 0004, by lavavex | <https://github.com/lavavex/nfs-blackbox-ps5> | LGPL 2.1 or later, as prospero-win | `patches/prospero-win/` (its author kept): the audio driver logs streams whose buffer runs short |
| Wine patches of PS5_MihawkOS 5.0.1-alpha-5 (a2ce6eb), by mihawk-99 | <https://github.com/mihawk-99/PS5_MihawkOS> (`wine/patches/`) | LGPL 2.1 or later, as Wine | its patches 0953, 2080 and 2081 (as Wine patches 0953 to 0955, their author kept) and 2082 (as 0945, its author kept, placed in this series' NtReadFile), in `patches/prospero-win/` 0067 and 0068: a 32-bit allocation below 4 GiB, faster file opens and reads. Wine patch 0944 (the instructions UMIP refuses) is PC5's own code, after its patch 2102's finding |
| Wine patches of PS5_MihawkOS 6.0.0-alpha-6 (6c920bf), by mihawk-99 | <https://github.com/mihawk-99/PS5_MihawkOS> (`wine/patches/`) | LGPL 2.1 or later, as Wine | its patches 2085 and 2152, unchanged, as Wine patches 0976 and 0977 (their author kept), in `patches/prospero-win/` 0095; and 0924 and 1188, unchanged, as Wine patches 0946 and 0947, in 0096 (120 Hz output) |
| Wine patches of PS5_MihawkOS v8.0.0-alpha-8 (780fc1a), by mihawk-99 | <https://github.com/mihawk-99/PS5_MihawkOS> (`wine/patches/`) | LGPL 2.1 or later, as Wine | what its patches 2427 (a process's command line), 2455 (the C++ 2010 to 2013 runtimes recorded as installed) and 2457 (the processor a thread runs on) do, written again as Wine patches 0967 and 0969 in `patches/prospero-win/` 0123 and in `title/pc5_game.c`; and the PCI ID of its 2408, in `patches/radv/` 0011 |
| Proton's AMD GPU Services library | <https://github.com/ValveSoftware/wine> (`dlls/amd_ags_x64`) | LGPL 2.1 or later, as Wine; its `amd_ags.h`, AMD's AGS SDK header, MIT | as prospero-win's Wine patch 0978 in `patches/prospero-win/` 0099, without its Unix side: Wine's builtin `amd_ags_x64.dll`, which AMD-sponsored games ask for the graphics driver's version |
| DXVK patch of PS5_MihawkOS 5.0.1-alpha-5, by mihawk-99 | <https://github.com/mihawk-99/PS5_MihawkOS> (`platform/dxvk/patches/`) | zlib, as DXVK | its patch 0006 as `patches/dxvk/` 0004 (its author kept): a Direct3D 9 reset onto a window that was never hooked doesn't crash |
| Wine patches of Leo Lobato's prospero-win (1bd9163), as Playden uses them | <https://github.com/leolobato/prospero-win> (`wine/patches/`) | LGPL 2.1 or later, as Wine | its patches 0871, 0956, 0958 to 0963, 0971, 0981 and 0984 (0984 placed in this series' driver), and its `pw_wine_pad_changes` in `wine/ps5/pw_wine_sink.c`, in `patches/prospero-win/` 0066; its patch 0993 (3926b27) in 0073; the change of its 0998 (7cccb5d), the video memory kept within 32 bits, as Wine patch 0966 in 0123; its patch 0975 (1abcbab), a decommitted page beside protected ones cleared through its host page, as Wine patch 1009 in 0141; its patches 1006 (b0656ab), 1001 (88caebe) and its msvcp90 narrow (fc7f6ba) as Wine patches 1010, 1011 and 1012 in 0142 to 0144; its translator changes ab6fc6e (decimal-adjust instructions) and 74fa4b0 (retired blocks per address) in 0145 and 0146 (LGPL 2.1 or later, as prospero-win) |
| Zink fix of Leo Lobato's PS5_Mesa (4778ff0), as Playden uses it | <https://github.com/leolobato/prospero-win> (46a3203 names it) | MIT, as Mesa | the same change, written again for prospero-win's pinned Mesa, as `patches/zink/` 0001: a destroyed context lets go of the swapchain image it was to present |
| Fixes of Leo Lobato's prospero-win (main, 2026-11-28), as Playden uses them | <https://github.com/leolobato/prospero-win> | LGPL 2.1 or later, as prospero-win and Wine | its commits bed7d8d (ws2_32 returns IPv4 hosts as mapped IPv6 with AI_V4MAPPED) and 17d47ea (a virtual link found in any letter case), unchanged, their author kept, as `patches/prospero-win/` 0184 and 0185; its Wine patches 1038, 0967, 1039 and 1040 as Wine patches 1051 (rewritten for this series' ps5drv.c) and 1052 to 1054, in 0186 |
| Playden's GOG store, by Leo Lobato and Playden's contributors | <https://github.com/leolobato/playden-ps5> (`src/gog`, `src/stores/gog*`, main 80bead7) | GPL 3.0 or later | how it signs in, lists the library, plans, downloads, checks and installs a GOG game and runs its install script, written again in C as `title/pc5_gog*.c`, `title/pc5_web_gog.h` and `title/pc5_ui_gog.h` |
| PC5 pull request #78, by SuperLeiyan | <https://github.com/bornaradusin/PC5/pull/78> | LGPL 2.1 or later; its DXVK patch zlib, as DXVK | `patches/prospero-win/` 0036 and 0037 (Wine patch 0491) and `patches/dxvk/` 0003, their author kept: a movie's reads answered at their own offset, the touchpad as the Xbox controller's Back, a shared render target that can be sampled |
| PC5 pull request #171, by SuperLeiyan | <https://github.com/bornaradusin/PC5/pull/171> | LGPL 2.1 or later | `patches/prospero-win/` 0056 to 0059 (their author kept), `title/pc5_tile.c`, `title/pc5_dds.c` and `tools/lapy-title.py`: home screen tiles that are apps of their own |
| FAudio a3b49d6 and 2ead980, by Ethan Lee, as prospero-win 0b0f0e3 by Leo Lobato backports them | <https://github.com/FNA-XNA/FAudio>, <https://github.com/mpereiraesaa/prospero-win> | zlib, as FAudio | `patches/prospero-win/` 0035 (Wine patch 0972, its author kept): FAudio's resampler stays inside its output buffer |

A home screen tile that is an app of its own (`title/pc5_tile.c`) is a few files PC5 copies
from its own folder on the console: its eboot.bin (prospero-win's, LGPL 2.1 or later),
`sce_module/libc.prx` (the PS5 boilerplate's, GPL 3.0 or later) and `lapy.elf` (Lapy's, MIT),
changed only where it names the app's title ID, so that it serves the tile. Their source is
the app's, in PPSA11018-sources.tar.xz.

PS5_MihawkOS's own code (GPL 3.0) is not in PC5: only the Wine and DXVK patches above, which
are under Wine's and DXVK's licences. PS5 MihawkGen, Mihawk's frame generator, is a project of its
own, in `libvulkan.prx` beside ps5-framegen, which is a GPL 3.0 work as a whole already. Nor is Playden's own code (GPL 3.0): only the Wine patches
of the prospero-win it uses, above.

Game covers are not part of PC5. On the console it downloads them, for the games the player
installs, from Steam's store, SteamGridDB (with the player's own key), GOG's catalogue,
PCGamingWiki and (for the Steam game it names) Wikidata, and keeps them with each game.
The sample covers in the tests and screenshots are drawn by `tests/make-sample-covers.py`
for made-up games.
