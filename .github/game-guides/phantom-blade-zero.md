<!-- names: Phantom Blade Zero | Phantom Blade 0 | PhantomBladeZero | PBZ | 影之刃零 | voices38 -->
Hi! This looks like **Phantom Blade Zero**. It runs in PC5, but it needs a few extra steps that are easy to miss, so here's the full guide (from #804). Please go through every step before anything else: most problems with this game are a step left out.

### Setting it up

1. **PC5 2.6.2-test7 or newer.** Don't copy any old `ntdll-pbz-fix*.zip` files from earlier comments: a normal PC5 update already has the fix. If you copied one by hand, update PC5 and don't copy it back.
2. **Load `kstuff` with SUD support**, instead of the regular `kstuff`: [`kstuff-v1.04-sud-test.elf`](https://github.com/youss17x/kstuff-ng/releases/tag/v1.04-sud-test).
3. **The 12 Visual C++ 2022 DLLs:** download [vc2022-14.51-x64-dlls.zip](https://github.com/user-attachments/files/35953156/vc2022-14.51-x64-dlls.zip) and put all 12 DLLs in the game's `system32` folder:
   `/data/prospero-win/prefixes/phantom-blade-zero/drive_c/windows/system32/`
   No registry edits are needed: PC5 does that part.
4. **The game's files and program:**
   - Merge the `voices38` files into the game's main folder (next to `Engine` and `ProjectPBZ`), not into a `voices38` folder of their own.
   - In PC5, press **△** on the game, then **Manage › Change program**, and choose **`platform\steam\PBZ.exe`** (not `ProjectPBZ-Win64-Shipping.exe`).
5. **PC5's options for the game:**
   - **Direct system calls:** On (required)
   - **Resolution:** 1080p
   - **Graphics memory:** Auto (4 GB)
   - **CPU cores:** 4
   - **Stutter fix:** Off
6. **In the game's own settings:** the **High** preset (4K or Ultra runs out of memory). Some places are heavier than others: if it runs out of memory or crashes in one spot, set the game's resolution to **720p** for that part.

### Common errors

- **`signal 12 (SIGSYS)`** or **`0xa002030a`**: the SUD `kstuff` from step 2 isn't loaded, or **Direct system calls** isn't On.
- **A Visual C++ runtime message**, or a crash at the S-GAME screen: the 12 DLLs from step 3 are missing.
- **`Failed to open descriptor file ../../../voices38/ProjectPBZ.uproject`**: the wrong program is chosen, or the `voices38` files aren't merged into the main folder (step 4).
- **It froze once, and now freezes every time it starts:** delete the files in the game's shader cache folder, `/data/prospero-win/prefixes/phantom-blade-zero/drive_c/Games/Phantom Blade Zero/ProjectPBZ/Saved/Cache` (the game builds its shaders again on the next start). See #982.

### Known issues (no need to report these)

- A rare crash, or the game closing, about 30 seconds after it starts. Starting it again usually works.
- `CE-108255-1` partway through the game, for example in the horse-cart scene. This is still being looked into.

If you've done every step and it still fails, please reply here with your **PS5 firmware** and attach the newest zip from `/data/prospero-win/logs/`.
