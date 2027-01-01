# Testing PC5 on a PS5

What to try on a console, with what to look for on screen and in the log. A session's log is
`/data/prospero-win/logs/session-N.log` while it runs; when PC5 next opens it deletes the
logs of sessions that went well and keeps the others as `logs/issue-<when>_<game>.log`. To
keep every log while testing, set Settings › Keep all logs to On first. PC5's lines start
with `PC5 `.

## PC5

| # | Do | Expect on screen | Expect in the log |
| --- | --- | --- | --- |
| 1 | Replace the `PPSA11018` folder with the new one, start PC5 | the tile shows the tower without lettering; the library | `PC5 start version=1.2.1 …`, `PC5 controller reset light=0 triggers=0` |
| 2 | Options › About PC5 | version 1.2.1 and the free space | |
| 3 | Options › Updates | "No PC5 release is published on GitHub yet" (until there is one) | `PC5 update state=2` (2: none published) |
| 4 | Options › In games: change Vibration, Light bar and Adaptive triggers; Options › Overlay: turn Show FPS on, pick a corner | the values change and stay after restarting PC5; Trigger rumble / Trigger resistance appear only with their effect on | `PC5 settings fps=1 …`; `/data/prospero-win/pc5/settings.txt` |
| 5 | Options › Game maintenance › Install games from USB, tick two folders with □, press Options | "Getting ready 1 of 2", then the list with covers | `PC5 folder=… queue=1/2`, `PC5 cover choices=… queue=…` |
| 6 | ✕ on one, L1 / R1, ✕ (Done) | another cover; back to the list | |
| 7 | Options (Install all) | "Game 1 of 2", "Step 1 of 3 …" with MB/s on every step, then a summary | `PC5 install id=… queue=1/2`, `PC5 queue done installed=2 of=2` |
| 8 | Install again, press ○ during the copy, choose Stop this game | that game stops, the next one installs | `PC5 install ended cancelled=1` |
| 9 | △ on a game › Change program | its programs; choosing one says "… starts … now" | `PC5 program id=… exe=…` |

## In a game

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 10 | Start GTA IV | the loading screen: the glowing PC, "LAUNCHING GAME" and a bar filling (no game name), then the game | `PC5 game fps=… tint=…`, `PW_WINE64 profile … dll_overrides=d3d8,d3d9,d3d10core,d3d11,dxgi=n;d3d12,d3d12core=b`, no `Unhandled page fault` |
| 11 | With Show FPS on | the counter in the chosen corner, once the game shows its picture | `PW_WINE64 pc5 vulkan hud=1 stats=1 tick=1 color=1` |
| 11b | Overlay: every line on, then start a game | FPS, MS, CPU %, CPU °C, SOC °C and RAM used/total in the chosen corner, updated every second; a line the console can't read is left out | `PC5 overlay lines=0x3f cpus=16 cpu_temp=… rc=0 soc_temp=… rc=0 memory=…M/…M rc=0` |
| 12 | Light bar: Game's colour, then Follows the screen | the cover's colour; then the screen's, changing with it | `PC5 light bar … rc=0` |
| 13 | Adaptive triggers: Rumble, then Resistance, then Rumble + resistance | L2/R2 buzz when the game rumbles; then push back; then push back and buzz while it rumbles | `PC5 triggers rumble mode=2 rc=0`, `PC5 triggers resistance mode=1 rc=0` |
| 14 | Trigger rumble and Trigger resistance at 25 %, then 100 % | a faint buzz and a light push at 25 %; strong at 100 % | `PC5 game … trigger_rumble=25 trigger_resistance=25 …` |
| 14b | Vibration 25 %, then Off | weaker rumble; then none | `PC5 game … vibration=25 …` |
| 15 | Hold the touchpad and Options for 2 seconds | a short buzz, the game closes (or is ended after 5 s), PC5 shows | `PW_WINE64 close requested by=combo` |
| 16 | A game that closes at once (or crashes) | PC5, when it opens, says so and names the kept log | `PC5 logs kept=1 newest=…` |
| 16b | Start Unrailed 2: Back on Track | it gets past its start to its menu | no `GetComputerName` failure |
| 16c | Samurai Warriors 4 DX: play a stage for 15 minutes | the sound plays on and the game doesn't crash | no `Unhandled page fault` |

## Controllers

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 17 | △ on a game › Controller: Xbox controller, DualSense, Keyboard & mouse | the row changes, and stays after restarting PC5; Button mapping shows only with Keyboard & mouse | `prefixes/<game>/pc5/controls.txt` has `mode = …` |
| 18 | Keyboard & mouse › Button mapping: give Cross a key, move the pointer to the left stick, change its speed, start the game | the key, the pointer and its speed in the game; Reset to default brings W A S D back | `PW_WINE64 profile … input=keyboard …` |
| 19 | DualSense, then start a game with DualSense or SDL support (or a DirectInput game) | the game finds a controller and shows PlayStation buttons (an SDL game); the buttons, sticks and triggers work | `PW_WINE64 display … xinput=0 dualsense=1`, `PW_WINE64 dualsense output=1 motion=ok rc=0`, `xinput: the controller is a DualSense (054c:0ce6, …)` |
| 20 | In that game: something that rumbles, changes the light bar or sets the triggers | the motors at Vibration's strength; the game's colour on the light bar; the game's trigger effects | `PW_WINE64 dualsense output set=…`, `PC5 light bar the game's …`, `PC5 triggers game effects=… rc=0` |
| 21 | DualSense: the touchpad and tilting the controller in a game that uses them | the game follows the finger and the tilt | |
| 22 | Xbox controller, then a game that reads controllers through Windows.Gaming.Input (Deep Rock Galactic Survivor, other Unity games) | the game finds the controller: buttons, sticks and triggers work, and its rumble reaches the motors | `PW_WINE64 rumble left=… right=… status=ok` when it rumbles |

## Frame generation

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 23 | △ on a game › Frame generation: 30 → 60 fps, then start a game that keeps 30 fps or more, with Show FPS on | the game moves at 60; the overlay shows about 60 | `PC5 game … frame_generation=1`, `pw_framegen: on, 29.92 fps shown at 59.84`, `pw_framegen: swapchain …x… format …, … images`, then every 10 s `pw_framegen: frames=… generated=… late=… engaged=1` with generated close to frames |
| 24 | In that game: a busy scene where it falls below 30, then back | no stutter beyond the game's own; at 30 again it goes back to 60 | `pw_framegen: frame … ms late; shown as it is`, later `engaged=1` again |
| 25 | Frame generation Off, start the game again | the game at its own rate | `PC5 game … frame_generation=0`, no `pw_framegen:` lines |

## Videos and sound

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 26 | A game installed with PC5 1.1.1 or older, started for the first time with 1.2.1 | it starts as before | `PC5 prefix media registered`, once: not on the next start |
| 27 | A game that plays a video through Windows at its start or in its menus (a `.wmv`, `.mp4`, `.avi` or `.mpg` among its files; not Bink `.bik`, which games decode themselves) | the video plays with its sound, and the game goes on after it | no `Unhandled page fault`; no `couldn't load in-process dll` or `err:` lines for `winegstreamer` or `winedmo` |
| 28 | A game whose music or speech is WMA or MP3 (`.wma`, `.mp3`, `.xwma` among its files) | it plays | no `Unhandled page fault` |

| 29 | A game installed before 1.3.0, started the first time with 1.3.0 | it starts as before | `PC5 prefix DXVK updated`, once: not on the next start; DXVK's log line `DXVK: v2.6.2-prospero2-1-g…` |
| 30 | A game whose movie player shares a picture from Direct3D 9 to Direct3D 11 (a game that loads both `d3d9.dll` and `d3d11.dll`, with `MFReadWrite.dll`) | its movies play | `D3D9: Sharing the Direct3D 11 device's Vulkan device…`; no `Failed to create shared resource` or `OpenSharedResourceGeneric: Handle not found` |

## Home screen tiles and covers

With ShadowMountPlus and elfldr running.

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 31 | △ on a game › Home screen tile | "Added to the home screen", the row says On with the tile's ID; the tile appears on the home screen with the game's cover | `PC5 home tile added …`; `/data/homebrew/PPSA99xxx/forwarder.json` |
| 32 | Start the game from its tile, play, then hold the touchpad and Options | PC5 opens straight into the game (no library); leaving the game goes back to the home screen, not to PC5, with no error | `PW_WINE64 args … tile=<game> exit_after=1`, `PW_WINE64 exit to the home screen: started from a tile app=…` |
| 33 | △ › Home screen tile again (Off), and uninstall a game that has a tile | the tile's folder is gone from `/data/homebrew` (delete the tile on the home screen if it stays) | `PC5 home tile removed …` |
| 34 | Without internet: install a game whose USB folder has a `cover.png` | the review screen offers "your picture" first; the library shows it | `PC5 cover choices=…` |
| 35 | Put `<game's name>.png` in `/data/prospero-win/covers/`, open PC5 | that game's cover becomes the picture, and its tile's picture too if it has one, after the tile is turned on again | |

## Pop-ups

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 36 | Xbox controller or DualSense: a game that shows a Windows warning box before it starts | ✕ presses its highlighted button, the D-pad moves between Yes / No; the game then starts and the controller works in it as before | |
| 37 | In that game after the box: press ✕ and the D-pad during play | the game sees them as controller buttons only (no Enter or arrow keys, e.g. no text box reacting) | |

## Crash report

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 38 | A game that crashes at start (its `issue-…` log has `Unhandled page fault`) | PC5 says it crashed, as before | after `Unhandled …`: `wine: crash report: eax=…` (or `rax=…`), `wine: crash report: at L"…"+0x…` and `wine: crash report: stack+0x… L"<game>.exe"+0x…` lines |

## Drive letters

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 39 | A game that looks up its drive at start (one that crashed with `write access to 0000002C` before 1.3.1) | it gets past the start | no `Unhandled page fault` at that point |

## Memory, threads and logs (1.4.0)

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 40 | Any game | it starts as before | `wine-ps5: memory for programs: … MiB of … MiB direct memory free, reported as 16384 MiB`; `wine-ps5: address space for programs: 16 GiB at 0x1000000000, more when needed up to …` |
| 41 | A game that checks for enough memory (one that said "minimum specs" or "not enough memory") | no memory warning | |
| 42 | A 64-bit game that crashed with `map_view anon mmap error Cannot allocate memory` | it goes on past that point | `wine-ps5: address space for programs grows by …`, no `anon mmap error` |
| 43 | A 32-bit game without the large-address flag | it starts as before | `wine-ps5: a 32-bit program without the large-address flag: 4 GiB of address space…` |
| 44 | △ on a 32-bit game › Memory to 4 GB, start it, then back to Auto | it starts both times | `PC5 game … memory_32bit=4gb` and `…: 4 GiB of address space, as one with it`; on Auto `memory_32bit=auto` and, for a program without the flag, `…: 2 GiB of address space (PW_LARGE_ADDRESS_AWARE=0)` |
| 45 | A game that starts hundreds of threads (one that logged `kqueue failed with error: 24`) | it goes on past that point | no `kqueue failed`; `wine-ps5: threads in the server's table: 256` and more, no `cannot register thread` |
| 46 | Play a game for a while, then close it, and open its kept log (Keep all logs) | the log starts with the session's first lines | `…-start.log` beside it when the session was long; repeated lines as `the line before came N more times` |
| 47 | A game with sound | it sounds as before | `wineps5: stream … opened: 48000 Hz, …`; any `ran short in … of 1000 grains` names a stream the game fed late |
| 48 | A game with Direct3D 9 and 11 movies (one that shares a picture between them) | its movies play | `PC5 prefix DXVK updated` once (a game installed before 1.4.0); `LocalShare: … textures shared within the process (… MiB), … added, … removed` |

## Resolution, .NET, fonts and the game's own DLLs (1.5.0)

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 49 | △ on a Direct3D game › Resolution to 1440p, then 4K, starting it each time | its picture is sharper each time, and fills the screen | `PC5 controls … resolution=1440p`, then `resolution=2160p` |
| 50 | A .NET game (XNA/FNA, MonoGame or WinForms), the first time | "Setting up .NET for your games, once" counts up, then the game starts | `PC5 dotnet runtime copy to=…/pc5/mono-11.3.0 entries=…`, `PC5 dotnet runtime copied entries=…` |
| 51 | A second .NET game | it starts without setting up .NET again | no `PC5 dotnet runtime copy` |
| 52 | A .NET game installed before 1.5.0 | it starts | `PC5 prefix .NET updated` once |
| 53 | A game with Japanese, Chinese or Korean text drawn with Windows' fonts (or a launcher in one of those languages) | the text shows, not empty boxes | `PC5 prefix fonts named` once (a game installed before 1.5.0) |
| 54 | A Direct3D 12 game | it starts as before or better (VKD3D-Proton 3.0.1) | `PC5 prefix DXVK updated` once (a game installed before 1.5.0) |
| 55 | A game that carries its own `d3dcompiler_47.dll` or Visual C++ runtime beside its .exe | it starts as before | |

## Typing (1.6.0)

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 56 | In a game with a text box (a name, a chat line), put the cursor in it, click the touchpad with two fingers, type "Né 1", choose Done | the PS5's keyboard opens over the game, and "Né 1" appears in the box | `PC5 keyboard module status=0 handle=… init=1 status=1 result=1 term=1 common=…`, `PC5 keyboard open rc=0`, `PC5 keyboard text: 4 characters to type`, `PC5 keyboard typed 4 characters` |
| 57 | Open the keyboard again and cancel it | it closes, nothing is typed, the game carries on | `PC5 keyboard closed: cancelled` |
| 58 | Click the touchpad with one finger (DualSense or Xbox controller mode) | the game gets the click as before | no `PC5 keyboard` line |

## Aspect ratio (1.6.0)

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 59 | A 4:3 game drawn with Direct3D (set to a 4:3 resolution such as 1024x768 in its options), △ › Aspect ratio › Stretch, start it | the picture fills the screen, wider than before | `PC5 game … aspect_ratio=stretch`; `wsi/videoout: a 1024x768 swapchain presents stretched to 1920x1080 at (0, 0)` |
| 60 | The same game with Aspect ratio › Keep | bars at the sides, as before | `wsi/videoout: … presents scaled to 1440x1080 at (240, 0)` |
| 61 | A DirectDraw game with a 4:3 picture, Stretch | the picture fills the screen | `PW_WINE64 profile … scaling=2` |

## Launchers (1.6.0)

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 62 | A game whose own launcher (a program in its folder) starts the game: set Change program to the launcher, start it, press its Play | the launcher closes and the game starts | `wine-ps5: hand-off to C:\Games\…: this program ends and the title starts it`, `PC5 hand-off: … starts the program its launcher started`, then the game's own session |
| 63 | Close the game, start it again from PC5 | the launcher comes up again | `PC5 play id=…` with the launcher's profile |
| 64 | A game whose crash reporter or updater starts (a name with crash, report, update…) | it isn't started in the game's place | `wine-ps5: … is a helper: not handed off` |

## Resolution and reports (1.6.1)

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 65 | A game that loads Direct3D or Vulkan itself (Enshrouded), installed before 1.6.1: open its menu, then start it once and open the menu again | the Resolution row shows after the start | `PC5 profile` with `graphics = dxvk` (or vkd3d) for it |
| 66 | Any session (PC5, then a game) | | `PC5 system firmware=… data_free=… version=…` (the version in Options › About PC5) in both logs |
| 67 | A game with a crash handler of its own that crashes (Grim Dawn 64-bit) | PC5 says the game stopped with an error when it opens next | `wine: … handed to the program's own crash handler` followed by `wine: crash report:` lines |
| 68 | In that message, press △ | a QR code; scanning it opens GitHub's New issue form for PC5, its title and text filled in | `PC5 report log=issue-….zip link=… qr=…` |
| 69 | Copy the zip it names off the console and open it | PC5's log, about.txt, and under game/ the game's own logs and dumps from that session | |
| 70 | Play a game that works, close it, open PC5 | a `log-…_<game>.zip` for it in `logs/`; playing it again leaves only the newer one | |
| 71 | During a game, hold the power button until the console turns off; start it, open PC5 | that game's newest `log-…` (or `issue-…`) zip holds the session up to a few seconds before the power went | its about.txt says the log has no end line |

## Fixes (1.6.2)

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 72 | Unzip `PPSA11018.zip` on a Windows PC, copy the folder to the console with a USB drive, then start a .NET game for the first time | the .NET copy finishes and the game starts | `PC5 dotnet runtime copied entries=…`, no `PC5 problem play` |
| 73 | Install a game whose program's name holds a helper's word (Crashlands 2's `Crashlands2.exe`) | it installs, with that program chosen | `PC5 install … exe=Crashlands2.exe` |
| 74 | Start a game installed with 1.6.0 or older | it starts as before | `PC5 prefix system files added …` the first time, nothing the next time |

## Maths under Direct3D 9 (1.6.3)

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 75 | A 32-bit Direct3D 9 game that crashed after some minutes in `MSVCR90.dll` (Blur): play it for 15 minutes or more | it doesn't crash | no `crash report: at L"MSVCR90.dll"` |
| 76 | Any 32-bit Direct3D 9 game that ran before | it runs as before: picture, sound, menus | |

## More than one player (1.6.5)

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 77 | A game with local multiplayer, set to Xbox controller: start it, then turn on a second controller and sign in with it as another user | the game finds a second controller within a second; both control their own player | `PW_WINE64 display … players=up-to-4`, `PW_WINE64 players signed in: signed-in signed-in - -`, `PW_WINE64 player 2 joined: signed-in user 2 handle=…` (no console user numbers) |
| 78 | The same, the game rumbling for player 2 | only player 2's controller rumbles, at Settings › In games › Vibration | `PW_WINE64 player 2 rumble left=… status=ok rc=0` |
| 79 | Sign player 2 out while the game runs, then in again | the game loses the second controller, then finds it again | `PW_WINE64 player 2 left: user … signed out`, then `joined` again |
| 80 | The same game set to DualSense, with two controllers | player 1 is the DualSense (PlayStation buttons), player 2 an Xbox controller | `players=up-to-4`, `player 2 joined` |
| 81 | A game set to Keyboard & mouse, with two controllers signed in | only player 1 controls it | `players=1` |
| 82 | With two players in a game, hold the touchpad and Options on player 2's controller, then on player 1's | player 2's does nothing; player 1's leaves the game | `close requested by=combo` once |

## DirectInput (1.6.5)

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 83 | A game that reads its controller with DirectInput (Need for Speed: Most Wanted, 2005, without its XInput mod), set to Xbox controller | the controller works in the game and its controls menu: sticks, both triggers, D-pad, buttons | |
| 84 | The same with two controllers signed in | the game lists two "Controller (XBOX 360 For Windows)" | |
| 85 | A game that reads both XInput and DirectInput (most from after 2006) | each controller counts once, not twice | |

## DirectDraw and batch files (1.6.6)

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 86 | A DirectDraw game that draws in 3D (Breath of Fire IV): start it | it shows its picture instead of closing after a few seconds | `zink provider=ok … architecture=pe32`, no `Failed to get a GL context` |
| 87 | A 2D DirectDraw game that ran before | it runs as before | `zink provider=ok` |
| 88 | Install a game whose folder has a `Launch.bat` that starts its program with options | the review screen offers `Launch.bat` first, with the program's bits and graphics; the game starts with the batch file's options | `PC5 install … exe=Launch.bat`, the profile's `arguments =` holds them |
| 89 | △ › Change program on that game, choose the game's `.exe`, then the `.bat` again | each starts the game | |

## Updating itself and the startup sound (1.7.0)

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 90 | Open PC5 | its sound plays on the controller's speaker | `PC5 startup sound user=signed-in init=0 port=…` (port not negative), then `played=… output=0` |
| 90a | Settings › In games › Startup sound: step through the sounds | each plays as it is chosen; Off plays nothing; the one left chosen plays when PC5 next opens | `PC5 settings … startup_sound=<name>` |
| 90b | Put a `.wav` (44.1 kHz stereo) in `/data/prospero-win/sounds/`, open Settings | it is in the list under its name and plays | |
| 90c | With games installed by 1.7.x, open the library and wait | each game's background fades in behind the covers once found; scrolling through games fades between them | `PC5 backgrounds to look for=…`, `PC5 background game=… from=Steam` (or GOG) |
| 90d | Put `/data/prospero-win/backgrounds/<game name>.jpg`, close and open PC5 | that picture is the game's background | `PC5 background game=… from=your picture` |
| 91 | Start a game, leave it | no sound when PC5's screens are back | no `PC5 startup sound` line in that session |
| 92 | Settings › In games › Startup sound: Off; close PC5 and open it | no sound | no `PC5 startup sound` line |
| 93 | With a newer release on GitHub, open PC5 | it asks: Update now or Later | `PC5 update state=4 latest=… zip=1` |
| 94 | Later | the library; Settings › Updates shows Update now | `PC5 update later` |
| 95 | Update now, then ○ during the download | it stops; PC5 is as it was | `PC5 update stopped: Cancelled.` |
| 96 | Update now, let it finish | the progress bar through download, unpacking and putting the files in place, then "PC5 x.y.z is installed"; ✕ (Restart PC5) starts the new version, with no error from the console | `PC5 update folder=…`, `download rc=0 status=200`, `placed=…`, `registration copies=…`, `done`, `PC5 restarting after its update` |
| 97 | After the restart, Settings › About PC5; then close PC5 and open it from the home screen | the new version both times; games, saves and settings as before | `PC5 start version=…` the new one |
| 98 | PC5 installed on a USB drive (homebrew folder), Update now | as on /data; the work folder `pc5-update` on that drive is gone afterwards | `PC5 update folder=/mnt/usb…` |

## Updating games, kept saves, movies and the touchpad (1.8.0)

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 99 | Play a game and save; put a newer copy of its folder (another file changed) on the USB drive; △ › Update, choose it, Update | "Updating …" through copying, checking and putting the files in place, then "… is updated"; the game starts with its save; the changed file is the new one | `PC5 update id=… from=…`, `PC5 updated id=… files=…` |
| 99a | △ › Update, choose another game's folder | "… can't be updated: This folder doesn't have …" | `PC5 problem update …` |
| 99b | △ › Update, then ○ while it copies, Stop | "Update stopped"; the game plays as before | `PC5 update ended cancelled=1` |
| 100 | △ › Uninstall › Keep saves | "… is uninstalled", saves kept; Options › Game maintenance › Uninstall game lists "Saves of …" after the games | `PC5 uninstall id=… keep_saves=1` |
| 100a | Install the same game again | "Put back the saves of …?"; Put them back: the game starts with its save and its options | `PC5 install saves=…/saves/…` |
| 100b | Keep saves again; Options › Game maintenance › Uninstall game › Saves of … › Delete | "The saves of … are deleted"; the row is gone | `PC5 saves delete name=…` |
| 101 | A game with WebM or ASF movies | the movies play smoothly, in time with their sound | no `EBML` warnings from FFmpeg |
| 102 | A game whose Back opens a menu, Xbox controller mode: press the touchpad | the game's Back menu, and no share menu from the console | |
| 103 | Update PC5 from 1.8.0 to this version (Settings › Updates › Update now; from 1.8.2, Settings › System), then Restart PC5 | PC5 opens again by itself, the new version in About PC5, no CE-108255-1 | `PC5 restarting after its update eboot=/app0/eboot.bin` |
| 104 | △: the game menu; Graphics, Appearance, Manage; ○ in a group | five rows (six with Keyboard & mouse); each group's rows; ○ back to the first page on the group's row, △ to the library | |
| 105 | △ › Appearance › Cover; L1/R1; △, type another name, Done; ✕ | the cover it has first, then those found; the PS5 keyboard with the game's name; covers for the name typed; the library shows the new cover | `PC5 picture choices=…`, `PC5 screens keyboard open rc=0`, `PC5 picture saved kind=cover … failed=0` |
| 105a | △ › Appearance › Background; a Steam match; ✕; then Background › None | the background behind the library changes; with None, PC5's own backdrop | `PC5 picture saved kind=background … failed=0` |
| 106 | Fresh console (no `/data/prospero-win` yet): open PC5, then list `/data` over FTP | `prospero-win` is `drwxr-xr-x` (or more open), not `drwx------`; FTP can open it | |
| 107 | A Direct3D 12 game that needs feature level 12_0 (Unreal Engine 5) | no message from the game about DirectX 12 feature level 12_0; it goes on starting | |
| 108 | A game whose sound engine asks for spatial audio (7.1.4) | it has sound | `stream … opened: … 12 channels`, no `stream refused` |
| 109 | `prefixes/<game>/pc5/winedebug.txt` with `err+all,+loaddll,+process,+seh`; start the game | the log has the extra channels | `PW_WINE64 winedebug=err+all,+loaddll,+process,+seh` |
| 110 | Settings › System › Startup sound | the list has no "PC5"; cheap chinese speaker is the default | |

## The library's new look, System, picture sources, Java and batch games (1.8.2)

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 111 | Open PC5 with a few games; move left and right | covers stand on a floor that mirrors them, the side ones turned a little towards the middle; the chosen one framed and lit in its cover's colours; its name and a pill with its bits, graphics and size under it; "N GAMES" at the bottom right; moving stays smooth | |
| 112 | Choose a game with a background, then one without | the background behind the covers, mirrored in the floor; for the other, a backdrop of its cover's colours | |
| 113 | Settings: the first page; System | Game maintenance, In games, Overlay, System, About; System has Startup sound, Startup sound volume (while a sound is chosen), Keep all logs, Picture sources, Check when PC5 opens, Check now | |
| 114 | System › Startup sound volume: 50 %, then 10 %; close PC5 and open it after each | the sound plays as the volume changes, quieter at 50 %, quiet at 10 %, and at that volume when PC5 opens; the console's Controller Speaker Volume doesn't change it | `PC5 settings … startup_volume=50`, `PC5 startup sound … volume=… percent=50 level=8192` (volume not negative) |
| 115 | System › Picture sources: Steam off; △ › Appearance › Cover on a game | no Steam cover among those found; the screens don't say where a picture comes from | `PC5 settings … pictures_off=0x1` |
| 116 | △ › Appearance › Cover on a game Steam's search misses but PCGamingWiki or Wikidata has | a cover found | `PC5 picture choices=…` |
| 117 | A Java game that carries its own runtime (`runtime/bin/server/jvm.dll`), made with jpackage | it shows as OpenGL; it starts in one program (no "process creation is not supported" for its own program) | `PC5 Java launcher: C:\Games\…\app in PATH`, `Loaded … jvm.dll` |
| 118 | A game that starts from a .bat file whose program is 64-bit, installed with an earlier PC5 as 32-bit | it starts as 64-bit | `zink provider=… architecture=pe64` |

## Scrolling, 32-bit FS, no 16-bit kernel, CPU sharing, firmware (1.8.3)

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 119 | Open PC5 with 20 or more games, some with backgrounds; hold left, then right | the covers move smoothly, at the console's frame rate; a game's background shows a moment after it is chosen | |
| 120 | Fallout or Fallout 2 (falloutw.exe, fallout2.exe) | it gets past startup to its own screens | `wine-ps5: 32-bit FS base repaired (1): … for %fs:18, fs 0013 base …`: send the line |
| 121 | A game that looks up kernel32's UTRegister (Brian Lara International Cricket 2007), without a krnl386 override | it doesn't close at once; no `i386_set_ldt: Invalid argument` | `process_attach failed for forward 'krnl386.exe16.UTRegister'` |
| 122 | △ › Graphics › CPU sharing On on a game; start it | it plays; for a game that stopped for seconds at a time (Ori and the Blind Forest in Xbox mode), it no longer stops | `PW_WINE64 runtime thread_scheduling=1` |
| 123 | Open PC5 | the log names the firmware the console's Settings › System › System Software shows | `PC5 system firmware=13.60 …` (with `reported=…` when libkernel answers another): send the line |
| 124 | A 4:3 game that draws its own pointer from DirectInput's motion, Aspect ratio Keep, Keyboard and mouse with the pointer on; push the pointer right and down | the game's pointer reaches the right and bottom edges | |
| 125 | Open PC5 with a startup sound chosen, on a console whose own system is older (9.60, for one) | it opens and plays the sound | `PC5 startup sound … percent=100 level=32768`, then `played=… output=0`: send the lines |

A non-zero `rc=` on the light bar or triggers lines means the console refused that call; send
that log. On the startup sound line, a negative `port=` means the console refused the
controller's speaker.

## A launcher's game as itself, Game maintenance (1.8.6)

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 126 | A game whose 32-bit launcher starts a 64-bit game (or a launcher and game that draw differently), installed on its launcher: start it | the launcher closes and the game starts, and plays as when it is chosen with △ › Manage › Change program | `PC5 hand-off: … starts the program its launcher started` |
| 127 | Options: the first page; Game maintenance | Game maintenance, In games, Overlay, System, About; Game maintenance has Install games from USB, Uninstall game, Game compatibility list; ○ from Install's and Uninstall's lists comes back to their rows there | |
| 128 | Game maintenance › Game compatibility list; scan the code with a phone | the phone opens the wiki's Game compatibility page; ○ comes back to the row | `PC5 compatibility list qr=…` (not 0) |

## Settings tools, a smaller display mode, XInput by WMI, a loopback network, crash logs (1.8.8)

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 129 | Far Cry (FarCry.exe), which starts `Bin32\FarCryConfigurator.exe /Caller=FarCry` as it opens | it goes on to its own screens; it doesn't close and start the configurator | `wine-ps5: …FarCryConfigurator.exe is a helper: not handed off` |
| 130 | A game that follows the system's pointer, at a display mode smaller than the desktop (Sacred Underworld at 1024x768), Keyboard and mouse with the pointer on; push the pointer right and down | the game's pointer reaches the right and bottom edges; the picture is where it was | |
| 131 | Batman: Arkham Knight, Controller mode Xbox controller | the controller plays the game | |
| 132 | A Java game that lists the network interfaces (Shattered Pixel Dungeon: start a new game) | the new game starts | `wine: no nsiproxy (\\.\Nsi: error 2), NSI answers with the loopback interface alone` |
| 133 | An Unreal Engine 5 game on Direct3D 12 that makes a shared resource as it starts (STRETCHER.MEN) | it gets past its start, with no crash in `vkGetMemoryWin32HandleKHR` | |
| 134 | A game that crashes, then keeps logging (its own crash handler, or a game with a `winedebug.txt`) for a minute or more | its `issue-…zip` has `…-crash.log` with Wine's `Unhandled …` line in it | |
| 135 | Brian Lara International Cricket 2007: △ › Manage › Change program | ICC2007.exe first, HardwareSetup.exe after it | |
| 136 | After a game crashed: △ on PC5's message, scan the code with a phone | GitHub's form **A game doesn't run** opens, its title, Game, Program, PC5 version, Firmware and What PC5 saw filled in | `PC5 report log=… link=…` |

## Updates that download only what changed (1.9.0)

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 137 | Update PC5 1.8.8 to 1.9.0 (Settings › System › Update now) | the download is the whole app's size (about 400 MB); 1.9.0 then has `pc5/manifest.txt` in its folder | `PC5 update using PPSA11018.zip size=…` |
| 138 | With 1.9.0 installed and the next version published: open PC5 | "PC5 x.y.z is available" gives the update zip's size (the release's `PPSA11018-update.zip`), not the whole app's; Later: Settings › System | `PC5 update state=4 latest=… zip=1` |
| 139 | Update now, let it finish, Restart PC5 | the download is about the update zip's size and quick; then "PC5 x.y.z is installed"; the new version in About PC5; games, saves and settings as before | `PC5 update version=… update_zip=…`, `PC5 update using PPSA11018-update.zip size=…`, `download rc=0 status=200 bytes=…` (the update zip's size), `PC5 update the update zip holds … of the release's … files; the rest are in place`, `placed=…`, `done` |
| 140 | Update now, then ○ while the update zip downloads | it stops; PC5 is as it was; it doesn't go on to the whole app | `PC5 update stopped: Cancelled.` |
| 141 | Put 1.9.0 back, change one of its files that the next version doesn't change (add a line to `LICENSE` over FTP), then Update now | the update zip is downloaded first, then the whole app; the update is installed and `LICENSE` is the release's again | `PC5 update can't use the update zip (1 files aren't in the update zip or on the console as it needs them); downloading the whole app`, then `PC5 update using PPSA11018.zip size=…` |
| 142 | Put 1.9.0 back and delete its `pc5/manifest.txt`, then Update now | only the whole app is downloaded; the dialog gave the whole app's size | `PC5 update: PC5's folder has no list of its files (pc5/manifest.txt), so the whole app is downloaded` |

## The thread data of 32-bit code the console didn't repair (1.9.1)

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 143 | Fallout 1's falloutwHR.exe (the high-resolution patch's program): start it | it gets past its start to its intro or menu, with no crash in `ntdll.dll` reading FF81C098 | `wine-ps5: 32-bit FS base repaired (1)`, then if the console didn't take a repair, `the 32-bit FS base repair didn't take at …` once and `32-bit %fs: access done by Wine (1): …`; no `the 32-bit FS base was not repaired` |
| 144 | Fallout 1's falloutw.exe and Fallout 2's Fallout2.exe and HR.exe | they start as on 1.9.0 | as on 1.9.0 |
| 145 | Update from 1.9.0 to 1.9.1 with PC5's updater | the download is about the update zip's size, far less than the whole app | `PC5 update using PPSA11018-update.zip size=…` |

## Graphics API per game, a large overlay (1.9.2)

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 146 | △ on a Direct3D 11 game › Graphics | Graphics API first: Auto, then WineD3D, WineD3D on Vulkan, Auto again with ✕ or right | `PC5 controls id=… graphics_api=WineD3D` |
| 147 | Start it with WineD3D | it starts and draws, slower than with DXVK | `dll_overrides=d3d8,d3d9,d3d10core,d3d11,dxgi,d3d12,d3d12core=b;opengl32=n`, `zink provider=ok`, wined3d's `GL_RENDERER "zink …"` |
| 148 | Start it with WineD3D on Vulkan | it starts and draws | `PW_WINE64 debug_env=WINE_D3D_CONFIG`, no `zink provider` line |
| 149 | A Direct3D 12 game: Graphics API › Wine's VKD3D, start it | it starts (or fails differently than with VKD3D-Proton) | `dll_overrides=…d3d12,d3d12core=b`, no `vkd3d-proton` lines |
| 150 | A DirectDraw game (Baldur's Gate II): Graphics API › WineD3D on Vulkan, start it | it draws; compare its pauses with Auto | `PW_WINE64 debug_env=WINE_D3D_CONFIG` |
| 151 | An OpenGL or Vulkan game › Graphics | no Graphics API row | |
| 152 | Settings › Overlay: every line on, Size › Large; start a game | two lines at a time in big digits, the next two every 3 seconds, the memory as "…G"; Normal again shows every line at once | `PC5 settings … size=large` |

## SteamGridDB, readable menus (1.9.3)

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 153 | Open PC5 with no `/data/prospero-win/api_keys.txt` | it opens as before; the file is there afterwards, explained, `STEAMGRIDDB_API_KEY=` empty | |
| 154 | Settings › System › Picture sources | Steam, SteamGridDB (**No key**, its line naming api_keys.txt), GOG, PCGamingWiki, Wikidata; no Wikipedia | |
| 155 | Put a SteamGridDB key in api_keys.txt; △ on a game › Appearance › Cover | SteamGridDB's covers among those found, after Steam's | `PC5 picture choices=…`, no key anywhere in the log |
| 156 | The same with a wrong key | the other sources' covers as before; Picture sources' SteamGridDB row says it refused the key | `PC5 SteamGridDB refused the key in api_keys.txt (HTTP 401)`, once, with no key |
| 157 | Install a game Steam has (key in place) | its cover from Steam; its background from Steam, or SteamGridDB's where Steam has none | `PC5 background game=… from=Steam` or `from=SteamGridDB` |
| 158 | Uninstall a game with Keep saves | `/data/prospero-win/saves/<game>/pc5/` has no cover.bin, background.bin or background.txt; controls.txt is there | |
| 159 | A game installed with 1.9.2: open PC5 1.9.3 | its `pc5/cover-original.jpg` (or .png) is gone, its cover as before | |
| 160 | △ on a Direct3D 11 game › Graphics › Graphics API | a window: Auto, WineD3D, WineD3D on Vulkan, each with its whole description, the one in use marked "In use"; ✕ takes the one chosen, ○ leaves it | `PC5 screen=graphics-api` |
| 161 | Walk every row of every Settings page and a game's menu pages | no description cut with "…", none under the ✕ / ○ hints | |
| 162 | Settings › System › Check now, with a newer PC5 out | its rows fit above the hints | |

## Rumble, older games' Direct3D, folder listings (1.9.4)

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 163 | Settings › In games › Vibration 100 %; a game with rumble in Xbox controller mode (a racing game, a shooter's recoil) | the controller's motors vibrate, not only the triggers | `PW_WINE64 rumble left=… right=… status=ok rc=0 mode_rc=0` |
| 164 | The same in DualSense mode, and a second player's controller | their motors vibrate | `PW_WINE64 player 2 rumble … mode_rc=0` |
| 165 | Vibration Off in PC5's Settings | no motor rumble | |
| 166 | A DirectDraw game PC5 draws through DXVK (Fallout 2 with its high-resolution patch) | its intro and title screen look right | no `Failed to get a GL context` |
| 167 | Splinter Cell: Conviction | its system check no longer lists "256 MB of video memory is required" or "Operating System not supported" ("No audio device detected" may stay) | `PC5 prefix Windows versions added` the first time |
| 168 | Heroes of Might and Magic: Olden Era: Start Game › a mode; Load Game | the mode starts; Load Game lists saves | no `can't list directory` line; Player.log has no `IOException` for `Story_maps` |
| 169 | Any DXVK game that ran on 1.9.3 | runs as before | `debug_env=WINE_D3D_CONFIG` in its profile line |

## Extra large overlay (1.9.5)

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 170 | Settings › Overlay: FPS and CPU on, Size › Extra large; start a game drawn by PC5 (Direct3D 9 through DXVK) | every line at once (no taking turns), twice Normal's size, in its corner, not cut at the screen's edge | `PC5 overlay magnified=1 rc=0` |
| 171 | The same in a Vulkan or Direct3D 12 game | the same | `pw_pc5_hud: overlay magnified=1 rc=0` |
| 172 | Each corner (Settings › Overlay › Corner) | the overlay fully on screen in each | |
| 173 | Size back to Large, then Normal | its own size again | `magnified=0 rc=0` |

## Closing a game started from its tile (1.9.6)

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 174 | Start a game from its home screen tile, play, hold the touchpad and Options for two seconds | back to the home screen with no "Game or App Error CE-108255-1" | `PW_WINE64 exit to the home screen: started from a tile app=…` and no `tile exit refused` |
| 175 | The same, quitting from the game's own menu | the same | the same |
| 176 | Start the game from its tile again, then a game from PC5's library | both start; leaving the library's game goes back to PC5 | `PW_WINE64 restart to=launcher … reason=wine-exit` |

## Updates and Direct3D 12 (1.9.7)

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 177 | With a newer PC5 on GitHub, Check when PC5 opens on: open PC5 twice within an hour | each time: the question, with no console notification | `PC5 update state=4 …`, no `PC5 notification` line |
| 178 | The question from the version before | "You have …, the version before: PC5 downloads only what changed (… MB)"; Update now downloads that size only | `small=1`, `PC5 update using PPSA11018-update.zip` |
| 179 | The question from two or more versions behind | "… more than one version behind: PC5 downloads the whole app (… MB)"; only the whole app is downloaded | `small=0`, `the whole app is downloaded`, `PC5 update using PPSA11018.zip` |
| 180 | Update from the version before | step 3 of 3 is over in a moment | `flushed=… of … folders` (a handful), `registration copies=… unchanged=…` |
| 181 | Play a game, come back to PC5 | no question again within the hour | no `PC5 update state=` line |
| 182 | An Unreal Engine 5 game PC5 had as DirectX 11 (its program in Binaries\Win64) | △ shows DirectX 12; the game starts on VKD3D-Proton | `dll_overrides=…d3d12,d3d12core,dxgi=n` |
| 183 | An Unreal Engine 5 game on Direct3D 12 that crashed at start (shared resources) | it gets past its first frames | `Can't export memory … an ordinary allocation` with `WINEDEBUG` warn+vulkan, no crash |

## Memory follows the program (1.9.8)

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 184 | A 32-bit game installed before 1.9.8, Memory never changed: △ › Graphics | Memory shows Auto | `memory_32bit=auto`; for a program without the large-address flag `2 GiB of address space` |
| 185 | A 32-bit game whose program has the large-address flag, on Auto | it gets 4 GB | no `without the large-address flag` line |
| 186 | Touhou 12.3 (th123.exe) on Auto | it starts past where it stopped with 0xe06d7363 | no `out of memory for allocation … size baa50000` |
| 187 | A Godot game installed before 1.9.8 (MegaMan X Regenesis) | △ shows OpenGL; it starts with Mesa Zink | `zink provider=ok`, `prefixes/<game>/pc5/opengl.txt` says opengl |
| 188 | Any other game after 1.9.8 | as before | `opengl.txt` says other |

## Report after updating (next)

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 189 | A crash message with a newer PC5 out: △ | "Update to PC5 x.y.z first?", Update now / Report anyway; no console notification | `PC5 report update check newer=1` (or no check line when PC5 asked in the last hour) |
| 190 | Report anyway | the QR code, as before | `PC5 report update choice=report`, `PC5 report log=` |
| 191 | Update now | PC5 updates and restarts | `PC5 report update choice=update`, `PC5 update start` |
| 192 | The newest PC5, or offline: △ | the QR code straight away | `newer=0` |

## File manager (next)

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 193 | Settings › File manager | Console storage, each USB and Extended storage drive plugged in, PC5's app, Whole console | `PC5 files open game=0 path=places` |
| 194 | A game PC5 installed: △ › Manage › Game files | its folder; ○ from there goes back to its menu, never above it | `PC5 files open game=1 path=/data/prospero-win/prefixes/…/drive_c/Games/…` |
| 195 | On a USB drive: tick two items (□), △ › Copy; on Console storage, △ › Paste | a bar while it copies; both there, same sizes | `PC5 files copy count=2`, `PC5 files done copy state=1` |
| 196 | Paste again there | asks: Skip / Keep both / Replace; Keep both makes "name (2)" | `conflict=1` |
| 197 | A big file (a few GB): Paste, then ○ part way | "Stopped"; no file of that name, no `.pc5part` left | `PC5 files stop`, `state=3` |
| 198 | Cut a folder on Console storage, Paste in another folder there | moved at once | `PC5 files done move state=1` |
| 199 | Cut a file on a USB drive, Paste on Console storage | copied, then gone from the USB drive | `PC5 files done move state=1` |
| 200 | Rename a file; New folder; a name with `:` | renamed; made; "That name can't be used" | `PC5 files renamed`, `PC5 files new folder` |
| 201 | Delete a folder | asks with its files, folders and size; Cancel first; Delete deletes it | `PC5 files done delete state=1` |
| 202 | Whole console, or PC5's app: △ | only Copy and Tick all | — |
| 203 | Console storage: the prospero-win folder: △ | no Cut, Rename or Delete for it | — |
| 204 | Delete a mod from a game's folder, back to the library | the game still starts | `PC5 files close changed=1`, `PC5 library games=` |

## Play from USB (next)

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 205 | Install games from USB › a game › △ Play from USB | done in seconds, nothing copied; the library shows `USB ·` before its details | `PC5 install id=… usb=1` |
| 206 | Start it | it starts and plays as a copied one would | `PC5 play from usb dir=/mnt/usb…`; no `can't open` or `not found` for its files |
| 207 | Save in the game, quit, start again | the save is there | |
| 208 | A game that saves into its own folder | it saves (or the log shows the write refused on the drive) | |
| 209 | Unplug the drive, start it | "Plug in the USB drive with …", no start | `PC5 problem play …: Plug in the USB drive` |
| 210 | Plug the drive into another port, start it | it starts | `dir=/mnt/usb<other>` |
| 211 | Uninstall it (Keep saves, then Delete all) | the console's part gone; the game's folder on the drive unchanged | |

## Tiles that are apps, and fixes from reports (next)

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 212 | △ › Appearance › Home screen tile on a game | the tile on the home screen once PC5 closes; it starts the game straight away | `PC5 home tile app id=… made=0` |
| 213 | Change the game's background, then open PC5 again | "Updating the home screen tile" for a moment; the tile's background follows | `PC5 tile art tile=… status=0` |
| 214 | Update PC5, open it | each tile gets the new program | `PC5 tile refreshed … program=1` |
| 215 | Gears of War: E-Day (or another Unreal Engine 5 game PC5 had as DirectX 11) | △ › Graphics shows DirectX 12; it starts on VKD3D-Proton | `PC5 play id=… api=DirectX 12` |
| 216 | A 32-bit game: △ › Graphics › Video memory | Auto by default; Full and back | `video_memory=auto` / `full`; the profile's `WINE_D3D_CONFIG=…VideoMemorySize=2048` on Auto |
| 217 | Splinter Cell: Conviction on Auto | its system check no longer says 256 MB is needed | |
| 218 | `env.txt` with `MEMORIES_NO_MONITOR=1` in Yu-Gi-Oh! Forbidden Memories Recompiled's `pc5` folder | it starts without its crash monitor | `PC5 env.txt set=1 MEMORIES_NO_MONITOR` |
| 219 | A game that stops with an uncaught C++ exception (Call of Juarez Gunslinger) | its log names it | `wine: crash report: C++ exception …` (and `its message:` for a std::exception) |
| 220 | Far Cry | its log shows the code at the fault | `wine: crash report: flags=… code at it: …` |
| 221 | Call of Juarez Gunslinger (no `AppData\Local\Techland` in its prefix) | it gets past its intro | `made …\Techland\COJGunslinger, which … is in` |
| 222 | Far Cry (Steam 1.4) | it no longer crashes in CrySystem.dll as it starts | `wine-ps5: the nested-task flag a program set made a return to it fault at …: cleared` |
| 223 | Put a game's folder in `PPSA11018/INSTALL` on the drive, then open PC5 | PC5 asks to install it; Install moves it into the library and INSTALL is empty after | `PC5 install folder … games=1` |
| 224 | Later on that question, then open PC5 again | it asks again; the folder is untouched | |
| 225 | INSTALL on a different drive from PC5's library | it is copied instead of moved, and the copy is left in INSTALL | |
| 226 | Cancel while a game from INSTALL is installing | the game is back in INSTALL | |
| 227 | Update PC5 with a game in INSTALL | INSTALL and its game survive the update | |
| 228 | A USB mouse's wheel in a game (a Ren'Py visual novel: up rolls back) | the game scrolls, the right way round | |
| 229 | Keyboard & mouse: △ › Button mapping › L1 = Wheel up, R1 = Wheel down | each press turns the wheel one notch | `PC5 controls … ` and the profile's `l1 = mouse_wheel_up` |
| 230 | Slow pointer button = L2, Slower by 50 %, then hold L2 while moving the pointer | the pointer moves at half speed while L2 is held, L2 sends nothing else | `PC5 controls … slow=L2/50` |
| 231 | Install games from USB with PC5 and other homebrew or game dumps on the drive | the list shows at once, without them | `PC5 usb folders=…` |
| 232 | A game in a USB 2.0 port (front USB-A on the original PS5) › △ Play from USB | refused: too slow, plug it into a port on the back; Install still works | `PC5 problem install …: The drive reads at …` |
| 233 | The same game in a back port › △ Play from USB | it plays | `PC5 install id=… usb=1` |
| 234 | Settings › Network › FTP server On | the row shows ftp://<console's address>:2125 | `PC5 ftp on address=…:2125 root=…/INSTALL` |
| 235 | FileZilla from a PC to that address, drag a game's folder in | it lands in INSTALL; a few seconds after it finishes, PC5 asks to install it | `PC5 ftp received …`, `PC5 ftp uploads=… install folder games=1` |
| 236 | Leave PC5 during a transfer, open it again, resume in FileZilla | the transfer resumes and finishes | |
| 237 | Splinter Cell: Conviction's system check | it finds the sound device (and 2 GB of video memory) | `dxdiag` (with `+dxdiag`): `szHardwareID` asked for and given |
| 238 | Heroes of Might and Magic: Olden Era › Start Game › a mode | its maps load (Story_maps listed), no "invalid handle" | `wine-ps5: L"Story_maps" looked up in directory … by its name, not its descriptor: status 0` |
| 239 | Settings › Network › Username and Password set, then FileZilla with them, and with a wrong password | the right ones log in; a wrong one is refused ("530 Wrong username or password"), three wrong ones disconnect | `PC5 ftp login refused (wrong user name or password)`, without what was typed |
| 240 | A Godot 4 game on OpenGL (MegaMan X Regenesis) | it opens its window, no "Failed to create an OpenGL window" | |
| 241 | LEGO The Lord of the Rings, and other games that crashed reading FFFFFFFF | they get past it | `wine-ps5: sgdt at … emulated (the console refuses it in programs, UMIP …)` |
| 242 | A game's loading screens (one that loaded slowly before, a 2D game with many small files) | they load faster than in 2.0.2 | |
| 243 | A game playing on the controller: turn the controller off, then on again | the game sees it again (an Unreal Engine 4 game too) | |
| 244 | A game that crashes (one that froze on its crash before, Call of Juarez Gunslinger) | it closes and PC5 shows what went wrong, no freeze | |
| 245 | A Source engine game | it starts, no hang at the start | |
| 246 | Settings › Network › Web page On, open the address it shows on a phone | the page opens: PC5's version, free space, the games and the logs | `PC5 web on address=…:8125 install=…/INSTALL` |
| 247 | Settings › Network › Username and Password set, open the page again | the browser asks for them; wrong ones are refused, the right ones open it | `PC5 web login refused (wrong user name)` or `(wrong password)` for a wrong one, without what was typed |
| 248 | On a PC's browser: Send a game › Choose a folder, a game's installed folder | each file is sent with the bar moving; a few seconds after the last, PC5 asks to install it | `PC5 web received …`, `PC5 uploads ftp=… web=… install folder games=1` |
| 249 | A game's Launch options on the page: type `-windowed`, Save, start the game | the game starts with it; the file is beside its program | `PC5 web wrote launch.txt for …`, the profile's arguments end with `-windowed` |
| 250 | A game's Newest log, and a log under Logs | both download as zips that open | `PC5 web sent …zip` |
| 251 | Leave PC5 while the page sends a game | the page says where it stopped; no `.pc5part` file is left in INSTALL | `PC5 web received … cut-short` |
| 252 | A game with `_CommonRedist/PhysX/…/PhysX…SystemSoftware.msi` (Prison Break), started the first time | "Installing PhysX for it, once", then the game starts and finds PhysX | `PC5 redist installed _CommonRedist/PhysX/… files=…`, `PC5 redist <id> installed=1` |
| 253 | Start it again | no busy line: installed once | no `PC5 redist installed` line |
| 254 | A game with Valve's `steam_api64.dll` (no SteamStub), started | it starts as without Steam's client; `steam_api64.dll.pc5-valve` and `steam_settings/` beside the DLL | `PC5 steam emulator on changed=1` |
| 255 | △ › Manage › Steam emulator Off, start it | Valve's DLL back (and the game quits for want of Steam, as before) | `PC5 steam emulator off changed=1` |
| 256 | A game whose program has SteamStub (a `.bind` section) | "… needs Steam", not started | `PC5 problem play …: SteamStub (.bind) in …` |

## 2.0.3-test2: smaller games, smaller PC5, no wait at start

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 257 | Open PC5 with the console online | the library at once, then "PC5 … is available" over it if there is a newer one | `PC5 update checking in the background`, then `PC5 update state=…` |
| 258 | Open PC5 with the console offline | the library at once, no wait | `PC5 update state=1` |
| 259 | Install a game (from USB or the INSTALL folder) | it installs sooner; its `drive_c/windows/system32` holds a few dozen files, not over a thousand | `PC5 installed id=…` |
| 260 | Start that game (one on Direct3D 9, one on Direct3D 11, a 32-bit one) | it starts and plays as before | no `err:module:import_dll Library … not found` |
| 261 | A .NET game installed with this build | it starts | no `mscoree` errors |
| 262 | A game installed before this build | it starts as before | |
| 263 | A game installed with this build that ships its own `d3dx9_43.dll` or `xinput1_3.dll` | its own one is used | `Loaded L"C:\\Games\\…\\d3dx9_43.dll" … native` |

## 2.0.3-test3: Wine's DLLs listed, and copied before a game changes one

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 264 | File manager (or a game's own file dialog) on a game installed with this build: `drive_c/windows/system32` from the game's side, a program that lists it (`dir C:\windows\system32\d3dx9_*.dll` in a game's console) | Wine's DLLs are listed | |
| 265 | A game (or its setup) that writes one of Windows' DLLs into system32 | it can; another game still uses Wine's own | `wine-ps5: …system32/….dll copied into the game's Windows before it changes it` |
| 266 | Settings › System › Check now while PC5 has just opened | one answer, the newest PC5 named right | `PC5 update state=…` |

## 2.0.3-test4: open files, and .NET beside a native game

| # | Do | Expect | Expect in the log |
| --- | --- | --- | --- |
| 267 | Start any game | it starts as before | `PW_WINE64 open_files limit=… was=… most=…` (limit as high as most) |
| 268 | A game that said "Too many open files" (Postal 2's New game, Pinball FX) | it gets further | no `Too many open files` |
| 269 | A native game with a .NET DLL beside its program (Gears of War E-Day's SpeechSynthWrapper.dll), on a console where no .NET game has started yet | "Copying the .NET runtime" before it starts; no `Wine Mono is not installed` | `PC5 dotnet runtime copy …` |
| 270 | Plug in a USB drive and open PC5 | the drive gets `PC5/INSTALL` | `PC5 install folders … usb_drives=1` |
| 271 | Put a game in the drive's `PC5/INSTALL`, open PC5 (and again: plug the drive in with the library showing) | PC5 asks to install it | `PC5 usb drive plugged in … games=1` |
| 272 | Install it, choose **USB drive** | moved at once into `PC5/<game>` on the drive; it starts and plays | `PC5 install where=/mnt/usb…` |
| 273 | Install a game from elsewhere on the drive, choose **USB drive** | copied and checked into `PC5/<game>`; the folder it came from stays | |
| 274 | Install a game from the drive's `PC5/INSTALL`, choose **Console** | copied to the console, then gone from `PC5/INSTALL` | |
| 275 | Uninstall a game installed on the drive | its `PC5/<game>` folder deleted from the drive | |
| 276 | A game set to Play from USB with 2.0.2 | still starts from its drive | |
| 277 | Review screen | no △ Play from USB | |
| 278 | Splinter Cell Conviction (a game that reads its adapter's address) | gets past the intro, no freeze after 13 seconds | `wine: no nsiproxy … the loopback and an unplugged adapter`; no `EXCEPTION_ACCESS_VIOLATION` at the intro |
| 279 | A game that said "Too many open files" (Postal 2's New game, Pinball FX, an Unreal Engine game with many archives) | it loads on | no `Too many open files`; no `STATUS_TOO_MANY_OPENED_FILES` |
| 280 | Far Cry (starts its shader compiler, `fxc.exe`) | sharp textures, fog and lighting | `wine: L"fxc.exe" run in this process … (first: exit code 0)`; the game's `log.txt` has no `CreateProcess failed` |
| 281 | A game with PhysX 2.8.1 copied in by hand (`Engine/v2.8.1`, `Common`) | it starts; no "Error initializing PhysX" | `PC5 physx registered … PhysX_A32_Engines 2.8.1 … engine folders in PATH` |
| 282 | Start a Direct3D 12 game twice | | the second start's log has `PC5 vkd3d cache in=… cache=<bytes> write=…`; `none` both times means VKD3D-Proton's cache isn't kept |
| 283 | An Unreal Engine 5 game that ran at 0-1 fps (Gears of War: E-Day) | it starts in minutes, not 25, and its shader compile moves | `alive` lines' `cpu_ms` grows by several seconds a second |
| 284 | Settings › Overlay › GPU usage on, a Vulkan game (DXVK) | a GPU line under CPU, 0-100%, higher in busy scenes; with all seven lines the box fits | `PC5 overlay … cpu_from=console` (or `game` when the console doesn't give its counts); `pw_pc5_hud: second fps=… gpu=… cpu=… busiest_cpu=…` each second |
| 285 | Play where the frame rate dips, overlay on | | in the dips' `pw_pc5_hud: second` lines: `gpu` near 100 means the GPU is the limit; `busiest_cpu` near 100 with `gpu` low means one of the game's threads is |
| 286 | A game's △ › Manage › Report a problem | a message naming its newest log; △ shows a QR code; the phone opens GitHub's form with What goes wrong, the log's name and Settings filled in | `PC5 report log=… link=… qr=…` |
| 287 | Settings › Network › Web page on, then △ | a QR code of `http://<address>:8125`; the phone opens the page | `PC5 web page qr=…` |
| 288 | The web page: a game's Report a problem, Extra logging, Find a game | the log downloads and GitHub's form opens filled in; winedebug.txt saved and emptied | `PC5 web wrote winedebug.txt for …` |
| 289 | An older game that runs its own shader compiler (`fxc.exe`) and assembles the listing | effects and textures as on a PC | the game's own log has no `Shader script error` |
| 290 | A game installed on a USB drive with many files open | it loads as from the console | no `wine-ps5: parked … can't be opened again`; `… opened again with another number` lines are fine |
| 291 | Grand Theft Auto IV: The Complete Edition installed, no launch.txt, ✕ | GTAIV.exe starts full screen at the game's Resolution; the graphics menu offers every setting; about 55 fps in the city at 1080p | the profile's `arguments = -availablevidmem 1536 … -width 1920 -height 1080`; `PC5 DXVK options for this game: d3d9.weakRenderTargetFlushHint = True` |
| 292 | The same with a launch.txt | the game starts with launch.txt's options only | the profile's `arguments` is launch.txt's line |
| 293 | Leave a Vulkan game (DXVK) both ways: back to PC5, and from a home screen tile | PC5 or the home screen, never stuck at "Closing" | `PW_WINE64 display quiesce reason=… status=0` |
| 294 | An OpenGL game (Zink) played for 20 minutes | no slowdown to a few fps, no crash | the `PW_WINE64 memory` lines' `flexible_free` stays well above 0; `heap_dmem` grows instead; `wine-ps5: heap in direct memory` at start |
| 295 | A game that makes thousands of threads or fibers (Assetto Corsa EVO), and two games known to run | they start; the others as before | `PW_WINE64 memory` `dmem` far lower than before for the first |
| 296 | An emulator that recompiles code (DuckStation), and a Unity game (Darkwood) | the emulated game runs past its first load; the Unity game at its usual speed | no endless `fault` lines; no `stack overflow … unrecoverable` |
| 297 | A game that draws with Vulkan or OpenGL on the desktop window (Syndicate) | it starts instead of a black screen with one core busy | |
| 298 | A Direct3D 9 game with `DXVK_TEXTURE_DUMP=dump` in env.txt, then `DXVK_TEXTURE_PACK=pack` with an edited PNG named as a dumped texture | .tga files appear in `dump`; the edited picture shows in the game | `D3D9: Texture pack pack: N images` (DXVK's own log, when DXVK_LOG_LEVEL=info) |
| 299 | Settings › In games › 120 Hz output on, a 120 Hz TV with the PS5's own 120 Hz output on, a game that runs well (Half-Life 2) with the overlay's FPS | more than 60 fps; Windows' display settings in the game offer 120 Hz | `PW_WINE64 120hz wanted=1 output=supported`, `wsi/videoout: presenting at 119.88 Hz` |
| 300 | The same with a TV at 60 Hz only, then with 120 Hz output off | 60 fps, as before | `output=not-supported` or `wanted=0`; no `119.88` line |
| 301 | 120 Hz on, Frame generation 60 → 120 fps on a game that holds 60 | smooth, the overlay near 60 from the game | `pw_framegen: display at 119.88 Hz: 59.89 fps shown at 119.78` |
| 302 | 120 Hz on, Frame generation 40 → 120 fps on a game that holds 40 | smooth, about 40 from the game | `pw_mihawkgen: factor 3`, `pw_mihawkgen: 40 frames/s from the program, 120 pictures/s presented` |
| 303 | A game set to 40 → 120 fps, then 120 Hz output off | the menu shows 30 → 60 fps (left and right: Off, 30 → 60); the game at 30 → 60 | `PC5 game … frame_generation=2 … high_refresh=0`, `pw_framegen: on`, no `pw_mihawkgen:` lines |
| 304 | Leave a game at 120 Hz to PC5 and from a home screen tile, then start another with 120 Hz off | PC5's screens look as always; the next game at 60 Hz | no stuck "Closing" screen |

## 2.1.2: file editing and Home

| # | Do | Expect | Log |
|---|---|---|---|
| 305 | File manager › a game's folder › ✕ on an .ini | it opens as lines; ✕ on a line opens the keyboard with the line in it | `PC5 files edit … lines=… encoding=…` |
| 306 | Change a line, △ › Add a line below, Back › Save | the file has both; the game reads them at its next start | `PC5 files edit saved …` |
| 307 | ✕ on a file in a read-only place (Whole console) | View: lines shown, ✕ and △ do nothing | `read_only=1` |
| 308 | ✕ on an .exe | its actions, as before (it isn't text) | `PC5 files can't edit …` |
| 309 | Web page › a game › Files › Windows › user.reg, with no game running | the registry as text; Save keeps it UTF-8/UTF-16 as it was | `PC5 web edited windows/user.reg …` |
| 310 | Home with 5 games: right to the last one | the last three covers stay in view and the choice moves along them | |
| 311 | Pro Evolution Soccer 6 copied in (no installer run), and its settings.exe | no "The game is not properly installed": settings opens and the game starts | `PC5 prefix installer keys added` the first time only |
| 312 | Pro Evolution Soccer 6 installed on a USB drive (or extended storage), started from there | the same: no "not properly installed" | `PC5 prefix installer keys added` |
| 313 | A French (AZERTY) USB keyboard, console in French: AltGr+0 in a game's text field (World of Tanks' login) | types @ | `PC5 keyboard layout=fr` |
| 314 | In a game, a two-finger click on the touchpad | the console's keyboard opens; what's typed goes to the game | `PW_WINE64 hid preload libSceImeDialog id=0x96 status=0`, no `PC5 keyboard refused` |
| 315 | Marvel's Spider-Man Remastered on Graphics API Auto | it starts with Direct3D 12 (no "DirectX 12 support not detected") | `dll_overrides=d3d8,d3d9,d3d10core,d3d11,d3d12,d3d12core,dxgi=n;amd_ags_x64=b`, no "graphics driver" message |
| 316 | Gears Tactics (`GearGame\Binaries\Steam`) on Graphics API Auto, X on its title screen | it goes on to the menu, no crash | `dll_overrides=d3d8,d3d9,d3d10core,d3d11,d3d12,d3d12core,dxgi=n`, no `wined3d.dll` loaded |
| 317 | The Last of Us Part II | its log no longer says `Driver Supported: NO` | `amd_ags_x64.dll` loaded as builtin |
| 318 | Blade & Sword (The Legend of Enveloped Demons, DirectDraw), past its opening movie | the game's picture, as on 2.0.8, and it plays on | `wsi/videoout: a smaller window's 634x448 swapchain leaves the display with a 640x480 one`, no `takes the display from a 640x480` |
| 319 | Chronicles of the Wolf: R1 menu; Aggelos 2: Start, then the item menu and back | the menu shows, not black, and the game comes back after it | `wsi/videoout: a newer window's … swapchain takes the display from a … one`, both sizes the same |
| 320 | Ruined King: A League of Legends Story (Unity), a cutscene | the cutscene's picture, not black with sound | `D3D11: A video device shares a Direct3D 11 device's Vulkan device`, `LocalShare: … textures shared within the process`, no `Failed to create shared resource` |
| 321 | After 320: row 48's game (Samurai Warriors 4 DX's movies, Direct3D 9 to 11) | its movies still play | `D3D9: Sharing the Direct3D 11 device's Vulkan device` |
| 322 | Marvel's Spider-Man Remastered installed before 2.1.4 (PC5 had it as DirectX 11), Graphics API Auto | it starts with Direct3D 12, not "D3D12 not supported" in its log | `dll_overrides=d3d8,d3d9,d3d10core,d3d11,d3d12,d3d12core,dxgi=n;amd_ags_x64=b`, `vkd3d-proton` lines |
| 323 | Marvel's Spider-Man Remastered with Controller DualSense and no USB keyboard: its launch window (Play, Settings, Quit) | the D-pad moves between them and ✕ picks Play; in the game the D-pad and ✕ do only what the controller does | (Wine patch 0979) |
| 324 | Marvel's Spider-Man Remastered past Play | its picture after the black of its first frames, not a black screen for good | no `radv/ps5: a submission holds more words between two splits`, no `Failed to submit queue(s), vr -4` |
| 325 | Sacred 2 Remastered past its splash, a cutscene (#441) | the videos play, not black (Esc no longer needed to see the game) | no `err:dmo:color_convert_init ret -11` |
| 326 | A game whose intro videos played before (any Media Foundation video) | they still play, as smoothly | no `color_convert_init` or `video_processor` errors |
| 327 | Mini Ninjas (#533), a game made for OpenAL that doesn't bring OpenAL32.dll | it starts, with sound | `Loaded L"C:\\windows\\syswow64\\openal32.dll" … native`, no `not in syswow64: openal32.dll` |
| 328 | A game installed before this version that uses OpenAL | it gets openal32.dll on its next start and plays sound | `PC5 prefix system files added` once |
| 329 | Sacred 2 Remastered, a cutscene played to its end (#441) | it doesn't crash during the video | no crash in `MFPlat.DLL` |
| 330 | The on-screen keyboard in a game (two-finger touchpad click), a word of several letters (#589) | every letter reaches the game, in order | `PC5 keyboard typed N characters` with N the word's length |
| 331 | Shadow Gambit: The Cursed Crew (Unity), a level loaded with its first settings (#482) | Player.log names the processor (not "Processor: Unknown"), no `SystemAnalyzer.getSysInfo` exception | `PC5 prefix processor keys added` |
| 332 | Cooking Simulator, a copy with ColdClientLoader.ini (#512) | it starts, no "SteamAPI_Init failed" | about.txt: `PC5's Steam emulator, Valve's kept beside it` |
| 333 | Settings › In games › Programs a game starts On, a game built on a web browser (Fear & Hunger, NW.js) or one that runs a setup (#534) | its helper programs start | no `no hand-over socket (Operation not supported)`; `PC5 programs: hand-over sockets in ...` when /data refused one |
| 334 | Resident Evil 2 (2019), past the gas station to the title movie (#454) | the movie plays, no crash | its WMV movie's media types have a frame rate (`MF_MT_FRAME_RATE` not 1) |
| 335 | A Steam copy with ColdClientLoader's folder and SmartSteamEmu.ini in it (Dying Light: The Beast, #597) | it starts, no "Steam client application is required" | about.txt: `PC5's Steam emulator, Valve's kept beside it` for that folder's library |
| 336 | Summer Memories (NW.js), or OMORI, from start to its title (#610) | it reaches the title, no "Check failed: SetSystemPagesAccess" | no `syscall fault 0xc0000005` in the log |
| 337 | An Unreal Engine game with a mouse-driven menu (Chained Together), its main menu with the touchpad pointer | the buttons light up under the pointer and a click opens them | the game's log doesn't say no mouse is attached |
| 338 | A Direct3D 9 game that builds shaders from .fx effect files (BIT.TRIP RUNNER) | it gets past its loading screen, no "failed to compile vertex shader" | no `ID3DXEffectCompiler` stub message in the log |
| 339 | A 32-bit game that writes numbers with old instructions (Fallout 1 or 2, Watcom-built) | it starts, no illegal-instruction stop | no `illegal instruction` for AAM/AAD/DAA in the log |
| 340 | A 32-bit game with a movie player that rewrites its own code (an old FMV game), a movie played through | the movie plays smoothly, the game stays responsive after it | the translator's cache report shows `retired_flushes` above 0 if it hit the limit |
| 341 | Any 32-bit game, start to menu and back (regression check for 337-340) | nothing changed from 2.3.8 | no new errors in the log |
| 342 | Resident Evil 2 (non-RT), without DisableGstByteStreamHandler in user.reg: the RE logo and the first film (#454) | the films play, the game doesn't close at the logo | `MF_MT_FRAME_RATE` of the WMV stream isn't 1 (0/1) in a log with `+mfplat` |
| 343 | Install a fresh NW.js game that has no launch.txt (an RPG Maker MV/MZ game with nw.dll), then start it (#534) | it reaches its title instead of hanging on the launch screen | `about.txt` Launch options shows `--single-process ...`; recipe.txt says "Web game (NW.js)" |
| 344 | Catherine Classic, its main menu and a new game (#628): films played through the EVR (WMV, a color converter before the EVR) | the menu's background film plays, a new game's opening film plays with sound | with `+mfplat,+dmo` extra logging: the converter's `transform_ProcessOutput` followed by the video stream's `media_stream_RequestSample`, no endless `session_sa_ready_callback_Invoke Failed to node` |
| 345 | Mini Ninjas from start to its menu (#533) | the log names the effect compiler's errors | each error of a failed `CompileEffect` on a line of its own after `Failed to compile the effect` |
| 346 | An Unreal Development Kit game (UDK.exe, Binaries/InstallInfo.xml: Them & Us #664) | it starts without UnSetup.exe's EULA, no "Failed to launch UnSetup.exe" | `PC5 udk eula accepted UDK-<GUID>` the first time, not again |
| 347 | Install a fresh Electron game (resources/app.asar beside its program: Noreya #693), then start it | it reaches its first screen instead of "GPU process isn't usable" or a page "launch-failed" | about.txt Launch options shows `--single-process ...`; recipe.txt says `Web game (Electron)` |
| 348 | A 32-bit game built with Watcom on the translator (Need for Speed III with the Modern Patch) | it gets past its renderer's load instead of stopping about a second in | no illegal instruction at the game's code (`push word [...]`, 66 FF /6) |
| 349 | A 32-bit game that loads a lot (Wanted: Weapons of Fate, unpatched) | it reaches its menu | `wine-ps5: 32-bit address space 4 GiB, N MiB of it reserved above 2 GiB` with N near 2000; no `out of memory for allocation` (if one comes, the `32-bit out of address space` lines after it say what fills the space) |
| 350 | Any 32-bit game, start to menu and back (regression check for 349) | nothing changed from 2.4.0 | the reservation line once; no new errors |
| 351 | A game whose memory runs out on purpose or by accident (Counter-Strike 2's UI, a game with many high-resolution textures) | no "Check failed: 1455L == error." | `wine-ps5: direct memory ... refused` lines name the step and the pool's largest free block |
| 352 | Modded Minecraft with Distant Horizons, load a world; Project Zomboid, load a world; ETS2 with many mods | each loads without "Too many open files" | no `wineserver: EMFILE`; if one comes, its line counts what holds the files (write=, live=, busy=) |
| 353 | Any game that saves, save and load (regression check for 352: files written to are put away and opened again) | saves and loads as before | no `wine-ps5: parked ... can't be opened again` or `is no longer that file` |
| 354 | A game with its own copy of Steam's networking library, start an online session | it gets past its connection setup | no "Unable to set default socket options, error 10022", "No control data returned even though we asked for TOS?" or "GetAdaptersAddresses failed" |
| 355 | A launcher with a dialog over its window: point at the dialog's OK near the bottom edge and press ✕; close the dialog | the arrow is on OK and the click presses it; the window under the dialog shows again where the dialog was, no black parts | |
| 356 | A game showing a smaller display mode and a 2D game drawn with GDI (Sacred Underworld, Heroes of Might and Magic IV in 2D) (regression check for 355) | the picture and the pointer's reach as in 2.4.0 | |
| 357 | Heroes of Might and Magic IV with Graphics mode › 2D only (1024x768): its menu and a battle | the whole picture in the middle of the TV, nothing cut off on the left, no black on the right; the pointer reaches every edge | |
| 358 | Mini Ninjas from start to where its gameplay begins | as before (its effects still fail) | `Saved the failed effect to ...failed-effects\\effect-N.log` up to eight times; the game's log zip has `game/users/.../AppData/Local/PC5/failed-effects/effect-N.log`, each with its errors and the numbered effect |
| 359 | Mini Ninjas (a clean copy, its `_CommonRedist/DirectX` folder beside it) with `WINE_PS5_READ_AHEAD=0` in its `env.txt`: from start through Level 1 | it starts, Level 1 loads and plays with no crash | `PC5 DirectX cabinets extracted N` on its first start only, `PC5 prefix DirectX files added N`; the game's prefix has `pc5/dx9.txt` |
| 360 | A DirectX 9 game that ran before 2.4.3 and has its own DirectX redist folder (regression check for 359) | plays as in 2.4.2 | |
| 361 | A game playing a Media Foundation video with 48 kHz sound (an Unreal game's tutorial videos) | the video plays with its sound instead of staying black | no `Timestamp is not set for the sample`; with `+dmo`, `resampler_process_input` gives a time, not `(none)` |
| 362 | A Unity game using Unity's own input (Input Manager), Controller: Xbox controller | the controller works in its menus | `PW_WINE64 raw input controller for a Unity game` |
| 363 | A non-Unity game and an SDL game, Controller: Xbox controller (regression check for 362) | the controller works as in 2.4.3 | no `raw input controller` line |
| 364 | A game playing its films through DirectShow into part of a DirectDraw texture | the film fills the frame the game draws, not enlarged | with `+quartz`, `Decoding at (0,0)-(640,480) of a 1024x512 surface` |
| 365 | △ › Graphics › Frame rate cap 30 on a demanding Direct3D game, at 60 Hz | it runs at a steady 30 fps; Off: as before | `PC5 game ... fps_cap=30` |
| 366 | Frame rate cap 40 with 120 Hz output on (a 120 Hz TV) | a steady 40 fps; with Frame generation on, no cap (`fps_cap=0`) | |
| 367 | Uninstall a game with Keep saves, then install it again with Put them back | its saves, progress and options are back; the kept folder in `saves/` has no `drive_c/windows`, `pc5-cache` or `system.reg` | |
| 368 | A bgfx game set up to draw with OpenGL (its program has bgfx's `glcontext_wgl`), installed before 2.4.4 | it starts with OpenGL (Mesa Zink) instead of stopping at `ChoosePixelFormat failed` | `zink provider=ok`; `prefixes/<game>/pc5/opengl.txt` says opengl |
| 369 | GIGASWORD, Controller: Xbox controller, the controller on when it starts | it opens past its first window instead of closing at once | no page fault at `GigaSword.exe+0x3c1d`; with `+ps5drv`, no `controller connected or disconnected` line at the start |
| 370 | An Unreal Engine 4 game: turn the controller off mid-game, then on again (regression check for 369) | the game finds the controller again, as in 2.4.4 | with `+ps5drv`, `controller connected or disconnected (N): WM_DEVICECHANGE` at the off and the on |
| 371 | Well Dweller on a console in another language (Brazilian Portuguese), PC5's Settings › Language: English | it gets past its save code instead of stopping with GameMaker's error box | `PW_WINE64 pc5 locale=en_US.UTF-8`; the game's report says "The language it was given: en_US.UTF-8" |
| 372 | Any game with PC5's Language on System default (regression check for 371) | the game is in the console's language, as before | `PW_WINE64 pc5 locale=` is the console's (pt_BR.UTF-8 on a Brazilian Portuguese console) |
| 373 | Saints Row 2 (`SR2_pc.exe`, Juiced Patch applied): create a character, then skip the next cutscene quickly | no freeze; the cutscene's voices play | no `Integer division by zero` in `xactengine3_2.dll` (Juiced's CrashDumps log), no `RtlpWaitForCriticalSection ... wait timed out` |
| 374 | Another XACT game (Juiced 2, Dead Space, Saints Row: The Third): menus and in-game sound (regression check for 373) | sound plays as in 2.4.5 | nothing new from `xaudio2`/`xact` in the log |
| 375 | Alien Breed: Impact with NVIDIA's `PhysX-9.13.0604-SystemSoftware.msi` in its folder (`Redist/` or `_CommonRedist/PhysX/`), even one that failed with 2.4.5 | it starts past PhysX instead of closing at once | `PC5 redist installed Redist/PhysX-9.13.0604-SystemSoftware.msi (NVIDIA PhysX) files=34 kept=0 skipped=0 registry=29`; the game loads `PhysX\Engine\v2.8.1\PhysXCore.dll` |
| 376 | A game with the Legacy PhysX installer (Clive Barker's Jericho), and one whose redistributable is damaged (regression check for 375) | the Legacy one installs as in 2.4.5; the damaged one is tried once and not at every start | `PC5 redist installed ...Legacy.msi`; `pc5/redist.txt` lists the damaged one as `failed-2.4.6` |
| 377 | Rec Rewind (Unreal Engine 5): start it and wait at its loading screen | it gets past the loading screen and its videos play | no `Assertion failed: Length >= static_cast<DWORD>(Pitch * DecodedHeight * 3 / 2)` in `REC_REWIND/Saved/Logs/REC_REWIND.log`, no `ElectraPlayer::Video decoder crashed` |
| 378 | A Unity game's cutscenes (Ruined King) and a Media Foundation movie in another game (regression check for 377) | the films play as in 2.4.5 | nothing new from `mfplat` in the log |
| 379 | The Thaumaturge and Burning Sword: Death Sun with `-dx11` in Launch options: the tutorial videos and the new game's cinematic | they play instead of green boxes or a green screen | `PC5 DXVK options for what this game has in it: d3d11.shareDevice = True`; `D3D11: A device shares a Direct3D 11 device's Vulkan device`; no `OpenSharedResourceGeneric: Handle not found` |
| 380 | A Direct3D 11 game that isn't Unreal (Ruined King's cutscenes), and an Unreal game without videos (regression check for 379) | as in 2.4.5 | no `PC5 DXVK options for what this game has in it` line; Ruined King still logs `D3D11: A video device shares ...` |
| 381 | An Unreal game built with its modules apart (a `*WmfMedia*.dll` in `Engine/Plugins/Media/WmfMedia/Binaries/Win64`), with `-dx11`, playing a video | the video plays instead of green | `PC5 DXVK options for what this game has in it: d3d11.shareDevice = True`; `prefixes/<game>/pc5/media-player.txt` ends in ` 1` |
| 382 | The Thaumaturge with `-dx11` and `DXVK_CONFIG=dxgi.maxDeviceMemory = 4096` in its env.txt (so sharing is off): a tutorial video, then the game's report | the video is green; the report's "What the log shows" names it | about.txt: `Pictures one of its Direct3D 11 devices shared couldn't be opened by another (N times): its videos may show green; its devices don't share one Vulkan device (d3d11.shareDevice).` Remove the env.txt line after |
| 383 | WRC Powerslide, installed with 2.4.5: open its △ › Graphics, then start it with Graphics mode Alternative and go past its launcher | the game's settings say DirectX 9 and Graphics mode offers Auto, Alternative and Compatibility; note whether Alternative shows the game (Auto's black screen is #703's) | `prefixes/wrc-powerslide/pc5/info.txt` has DirectX 9's API; the profile says `graphics = dxvk`; with Alternative, `dll_overrides=d3d8,d3d9,d3d10core,d3d11,dxgi,d3d12,d3d12core,amd_ags_x64=b` and `WINE_D3D_CONFIG=renderer=vulkan` |
| 384 | A 2D game that draws with Windows itself, and an FNA game (Bastion) (regression check for 383) | Graphics mode offers what it did in 2.4.5 (Auto and Windows only; FNA's OpenGL choices) | their `info.txt` API unchanged |
| 385 | Noreya with Launch options `--single-process --in-process-gpu --no-sandbox --disable-gpu-sandbox` | it gets past its start instead of "A JavaScript error occurred in the main process ... open EBADF" | no `open EBADF`; the game's own output in the log as `STDOUT` lines |
| 386 | A Unity game (Silica) and a .NET console game (Streets of Rage 4) (regression check for 385) | they start and play as in 2.4.5 | their output still in the log as `STDOUT` lines (the report's "The game said") |
| 387 | Icewind Dale II (#746's copy) | it gets past "An Assertion failed in ChDimm.cpp ... Unable to Open BIF:data\2DA.bif" | `PC5 Infinity Engine [Alias] in icewind2.ini: HD0:=C:\Games\Icewind Dale II\, ...`; if it was changed, `PC5 Infinity Engine [Alias] paths put on the game's folder` and `icewind2.ini.pc5-old` beside it |
| 388 | Baldur's Gate II (GOG) (regression check for 387) | it plays as in 2.4.5 | `PC5 Infinity Engine [Alias] in baldur.ini: ...` with its own paths; no `paths put on the game's folder`; no `baldur.ini.pc5-old` |
| 389 | `directx_Jun2010_redist.exe` (Microsoft's download, as it is) in `/data/prospero-win/pc5/dx9`, then start any game | the game starts as before; `pc5/dx9` gets `syswow64/xactengine3_2.dll`, `syswow64/xaudio2_2.dll`, `syswow64/d3dx9_43.dll`, `system32/d3dx9_43.dll` and `packages.txt`; no `.package` folder left | `PC5 prefix DirectX files added N` |
| 390 | Saints Row 2 (#741's copy) with 389 done, youss17x's `user.reg` lines removed | voices in the cutscene after character creation, ambient sound at its normal level, in step; no T-posing | `PC5 Microsoft's XACT for this game added 4`; `xactengine3_2.dll ... native` and `xaudio2_2.dll ... native`; no `fixme:wmadec` lines |
| 391 | Saints Row 2 without 389 | it plays as on 2.4.6 | `PC5 this game's sound needs Microsoft's XACT, which pc5/dx9 doesn't have (xactengine3_2.dll, xaudio2_2.dll)` |
| 392 | Another game with XACT sound (Bully: Scholarship Edition, or any game loading `xactengine3_*.dll`) with 389 done (regression check for 390) | its sound as on 2.4.6 | `xactengine3_*.dll ... builtin`; no `PC5 Microsoft's XACT` line |
| 393 | WRC Powerslide, Graphics mode Auto, its launcher's Windowed off, no Microsoft `d3dx9_43.dll` in `pc5/dx9` | the race shows in fullscreen instead of a black screen | no `fixme:d3dx:d3dx_effect_OnResetDevice` |
| 394 | Rec Rewind, a new game | no red "Video memory has been exhausted" line, or a much smaller number than 2.4.6's 6197 MB | — |
| 395 | Blackwood, all Low, the loading after the end of a mission (#742's crash) | it loads the next part instead of crashing with "System out of memory" | if a request was refused: `taken in N blocks instead` after it; each refusal line ends `free in all N MiB` |
| 396 | ANOMALITH, the end of the prologue (#755's crash) | it goes on instead of crashing in d3d11.dll | if it happened: `radv/ps5: N bytes of device memory taken in M blocks`; no `DxvkMemoryAllocator: Memory allocation failed` |
| 397 | Any game played 2 minutes (regression check for 395 and 396) | it plays as on 2.4.6 | the minute line `direct memory free=X MiB of 12288 MiB, largest free block Y MiB` |
| 398 | Resident Evil 4 (2023) (#757's copy), installed with 2.4.5 | the report's Settings line says "draws with DirectX 12"; no "D3D12 Create Device Failed" | `vkd3d-proton` lines; no Wine `d3d12.dll ... builtin` |
| 399 | The 2007 Resident Evil 4 (`RE4.exe`, Direct3D 9) (regression check for 398) | it starts as before, Direct3D 9 | its Settings line unchanged |
| 400 | Valor Mortis (#761's copy): change any setting in its menu and apply it | it still freezes (this only logs where from) | `wine: a jump to address 0 (thread 0024)`, then `wine: a jump to address 0: stack+0x0 <module>+0x..., its caller` and up to 7 more `stack+` lines |
| 401 | Any two games played a few minutes, one 32-bit (regression check for 400) | they play as on 2.4.7 | no `a jump to address 0` lines |
| 402 | Riverfront Rumble (#750's copy), its Launch options kept, Extra logging empty | it gets past its first window instead of stopping 5 s in | at the first start `PC5 prefix web game files cut short by an earlier start put right: 3`; no `Unable to map Index file`; nothing the next start |
| 403 | Noreya (#693's copy), its Launch options kept | no "SyntaxError: Unexpected end of JSON input" box | `PC5 prefix web game files cut short ... put right: N` once; a `.json.pc5-empty` in its AppData\Roaming folder |
| 404 | Another Electron or NW.js game that works (regression check for 402 and 403) | it starts as on 2.4.7, its settings kept | no `web game files cut short` line |
| 405 | Arcanum (#747's copy), Keyboard & mouse, Graphics mode Auto: click around the menu, also outside the 800x600 picture | the menu and its pointer keep showing and answer clicks | with Extra logging `+ddraw`: `deactivation ignored`; no endless `IsLost` lines |
| 406 | Divine Divinity (#745's copy), Graphics mode Auto | its menu shows and answers clicks | as 405 |
| 407 | A DirectDraw game that worked (Heroes of Might and Magic III, or any `ddraw.dll` game) (regression check for 405) | it plays as on 2.4.7 | — |
| 408 | Icewind Dale II (#746's copy) | it gets past "Unable to Open BIF" | `PC5 Infinity Engine [Alias] paths put on the game's folder`, or `PC5 Infinity Engine [Alias] left as they were: ...` saying why |
| 409 | Ceville (#737's copy) | PC5's message names Microsoft.DirectX.AudioVideoPlayback.dll, part of Managed DirectX 1.1 | the report's cause line |
| 410 | GTAV recompilation (#779's copy) with `WINE_PS5_HIGH_FREE_GIB=8` in its env.txt, Graphics mode Alternative | its log `gtav.log` says `Guest memory arena mapped`, and it gets past "Starting game" | `its first 8 GiB left to the program's own addresses`; no `reservation refused for 1000000000-` |
| 411 | Any 64-bit game without that env.txt line (regression check for 410) | it plays as on 2.4.7 | no `left to the program's own addresses` line |
| 412 | Yestersol (#684's copy), △ › Controller › Xbox controller | the controller moves in its menu | `a game registered raw input for controllers: ...` and `a game asked raw input for the title's pad's name`; `XInputGetState` with Extra logging `+xinput` |
| 413 | Another Unity game with an Xbox controller that worked (regression check for 412) | its controller as on 2.4.7 | — |
| 414 | A game with Easy Anti-Cheat or BattlEye (Elden Ring, Fortnite's or any EAC game's copy) | PC5's message: "It runs Easy Anti-Cheat, an anti-cheat that needs Windows' own kernel..." | △ › Report a problem: "Likely cause: anti-cheat: ..." |
| 415 | A Ubisoft Connect game (Assassin's Creed Unity's store copy) | PC5's message: "It needs Ubisoft Connect running beside it..." | the report: "Likely cause: needs store app: ..." |
| 416 | A game that works (regression check for 414 and 415) | no message | — |
| 417 | Necesse (#149's copy), △ › Controller › Xbox controller: press Y (Triangle) in game | the inventory opens and stays open; a second press closes it | `PW_WINE64 raw input controller for a Java game`; Necesse's `latest-log.txt` says `Detected 1 controllers` only |
| 418 | A Java or Unity game without a `jre` folder that worked with Xbox controller (regression check for 417) | its controller as on 2.4.8 | no `for a Java game` line |
| 419 | Brian Lara International Cricket 2007 (#96's copy), a new install, both intro films in `Data/Movies` | it reaches its menu without HardwareSetup.exe or a hang at "Launching game", and plays a match | `PC5 prefix installer keys added`; `sting.wmv.pc5-skip` and `fmv_lara.wmv.pc5-skip` in `Data/Movies`; system.reg has `[Software\\Wow6432Node\\Codemasters\\International Cricket 2007]` |
| 420 | Pro Evolution Soccer 6 (regression check for 419) | it starts as on 2.4.9 | its installer keys as before |
| 421 | Yestersol (#684's copy), △ › Controller › Xbox controller | the controller moves its menu | `xinput: the controller is an Xbox 360 controller's HID collection`; Player.log in LocalLow has `Joystick connected ("Controller (XBOX 360 For Windows)")` |
| 422 | A Unity game whose controller worked in Xbox controller mode, and one in DualSense mode (regression check for 421) | both as on 2.4.9 | DualSense mode: `xinput: the controller is a DualSense` |
| 423 | Necesse (Java) with Xbox controller (regression check for 421) | one controller, as on 2.4.9 | `raw input controller for a Java game` |
| 424 | Noreya (#693's copy), its save.json empty | it starts past the "Critical Error" box | `PC5 web game settings cut short by an earlier start put back as shipped`; `save.json.pc5-broken` beside it |
| 425 | Valor Mortis (an official copy): apply a setting in Options | no crash, no outdated-driver warning | — |
| 427 | Any game that crashes with an Unreal Engine crash report (Valor Mortis, Werewolf), then △ › Manage › Report a problem | the report zip's `game/.../CrashContext.runtime-xml` has `<MachineId>000…` and `<LoginId>000…`, its ErrorMessage as before | the log has no number after `players signed in:` or `user=` |
| 426 | Max Payne 3 (#262's copy), the apartment corridor fight | about 60 fps where it dipped to 50 | DXVK's config line has `d3d11.cachedDynamicResources = vi` |
| 428 | Icewind Dale II (#746's copy) played from a USB drive, its icewind2.ini with D:\ paths | it starts and finds its data; `icewind2.ini.pc5-old` beside it | `PC5 Infinity Engine [Alias] … C:\Games\Icewind Dale II` rewritten, not "left as they were" |
| 429 | Noreya (#693's copy) with its GPUCache's data_0 emptied | it starts; the cache folder is made again | `PC5 web` cache cut short removed |
| 430 | A game that runs the console out of memory (Connection The Nightmare Within, #773, the forest tunnel) | PC5 says it ended, the console ran out of memory | about.txt's cause `out of memory: …` |
| 431 | Max Payne 3 (#262): in its graphics settings change DirectX 11 to 10.1, apply, Restart Now | no "Invalid handle": the game closes and starts again by itself, on DirectX 10.1 | `wine-ps5: … MaxPayne3.exe starts itself again: a restart`, then `PC5 hand-off: … starts the program its launcher started` |
| 432 | GTA IV Complete Edition with its DualSense adaptive-trigger mod (#739): △ › Controller › Xbox + DualSense, play | the game plays with the controller as before (Xbox buttons); the triggers' resistance and the light bar follow the mod; the game's rumble still plays | `PW_WINE64 profile … mode=xinput_dualsense`, `xinput: the controller is a DualSense (054c:0ce6, …)`, `PW_WINE64 dualsense output set=…` |
| 433 | A game you know with Xbox controller, one with DualSense, and a DirectInput or SDL game with Xbox + DualSense | the first two as before; the third has one controller, not two (each press once) | |
| 434 | Company of Heroes 3 (#436), its original MemEnv.ini: a skirmish loaded and played a few minutes | it loads and plays, no crash at a PRX load | `wine-ps5: large anonymous mappings in direct memory`; flexible memory free stays above 0 |
| 435 | A web game whose browser runs its helper programs on their own (Noreya without `--single-process`, or a CEF launcher) | it draws as before: shared memory between the game and its helpers still works | no `shared anonymous view` failures, no SIGBUS in a helper |
| 436 | Settings › Game maintenance › GOG games › Sign in: scan the QR code, open GOG's sign-in, sign in, paste the address back | the TV shows "GOG games of <name>" and the account's Windows games | `PC5 GOG signed in`; no token in any log |
| 437 | A small GOG game you own (generation 2): Download and install, leave the screen, come back | the progress goes on; when done PC5 reads the folder and installs it; the game starts | `PC5 GOG plan ... gen=2`, `PC5 GOG downloaded`; the game's folder in INSTALL moved, not copied |
| 438 | Stop a GOG download half way (Square), close PC5, open it, download the same game again | it goes on from where it stopped, not from 0 | the progress starts above 0; `journal.txt` kept |
| 439 | A DOSBox game from GOG | it starts in DOSBox with its own config | `launch.txt` beside DOSBOX/dosbox.exe has GOG's `-conf` arguments; `PC5 GOG install script ... values set` |
| 440 | An older GOG game (generation 1, before 2018: Monkey Island 2 SE, Jazz Jackrabbit 2) | it downloads and starts | `PC5 GOG plan ... gen=1` |
| 441 | An installed GOG game with a newer build: its page › Triangle, then Update | "GOG has a newer build", then only the changed files download; saves kept | `PC5 GOG update product=... changed=` |
| 442 | With PC5's web page on, a game that crashes: its issue zip | the zip's logs show the console's address as 192.168.x.x (or 10.0.x.x), no full home address | `PC5 web ...` lines in the zip's log blanked |
| 443 | Settings › Game maintenance › Steam games › Steam app (QR code): scan it with the Steam app, approve | the TV shows "Steam games of <name>" and the account's games | `PC5 Steam signed in`; no token or password in any log |
| 444 | Sign out, then Name and password: type them, then the Steam Guard code (or approve in the app) | signed in again; a wrong code says so and takes another | `PC5 Steam signed in` |
| 445 | A small Steam game you own without Steamworks DRM: Download and install, leave the screen, come back | the progress goes on; when done PC5 reads the folder, picks Steam's launch program and installs it; the game starts | `PC5 Steam download app=…`, `PC5 Steam downloaded app …`; `.pc5-steam/record.txt` and `steam_appid.txt` in the game's folder |
| 446 | Stop a Steam download half way (Square), close PC5, open it, download the same game again | it goes on from where it stopped, not from 0 | `.pc5-steam/journal.txt` kept between the two |
| 447 | An installed Steam game: its page › Triangle, then Update | "This is Steam's newest build" (or a newer one: only the changed files download); saves kept | `PC5 Steam update app … files changed` |
| 448 | A GOG offline installer you own (`setup_<game>_….exe` with its `-1.bin` …) in a folder in PC5's INSTALL folder (FTP or USB `PC5/INSTALL`); open PC5 | "1 game is waiting"; Install › the folder listed as "Installer · INSTALL folder" | `PC5 install folder games=1` |
| 449 | Choose it, then Unpack | "Unpack <game>?" with its files and size; then "Unpacking <game>" with progress, then PC5 reads the game's folder and installs it as any other; the game starts | `PC5 installer … name=… inno=… language=…`, `PC5 installer unpack begin`, `PC5 installer unpacked into …/INSTALL/<game>` |
| 450 | The same with PC5 in another language (German) and a multi-language installer | the game's German files are the ones unpacked | `language=german` (or `de-DE` for a GOG Galaxy installer) |
| 451 | Stop an unpack half way (Square) | "Stopped. What was unpacked was deleted"; no `.unpacking-…` folder left in INSTALL; the installer as it was | `PC5 installer unpack stopped` |
| 452 | An installer whose `-2.bin` is missing; then a program that isn't an installer, ticked with Square | "A part of the installer (setup_…-2.bin) is missing"; installers can't be ticked: "Installers are unpacked one at a time" | `PC5 installer unpack: A part of the installer …` |
| 453 | A setup program and a DLC's in one folder | both unpacked into one game folder, the game's first; the DLC works in the game | `PC5 installer unpack begin title=… installers=2` |
| 454 | Bodycam (or another 64-bit game that hooks itself or loads mods/ReShade): start it | it gets past its first seconds; no fatal error box | no run of `reservation refused for 13ff…` lines before the game's error |
| 455 | Icewind Dale II (or Baldur's Gate II, Planescape Torment, an Infinity Engine game) with lots of free space | no "Not enough hard drive space to continue"; the game starts | `PC5 Infinity Engine free disk space shown as at most 2 GB` |
| 456 | Any 64-bit game that ran before (one with DXVK, one with VKD3D) | starts and plays as before | |
| 457 | Open PC5 with a USB drive plugged in (and the M.2 drive fitted) | as before | a `PC5 drives …` line naming `usb0`, `ext0` (the M.2) with their free space |
| 458 | Icewind Dale II on a USB drive (its folder in `/mnt/usb0/PC5/…`) | no "Not enough hard drive space to continue"; the game starts | `PC5 Infinity Engine free disk space shown as at most 2 GB` |
| 459 | Open PC5 with no network (cable out, Wi-Fi off), with games in the library | the library shows as before; no wait | one `PC5 net no address for … (not asked again for 60 s)` line for each site, not hundreds |
| 460 | Then connect the network and wait a minute | covers and backgrounds are found again | |
| 461 | With kstuff-ng's SUD build loaded, start a game that ran on 2.6.1 (Direct system calls Off, the default) | it runs as fast as on 2.6.1 | `PC5 game … direct_system_calls=0`, then `wine-ps5: kstuff SUD off: the game's Direct system calls option is off`; no `kstuff SUD enable` line |
| 462 | SP Football Life 2027: △ › Manage › Direct system calls, On; start it | the row says On; the game boots and reaches its menus | `direct_system_calls=1`, then `wine-ps5: kstuff SUD enable rc=0 caps=…` |
| 463 | The same game with normal kstuff-ng (no SUD) | PC5 and the game as on 2.6.1 (SP Football Life stops early) | `wine-ps5: kstuff SUD enable rc=` with a number other than 0 |
| 464 | A Steam game of several GB: note the speed 2.6.2-test8 shows downloading it, then download it with this build, to internal storage and to USB; Square half way, then download it again; leave a Steam download running and open Install, a cover search and Settings | clearly faster than test8 (note both speeds); it goes on from where it stopped; the screens answer as usual; the game starts | `PC5 Steam fetched … in … s (…/s), 8 at once; summed over them: network … s, unpacking … s, writing … s` (a large writing time: the drive is the limit) |
| 465 | During a Steam download: turn the router's Wi-Fi off (or pull the cable) for 30 s and turn it on again; then put the console in rest mode for a minute and wake it; then Stop while the network is off | the speed drops to 0 and the download carries on by itself each time; Stop ends it within about 15 s; with the network left off it ends with "didn't come whole" after about 3 minutes (up to about 8 if connections hang instead of failing) and goes on from there when started again | `PC5 net … the download was cut short` or `no address for …` lines, then `PC5 Steam fetched …` |
| 466 | A Steam game of several GB, one with DLC if the account has one: Square at about 30 %, close PC5, open it and download the game again; later, for an installed game with an update, Square half way through the update and start it again | "Asking Steam what the game is made of" passes much faster than the first time; the progress goes on from where it stopped; the game starts, and the updated one does too | `PC5 Steam plan for app …: … s (from Steam)` the first time, then `(saved)` and a shorter time |
| 467 | A Steam game of several GB: note the speed, turn the router off (or pull the cable) for 1–2 minutes during the download, turn it on again and watch for 5 minutes | within about 2 minutes the speed is back to what it was before | `PC5 net … the download was cut short` or `no address for …` lines, then `PC5 Steam fetched …` |

## Custom media navigation changes (pending on PS5)

- Triangle > Appearance > Library music contains Choose music file and Remove
  library music. Background > Background video contains Choose video file and
  Remove background video. The removal rows are inside their media submenus.
- Choose opens the existing internal/USB picker. Square on each media submenu
  entry and its Choose row opens the correct phone QR; removal has no QR.
- After choosing/importing a file, focus returns to its Choose row. Back from
  either submenu focuses its parent entry. Triangle still closes the game menu.
- Each removal opens a confirmation with Cancel selected first. Cancel/Back
  keeps the media and focuses its removal row. Confirm removes only the game's
  managed copy/association; the original source remains. Music becomes silent;
  video returns to the still background image.
- Select a cover with a video: decoding starts without an intentional delay;
  the image stays visible until the first frame is ready. Rapidly switch covers,
  open settings and launch/return from a game; no stale clip or worker remains.

## Clean up (2.5.4)

| # | Do | Expect on screen | Expect in the log |
| --- | --- | --- | --- |
| CU1 | Put `x.tmp` in a game's `drive_c/users/prospero/AppData/Local/Temp/`, `Gone.jpg` in `/data/prospero-win/covers/`; Settings › Game maintenance › Clean up | "Clean up?" with the size, the Temp folders' share and `Gone.jpg`; Cancel chosen | `PC5 cleanup found temp=… in 1 games, pictures=1 (…)` |
| CU2 | Cancel; then Clean up again and choose Clean up | back on Clean up; then "Cleaned up", "About … is free now" | `PC5 cleanup done bytes=… failed=0` |
| CU3 | Start that game, and two others you know | each starts and plays as before, its saves and settings there | |
| CU4 | Clean up once more | "Nothing to clean up" | `PC5 cleanup found temp=0 in 0 games, pictures=0 (0)` |
| CU5 | Put `<game>.jpg` in `covers/` for an installed game, uninstall it with Delete all; for another, Keep saves | the first's picture is gone from `covers/`; the second's stays | |

## Path of Exile 2 (#905)

| # | Do | Expect | In the log |
|---|----|--------|------------|
| 468 | Path of Exile 2 (Steam, over 60,000 files): △ › Manage › Read data files On; start it and wait | it gets past its loading screens to the login screen; no "missing file" box | `PC5 this game's data files are read into memory, not mapped`, then `wine-ps5: read-only views of files are read, not mapped` |
| 469 | The same with △ › Manage › Steam Online On and PC5 signed in to Steam: log in with Steam on the login screen | the login goes through | the game folder's `steam_settings/pc5_online.log`: `RequestEncryptedAppTicket: SUCCESS real Valve ticket` |
| 470 | Another game that ran on 2.6.3-test1 (Read data files Off, the default): start it | it starts and runs as on 2.6.3-test1 | no `read into memory, not mapped` line, no `wine-ps5: read-only views of files are read` |
| 471 | The same game with △ › Manage › Read data files On, then Off | the row shows On, then Off; the game starts both times | On: `PC5 this game's data files are read into memory, not mapped`; Off: no such line |
| 524 | Path of Exile 2 with Read data files On: load the hideout, play 15 minutes and change areas a few times | it loads in about a minute and stays up; it ran out of memory there on 2.7.3-test1 | `wine-ps5: file views: … MB in memory, … MB dropped and … MB read in pieces so far, … MB free`; no `a piece of a file view can't be read` |
| 525 | Another game with Read data files On: start it and play a while | it runs as on 2.7.3-test1 | no `a piece of a file view can't be read` |

## DiRT 3 Complete Edition

| # | Do | Expect | In the log |
|---|----|--------|------------|
| 472 | DiRT 3 Complete Edition (Steam), Environment variables empty: start it until it crashes | the crash as on 2.6.3-test2 | `wine-ps5: memory check: page … is in …`, then `also mapped at …` lines and `wine-ps5: memory check: N other mappings of that memory` |
| 473 | Another game that ran on 2.6.3-test2: start it and play a while | it runs as on 2.6.3-test2 | no `wine-ps5: memory check` line |
| 474 | DiRT 3 Complete Edition on 2.6.3-test4: start it until it crashes | the crash as before | after the memory check, `wine-ps5: pointer check: jump target …`, `ecx …` and `esi …` lines, each at the low address and at 0x10_… and 0x20_… |
| 475 | DiRT 3 Complete Edition on 2.6.3-test5 with `WINE_PS5_LOW_FIRST=1` in its Environment variables | it gets past the crash at start | the log has `wine-ps5: a 32-bit program's allocations try below 4 GiB first` |
| 476 | DiRT 3 Complete Edition on 2.6.3-test6: start it until it crashes | the crash as before | `wine-ps5: heap watch` lines with frames, one of them freeing the address the crash jumps to |
| 477 | DiRT 3 Complete Edition on 2.6.3-test7: start it until it crashes | the crash as before | `wine-ps5: heap N created at` lines, one of them at the start of the region the crash jumps into |
| 478 | DiRT 3 Complete Edition on 2.6.3-test8, no environment variables | it starts past the crash at start, to its menus | no `Unhandled page fault on execute access` |  (passed 2026-12-14)
| 479 | 2.6.3-test10: play a game 12 minutes or more with the controller, close it from its menu, open PC5 again | **Share game results?** is asked once; Share | the game's log has a `PW_WINE64 play s=… input_min=… frame_min=…` line every 30 s; PC5's log `PC5 results kept game=…` then `PC5 results sending=1`; `/data/prospero-win/pc5/results/` keeps it until the results server is up |
| 480 | 2.6.3-test10: Settings › Game maintenance › Compatibility tab: Hidden, then L1/R1 across the tabs; Shown again | the tab is gone and skipped; Game compatibility list in Game maintenance still opens it; it comes back | `compatibility_tab = off` in `pc5/settings.txt` |
| 481 | 2.6.3-test10: Settings › Network › GitHub account; enter the code at github.com/login/device; then press the row again | a code and a QR code, then "Linked as @…"; pressed again, unlinked | `PC5 github link start`; `pc5/github-account.txt` holds the name, then is gone |
| 482 | 2.6.3-test11: Red Dead Redemption 2 (copy with the Rockstar launcher): start it | the game starts after the launcher, with no loop back to it | `wine-ps5: process … opened as its launcher …` |
| 483 | 2.6.3-test11: Sam & Max Season 1 (GOG) with Launcher.exe as its program: pick Episode 1 | the episode starts | `PC5 GOG install key written 2`; `CreateProcess` names `C:\Games\…\Episode 1\SamMax101.exe` |
| 484 | 2.6.3-test11: a game with `WINE_HEAP_DELAY_FREE=1` in its Environment variables | it starts as before | `WINE_HEAP_DELAY_FREE: freed memory is kept back before it is used again` |
| 485 | 2.6.3-test11: a game with Direct system calls on, with a kstuff without SUD loaded | its problem message says the kstuff can't handle direct system calls | `kstuff SUD enable rc=` not 0 |
| 486 | 2.6.3-test11: ASTLIBRA (its own Steam stand-in) on Auto: start it; then △ › Manage › Steam emulator: PC5's, start it; then Auto | on Auto it closes and its message says to try PC5's; on PC5's it starts; back on Auto, `steam_api64.dll` is the game's own again | `Steam library crashed: steam_api64.dll`; then `PC5 steam emulator on changed=2`, `steam_api64.dll.pc5-other` beside it; then `changed=` and no `.pc5-other` |
| 487 | 2.6.3-test12: BioGun: open its game menu | the menu's text shows (Oxanium) | `PC5 dwrite: glyph … failed hinted` once, then nothing more for it |
| 488 | 2.6.3-test12: a DirectX 11 game that loads a lot (Ogu and the Secret Forest, New Game) on Auto | as before; the log tells the textures alive | `PC5 textures passed another 512 MiB: … alive, … MiB; most: …` |
| 489 | test13: Spelunky 2 (#995) and Death Stranding: start them | they reach their menus instead of looping or "System Memory OverRun!" | `wine-ps5: a reservation at … is above the console's address space …, placed at …` once |
| 490 | test13: a game that saves often with many threads (a Unity or .NET game with its garbage collector) | no hang on a save or a load | none: no thread stuck in a small write, read or close |
| 491 | test13: a game that closes before showing anything (#1000, #998) | as before | `wine: first-chance access violation 1: read of … at … (module+offset), thread …` lines, at most 16 |
| 492 | test13: METAL GEAR SOLID V: THE PHANTOM PAIN (Steam copy) | it starts, no "Failed to load SteamAPI" | none from wintrust: no `CERT_E_UNTRUSTEDROOT` |
| 493 | test13: Wolfenstein: Youngblood (Vulkan); any other Vulkan game | Youngblood reaches its loading screen, no "getSwapchainImagesKHR failed"; others as before | `PC5 process name=Youngblood_x64vk.exe` |
| 494 | test13: DirectX 12 games that ran on test12 (an Unreal Engine 5 game; Attack on Titan 3, #887) | they still start and draw as before | none new; a shader that asks for residency: `requires sparse tier 2 and shaderResourceResidency` |
| 495 | test13: an OpenGL game that draws many pieces from client arrays (a modded block-building game) | it keeps running, its memory steady | none: no `out of memory` from Zink |
| 496 | test13: a local multiplayer game with **Controller** set to **DualSense**, two to four DualSenses, each player signed in (#1013) | every player's controller has player 1's layout and DualSense prompts; each one's rumble, light bar and adaptive triggers are their own; a player who signs in or turns their controller on mid-game joins within a second or two, and one who turns it off leaves | `PW_WINE64 players 2 to 4 as DualSenses motion=PW_OK`; `xinput: player 2's controller is a DualSense too`, and `xinput: player 2's DualSense went` as they leave |
| 497 | test13: DiRT 3 (32-bit): race for a few minutes | no white flashes or flickering on foliage, sky, car, shadows or the racing line | `PW_WINE64 mmap=… faults=` in the tens, not thousands |
| 498 | test13: Red Dead Redemption 2 (copy with the Rockstar launcher), started from PC5's library | the game starts after the launcher, with no loop back to it | `wine-ps5: process 0400 opened as its launcher Launcher.exe` |
| 499 | test13: a game's folder zipped (Store, and normal compression; one over 4 GB) sent to INSTALL over FTP; one more on a USB drive | listed marked Zip; "Unpack …?"; unpacks with progress, the game installs and plays, then the zip is deleted; Stop part way, or a failed install, leaves the zip | `PC5 zip` lines with the file count and every checksum passed; `PC5 zip deleted (its game is installed)` |
| 500 | test13: any game start | the game's log has Wine's own error lines as before | no `fd2_capture=failed`; if it is there, no game file has Wine's messages in it |
| 501 | test13: Settings › Network › GitHub account; enter the code at github.com/login/device; press the row again | a code and a QR code, then "Linked as @…"; pressed again, unlinked | `PC5 github link start`, `PC5 github link result=3`; `pc5/github-token.txt` there, then gone |
| 502 | test13: unlinked, a game that crashes: △ on the message | "Reporting a problem needs a GitHub account", Link now opens the link screen | `PC5 screen=reporting` |
| 503 | test13: linked, a game that crashes: △ › Report; pick a kind, type a line | an issue opened as you with the game's sections, its log and a `pc5-report` mark; "Reported as issue #…" | `PC5 report way=0`, `PC5 report result=0 issue=…` |
| 504 | test13: linked, the same game again the same day: Report | "… was reported today", nothing sent | none sent |
| 505 | test13: Settings › Network › My reports after a reply on the issue; open PC5 | a notice of the reply as PC5 opens; the report marked new; Still fails / Works now posts as you | `PC5 my report reply issue=… works=…` |
| 506 | test13: unlinked, open PC5 four times | the notice that reporting needs a GitHub account the first three times only | `PC5 github notice=1` to `3`; `github_notices = 3` in `pc5/settings.txt` |
| 507 | test13: a game whose issue wants a detailed log (/v1/wanted), after it fails | "Run … once more with detailed logging?"; Run now starts it; its log is sent whole | `PC5 detailed set game=… issue=…`, the game's `PC5 detailed log issue=… debug=…`, then `pc5/full-logs/` emptied |
| 508 | test13: open PC5 and leave it on the library; start a game and play 10 minutes | `/v1/stats` online counts the console | `PC5 net` none failing for `/v1/ping`; the server keeps only the random id, version and time |
| 509 | 2.7.2: linked to GitHub and online, open PC5 and leave it on the library for a minute; play a game, exit it, wait another minute (#1040) | PC5 stays open both times | no `issue-…_launcher.zip` in `logs/` the next time PC5 opens |
| 510 | 2.7.2: linked, a game just played: Report a problem | it checks for an open issue and goes on to what went wrong; PC5 stays open | `PC5 net` none failing for the results server |
| 511 | After 2.7.2: linked, Settings › Network › GitHub account: Cancel (chosen first) or ○; then the row again and Unlink | "Unlink @… from PC5?"; Cancel and ○ go back to the row, still linked; Unlink says it's unlinked | `PC5 github unlink ask`, then `PC5 github link forget` only for Unlink |
| 512 | A game downloaded from Steam in PC5: △ › Manage, Steam Online Off, then On | no **Steam update** row when Off; it appears under Steam Online when On, and the 12 rows fit the screen | |
| 513 | The same, Steam Online On: **Steam update** on a game already at Steam's newest build | the download screen, then "… is up to date", "This is Steam's newest build."; OK goes back to Manage | `PC5 Steam update app …: 0 files changed` |
| 514 | A game with an older build: **Steam update**, ○ to leave it running, △ and Play; then the row again | Play says the game is updating; the row shows the progress again; once done the game starts with PC5's Steam files in place | `PC5 Steam update app …: N files changed` |
| 515 | A Steam Online game copied from USB: △ › Manage | no **Steam update** row; **Update** (from USB) as before | |
| 516 | **Steam update** twice on a game at Steam's newest build, then on a game with a newer build (after one update on this PC5) | the second check is quicker; a newer build fetches only the changed depots' file lists | `PC5 Steam packages: N, 0 asked about` the second time; `.pc5-steam/manifests/` in the game's folder |
| 517 | 2.7.3-test1: a guitar or drum kit on the console (Rock Band 4 instrument, dongle or PDP Riffmaster), a game that takes one, with Controller set to each mode in turn (#1002) | the instrument plays in the game in every mode, as controller 0 | `PW_WINE64 instrument poll=` at the start; `PW_WINE64 instrument` values as it is played |
| 518 | 2.7.3-test1: Resolution at 1440p and 2160p, a game's movie drawn outside its swapchain (KOTOR) (#1024) | the movie plays with its sound | no frames rejected |
| 519 | 2.7.3-test1: The King of Fighters XIII, its intro (#991) | the intro plays and the game goes on | no `Unsupported subtype {e436eb85-` or `{e436eb86-` |
| 520 | 2.7.3-test1: Sam & Max Season 2 or 3 from GOG, started from the library (#994) | the season's own episode menu, not Season 1's | no `\Episode 1\SamMax101.exe` |
| 521 | 2.7.3-test1: a game with a launcher, installed on extended storage (Ender Lilies) (#1073) | the launcher hands off and the game plays | no `isn't one of the game's` |
| 522 | 2.7.3-test1: Bionic Commando Rearmed, first start (#1078) | "Installing NVIDIA PhysX for it, once", then the game starts; the second start doesn't install it again | no `PhysXLoader.dll not found` |
| 523 | 2.7.3-test1: Resident Evil Requiem with Direct system calls on, past voices38.v38 (#971) | the game keeps running | no access violation beside a read-only page |
| 526 | 2.7.3-test2: Red Dead Redemption 2 from the library, Graphics API Auto (#874) | past the launcher to the main menu, no "No DirectX 12 adapter" | `vkd3d-proton` in the log, no `12on7\D3D12.DLL ... builtin` |
| 527 | 2.7.3-test2: Sam & Max Season 2 or 3 from GOG (#994) | the season's own episode menu | `PC5 GOG install keys:` names the season's id |
| 528 | 2.7.3-test3: a linked console with a report the owner replied to; open PC5 | "There's a reply on your report (#N)" over the library; **Read it** shows the reply as text, newest first, Markdown marks gone; ↑/↓ scroll a long one | `PC5 my report news ask issue=N`, `PC5 my report read issue=N kept=-1 … asked=1` |
| 529 | The same report: leave and choose it again in Settings › Network › My reports | the reply shows at once, without "Asking GitHub..." | `PC5 my report read issue=N kept=C comments=C asked=0` |
| 530 | A reply asking for the log: play that game until it fails, open PC5, the report, **□ Send log**, **Send it** | "Log sent to the issue"; on GitHub a comment as the player with PC5's version, firmware, settings, the log's end (no paths or account names) and `pc5-answer: log log=1` | `PC5 my report reply issue=N kind=2 log=1 settings=1` |
| 531 | **✕ Answer**, **Still fails**, with the game played after the reply; then the same without playing it again | first: "Said it still fails, with its newest log" and the log on the issue; second: "Said it still fails", the comment says no log came with it, and the **needs log** label stays | `kind=0 log=1`, then `kind=0 log=0` |
| 532 | A reply from the owner with `<!-- pc5-try: graphics_api=wine; cpu_cores=6 -->`: **△ Try the suggested settings**, **Try them**, then the game's menu | the dialog lists only what changes; then Graphics mode Compatibility and CPU cores 6 in the game's menu | `PC5 my report try saved issue=N game=… settings=…` |
| 533 | The same mark posted by another account, or with a key not allowed (`steam_online=on`) | no **△ Try the suggested settings** | `PC5 my report try mark refused` for the bad key only |
| 534 | Report a problem with a game you already have an open report about (another day) | "… has an open issue", Add mine: the report goes on your open issue, no new one | `PC5 report way=1 issue=N` |
| 535 | A report with "fix ready" and `pc5-test-fix: 2.7.3-test3`, on 2.7.3-test3; open PC5 twice | the first time "This PC5 has the fix for … : play it, then answer in … My reports"; not the second time | `PC5 my report reminders=1`, then no line |
| 536 | 2.7.3-test3: Top Spin 4 Recomp, a match (#1079) | the game plays; the PS button and the menus keep working | `wine-ps5: a large shared section's memory is taken as it is used` |
| 537 | 2.7.3-test3: Attack on Titan 3, the opening movie and a story scene (#887) | the pictures show, not black | `shares the Direct3D 12 device's Vulkan device` |
| 538 | 2.7.3-test3: an Epic game over 1 GB downloaded (Rocket League) (#1089) | faster than on 2.7.3-test2, and it finishes; no "failed Epic's SHA-1 check" | `PC5 Epic download app=` and no `PC5 problem epic download` |
| 539 | 2.7.3-test3: the Steam library of an account with Counter-Strike 2 or Unturned added, not played (#1089) | the game is in the list | |
| 540 | 2.7.3-test3: Prince of Persia (2008) from Steam, first start (#1094) | "Installing Microsoft Visual C++ 2005 MFC for it, once", then the launcher opens; the second start doesn't install it again | `PC5 mfc80 installed (Microsoft Visual C++ 2005 Redistributable) assemblies=2`; no `MFC80U.DLL ... not found` |
| 541 | 2.7.3-test4: Bionic Commando Rearmed, CPU cores All (#1078) | it reaches the menu, no divide-by-zero crash at start; a CPU cores number you set is kept | `PC5 Bionic Commando Rearmed: CPU_TOPOLOGY=4` |
| 542 | 2.7.3-test5: a game that makes direct system calls (Persona 4 Arena Ultimax's P4U2.exe, #1038), Direct system calls Off | the console closes PC5; opened again, the problem says the game asked the system directly, to load kstuff-ng with SUD and set Direct system calls On | about.txt `Likely cause: direct system calls:` |
| 543 | 2.7.3-test5: a Godot 4 game whose OpenGL crashes (Mortal Kombat Platinum, #1037), launch options that name no drawing; also one that crashed so on an earlier PC5 (its issue log kept, no godot.txt) | the problem says PC5 switched its drawing to Direct3D 12; started again it draws with Direct3D 12, launch.txt untouched; the one that crashed before the update draws with Direct3D 12 at its first start on this version, no crash first (not when it went well in OpenGL since) | about.txt `Likely cause: Godot's OpenGL crashed:`; next log `PC5 Godot: d3d12 after an OpenGL crash` and arguments `--rendering-method forward_plus --rendering-driver d3d12`; godot.txt `its log from before: issue-...` for the earlier crash |
| 544 | 2.7.3-test5: that Godot game, if it doesn't start with Direct3D 12 either (#1037) | the problem says PC5 switched it back to OpenGL; the next start is OpenGL and it doesn't switch again | about.txt `Likely cause: Godot's Direct3D 12 didn't start:`; next log `PC5 Godot: OpenGL again` |
| 545 | 2.7.3-test5: Sam & Max Season 2 and Season 3 from GOG, started from the library (#994) | each opens its own season's episode menu | arguments `-S2` / `-S3` |

## Ultrawide resolution (2.7.3-test6, #1103)

| # | Do | Expect | In the log |
|---|----|--------|------------|
| 546 | uw-patcher.elf (v3) sent to the console first, for 546 to 552. A game that supports ultrawide: △ › Graphics › Resolution 3440x1440, then Aspect ratio Keep; start it and look in its own video options | 3440x1440 is offered and used; more shows at the sides; black bars above and below | `PC5 controls … resolution=3440x1440`; `PW_WINE64 profile … desktop=3440x1440`; `PC5 HDMI: uw-patcher OK PONG proto=1 patch=1 ipmi=1`; `PC5 HDMI: uw-patcher OK mode=81 3440x1440@59.94 …`; `PC5 HDMI 3440x1440@59.94 accepted`; `wsi/videoout: 3440x1440 output asked for …` |
| 547 | Resolution to 1080p, then 3440x1440 again: Aspect ratio says Stretch by itself; start the game on an ultrawide monitor set to fill its screen | the whole monitor, round things round | `… presents stretched to 3840x2160 at (0, 0) …` |
| 548 | The same with Frame generation 30 → 60 fps (regression check for 546) | smooth, the picture whole | `pw_framegen: swapchain 3440x1440` |
| 549 | Resolution: right from 1080p goes 2560x1080, 1440p, 3440x1440, 4K, 1080p; 2560x1080 sets Aspect ratio Stretch; start a game at 2560x1080 | Resolution goes round in that order; the monitor shows 2560x1080, round things round | `PC5 controls … resolution=2560x1080`; `PW_WINE64 profile … desktop=2560x1080`; `PC5 HDMI 2560x1080@59.94 accepted`; `wsi/videoout: 2560x1080 output asked for … 2560x1080 framebuffers` |
| 550 | Settings › 120 Hz output on; start the game at 2560x1080, then at 3440x1440, on a monitor that takes 120 Hz | 120 Hz ultrawide (modes 83 and 84) | `PC5 HDMI 2560x1080@119.88 accepted` / `PC5 HDMI 3440x1440@119.88 accepted`; `wsi/videoout: ultrawide output, a vblank every 8.3… ms; presenting at 119.88 Hz` |
| 551 | The same on a monitor or link that doesn't take 120 Hz ultrawide (for example 3440x1440 on an HDMI 2.0 monitor) | 60 Hz ultrawide, the game at 60 Hz | `PC5 HDMI 3440x1440@119.88 refused … trying 59.94 Hz`; `PC5 HDMI 3440x1440@59.94 accepted … 120 Hz output off for this game` |
| 552 | Quit the game at 2560x1080 or at 120 Hz ultrawide | PC5's menu is 16:9 again | `PC5 HDMI: 16:9 again, uw-patcher OK mode=… rc=0x0` |
| 553 | The same as 546 without uw-patcher.elf running | the game starts at once, in 16:9 | `PC5 HDMI: uw-patcher not reachable on 127.0.0.1:9440 (errno=61): output stays 16:9` |
| 554 | An ultrawide monitor, uw-patcher.elf (v3.3 or later) running and the console's own Resolution on 1440p (3440x1440); open PC5: Home, the Library tab, a game's menu | the whole monitor: background to both edges, tabs and clock at the edges, nine covers in a row in the Library tab; circles round, text not stretched, colours as on 16:9 | `PC5 display 2560x1080 output=3840x1607 squeezed=0 wide=0x00000000 allowed=1` (FW 13.40; `allowed=0 squeezed=1 wide=0x80290005` on a firmware whose libSceVideoOut is another), `PC5 screen 2560x1080` |
| 555 | From 554, start a game; then a 2560x1080 game with the console on 16:9 | the loading screen in its own shape in the middle, not stretched, black at the sides; the same after the output changes | `PC5 display 2560x1080 output=…x… squeezed=… opened again=…` |
| 556 | Quit the game of 555 | PC5's menu fills the output there is now, in the right shape | `PC5 display …x1080 output=…x…` |
| 557 | Without uw-patcher.elf (and once with it, on a 16:9 output): PC5, a game, quit (regression check) | all as before, opened no slower | `PC5 display 1920x1080 output=…`; no `PC5 screen` line |
| 558 | An ultrawide output, a game at 3440x1440 | round things round, over the whole monitor, sharper than before | `VideoOut tells 3840x1607 …: 3440x1440 framebuffers`, `VideoOut's ultrawide framebuffers: switched on`, and no `Buffer Resolution Error`, `were not registered` or `presents stretched`. Where the console refuses them all the same, `no 3440x1440 framebuffers; 16:9 ones instead` and the picture of before |
| 559 | The same with `PW_PC5_HDMI_UW=0` in the game's env.txt | as before patches/radv 0022: stretched to 3840x2160 | `presents stretched to 3840x2160`, no `ultrawide framebuffers` line |
| 560 | An ultrawide output, a game at 3440x1440 with the overlay on, then a game with a small launcher window first | the overlay in its corner, the pointer where it points; the launcher and then the game fill the screen | one `switched on`; the launcher `presents … of 3440x1440 framebuffers` |

## Parental control (#1066)

| # | Do | Expect on screen | Expect in the log |
| --- | --- | --- | --- |
| PC1 | Options › Parental control (Off), type a PIN on the pad, then a different one | "Set up a parental control PIN", 4 boxes filling with dots; then "Enter the PIN again"; "The PINs didn't match", asked again from the start | `PC5 parental pin asked for=0`, `PC5 parental new pin: the two didn't match`; never the PIN |
| PC2 | The same PIN twice; ✕ on two games, ○ | the list of games, ticked and "Locked" under them; back on Settings, the row says On and "Games locked: 2" | `PC5 parental pin set change=0`, `PC5 parental game=… locked=1`; `/data/prospero-win/pc5/parental.txt` has `pin = …:…` and two `lock =` lines, no PIN |
| PC3 | Play a locked game from Home and from the Library; ○ on the PIN; then the right PIN | "… is locked"; ○ leaves it unstarted; the right PIN starts it | `PC5 parental locked game=…`, `PC5 parental pin right=1 for=4` |
| PC4 | A game that isn't locked | starts with no PIN | no `PC5 parental` line |
| PC5 | △ on a locked game: PIN, then Play in its menu | its menu after the PIN; Play doesn't ask again | `PC5 parental pin right=1 for=6` |
| PC6 | The locked game's home screen tile | PC5 opens on the PIN; the right PIN starts the game, ○ leaves PC5 on the library | `PC5 parental pin asked for=5` |
| PC7 | Game maintenance › Uninstall game on a locked game; File manager | each asks for the PIN first | `for=7`, `for=8` |
| PC8 | Three wrong PINs in a row, then the right one; wait 30 s | "Too many wrong PINs. Try again in … seconds", counting down; digits do nothing until then; after it the right PIN works | `PC5 parental pin right=0 … wait=30` |
| PC9 | Restart PC5; Parental control: PIN; Change PIN (twice); leave and open it with the new PIN | the new PIN opens it, the old one is wrong | `PC5 parental pin set change=1` |
| PC10 | Turn off parental control, PIN | "Parental control is off"; the row says Off; locked games start with no PIN | `PC5 parental off`; `pc5/parental.txt` gone |
| PC11 | With it on, delete `pc5/parental.txt` over FTP and restart PC5 | parental control is Off and nothing is locked | |

## Home (2.7.3, #1128)

| # | Do | Expect | In the log |
|---|----|--------|------------|
| 561 | Home, a game with a logo and a two-line description (The Sims 4, Software Inc.) | both lines show above Play Game, and the logo is whole | |

## Steam sign-in and the running log (2.7.4, #1133)

| # | Do | Expect | In the log |
|---|----|--------|------------|
| 562 | Settings › Steam, sign in with the QR code, then sign out and sign in with name and password | both sign in | `PC5 Steam signed in` |
| 563 | Make `pc5/steam` a file over FTP (delete the folder first), then sign in to Steam | it signs in all the same | `PC5 Steam device: … couldn't be saved` |
| 564 | Web page › Logs while PC5 is open | `pc5-running-now.log` is first, tagged "PC5 running now", and downloads | `PC5 web sent pc5-running-now.log` |
| 565 | Over FTP as another account, make `pc5/steam` mode 0700 and `logs/next.txt` mode 0600 that PC5 can't write, then open PC5 and sign in to Steam | it signs in, Logs shows PC5 running now | `PC5 Steam: … moved aside to …/pc5/steam-old-…`, `PC5 Steam signed in` |
| 566 | Thief The Dark Project Remastered in DualSense mode, do something that rumbles (a hit, a fall) | the DualSense rumbles and then stops | `PW_WINE64 dualsense output set=` |

## Desktop frames over a game

| # | Do | Expect | In the log |
|---|----|--------|------------|
| 567 | The Sims 4: in Create a Sim, switch categories for a minute, moving the pointer; then Fullscreen off, and again | no white flash with a title bar; the game's picture stays while it loads | `PW_WINE64 alive …` with `vk_kept` rising |

## Logs that say why (#1112, #1133)

| # | Do | Expect | In the log |
|---|----|--------|------------|
| 568 | Open PC5, wait for the first kernel messages, then pull the power cord; start the console and open the session's `.kernel.log` over FTP | the messages from just before the cut are in it | the last `[Sce…]` lines before the cut |
| 569 | Steam: download X-Plane 12 (2014780), or any game whose file list fails | the message names the depot; the log says why each try was refused | `PC5 Steam file list for depot … not fetched from …: status=…` or `… refused: …` |
| 570 | Connect the Stage Tour guitar, open a game that takes a guitar | frets, strum and buttons work | `instrument` lines with the guitar's buttons |
| 571 | Over FTP, cut a game's `prefixes/<id>/system.reg` to a few bytes, then play the game | it starts, after a new Windows is made | `PC5 registry damaged id=…`, `PC5 reset id=… done at play` |
| 572 | Play ZULA (Steam) | MFC 2015-2022 is downloaded once, the game starts, not ZulaNotification.exe | `PC5 mfc140 installed (…) dlls=…` |
| 573 | Play Project Zomboid 42 | it gets past Java's start | `-XX:+UseG1GC` in the game's json, no `Failed to reserve` |
| 574 | Play King of Fighters XIII to its first video | the video plays or is skipped, no crash | `quartz` lines naming each stream |
| 575 | Install Forza Horizon 6, open its menu | Xbox controller, Direct system calls on, CPU cores 6 | `pc5/recipe.txt` in its prefix says Forza Horizon 6 |
| 576 | Play eFootball a few times | it starts each time; at most two restarts by itself | `image range was taken ... starts again` when it happens |
| 577 | Play a game that runs short of video memory (Shadows of Duat) | it keeps going | `radv/ps5` line counting small pieces |
| 578 | Play Attack on Titan 3 through a stage change | the log isn't filled with `SAO_` lines | at most one spatial audio note of each kind |
| 579 | Steam: download X-Plane 12 | it downloads, or the log names the file and check | `refused: file list: file N (...)` when refused |
| 580 | Report a game that crashed mid-game from PC5 | the report's first errors have the access violation | `first-chance access violation` in the report |
