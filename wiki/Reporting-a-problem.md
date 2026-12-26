If a game won't start, crashes, or PC5 itself does something wrong, please report it as an issue on GitHub, with the game's log attached. The log is what lets the cause be found. This page explains where to report, what to include, and where to find the log.

## Where to report

Report problems as **GitHub issues**: <https://github.com/bornaradusin/PC5/issues>

Reporting needs a **GitHub account linked to PC5** on your console (**Settings › Network › GitHub account**). PC5 then opens the issue as you, with the game's details, so you get replies and can answer them. Without a linked account, PC5 only sends anonymous results: they help the [game compatibility list](Game-compatibility) but don't open issues.

Please don't report problems in ProsperoStore comments. Comments can't hold a log file, and they can't be followed up the way an issue can.

## Before you report

1. **Update to the newest PC5** and try again. A log from an older version often shows a problem that is already fixed. See [Updating PC5](Installing-and-updating#updating-pc5).
2. **Check the program.** If the game closes at once, PC5 may have started the wrong `.exe`. See [Choosing the right program](Installing-games#choosing-the-right-program).
3. **Try another controller mode** if the game doesn't react to the controller. See [Controllers](Controllers).
4. **Look at [Troubleshooting](Troubleshooting)** and at the [existing issues](https://github.com/bornaradusin/PC5/issues?q=is%3Aissue): someone may have reported it already.

## What to include

1. **The PC5 version**, from **Settings › About PC5** (press **Options** in the library). For example `1.8.7`.
2. **The game**: its name, and the program PC5 starts for it (shown in the game's menu under **Manage › Change program**).
3. **What happened**: what you did, where it stopped, what was on screen, and whether it happens every time.
4. **How the game is set up**, if you changed anything: its controller mode, frame generation, and any [launch options](Launch-options).
5. **The log** of that session: the zip PC5 kept, attached as a file (see below).

## Finding the log

PC5 keeps logs in:

```text
/data/prospero-win/logs/
```

While a game runs, its log is written as `session-N.log`, and put on the console's storage every two seconds, so it survives even if the console freezes and has to be switched off. When PC5 next opens, it files the sessions that have ended, each as **one zip**:

- A session that **went wrong** is kept as `issue-<when>_<game>.zip`: the game crashed, closed within a minute without showing anything, or didn't close when asked and had to be ended.
- Each game's **newest session** is kept as `log-<when>_<game>.zip` even when nothing went wrong, so a problem without a crash (no sound, a wrong picture, a freeze) still has its log. Playing that game again replaces it.
- PC5's own sessions that went well are deleted, unless **Settings › System › Keep all logs** is **On** (then every session is kept).
- Nothing in `logs/` is kept longer than **seven days**.

`<when>` is the date and time the session began, on the console's clock (`2026-10-25_14-17`), and `<game>` is the game's id (`neon-drift`, for example; `launcher` for PC5's own sessions).

The zip holds everything a report needs:

| In the zip | What it is |
| --- | --- |
| `issue-…_<game>.log` (with `-earlier` and `-start` for a long session, and `-crash` when it went on long after a crash) | PC5's log of the session; `-crash` is the part with the crash |
| `about.txt` | what PC5 saw, the program, the console's firmware, what the log shows (what the crash was, a DLL the game needs that isn't there, programs it tried to start, what it drew with, its memory, the language it was given), how the game meets Steam (the Steam emulator, its app ID, Steam's DRM), and the list of the game's files below |
| `game/…` | the files the game itself wrote while it ran: its own logs, crash reports and crash dumps (Unity's `Player.log`, a `log.txt` in My Games, `crash.xml`, `.dmp` files), from its folders under `C:\users` and its own folder |

Attach the zip as it is. You don't need to look for the game's own logs.

When a session went wrong, PC5 tells you the next time it opens, and names the zip it kept:

![PC5 telling you a game crashed](images/issue-crashed.png)
*After a crash, PC5 names the log it kept. △ reports it on GitHub.*

| PC5 says | What happened |
| --- | --- |
| *Game* stopped with an error | Wine reported a crash in the game, or the game's own crash handler caught one. |
| *Game* closed before showing anything | The game ended within a minute of starting without showing a picture, or Wine couldn't start it. Check the program first. |
| *Game* had to be closed | The game didn't close when asked, so PC5 ended it. |
| PC5 ended unexpectedly last time | PC5 itself stopped while it ran. Its log is `issue-<when>_launcher.zip`. |

### Report from PC5

1. Link your GitHub account once: **Settings › Network › GitHub account**. Scan the code with your phone and enter the code PC5 shows. The account's key stays on your console; PC5's server only learns that the account is linked, not its name.
2. When a game goes wrong, press **△** on PC5's message.
3. Choose what goes wrong and, if you like, say what happened.

PC5 first checks whether the problem is already known or fixed in a newer PC5, or whether you have an issue about the game open already. Then it opens the issue as you, or adds your report to the game's open issue.

### Replies, on the console

When there's a reply, PC5 asks when it opens whether to read it now. You can also read it any time in **Settings › Network › My reports**: choose the report with **✕**.

- The reply shows as text: the newest replies since your last answer, newest first. **Up** and **Down** scroll it.
- **✕ Answer**: **Still fails** or **Works now**. Play the game again first. Your answer goes on the issue as you, with PC5's version, the console's firmware and the game's settings. **Still fails** also sends the log of your newest session of the game, when you played it after the reply.
- **□ Send log**, when the reply asks for a log: the end of your newest session's log of the game goes on the issue, with paths, addresses and account names taken out, as with a report.
- **△ Try the suggested settings**, when the reply suggests some: PC5 shows what changes and, if you choose **Try them**, makes them the game's own settings. You can change them back in the game's menu.

When a PC5 with the fix for one of your reports is installed, PC5 reminds you once to test it.

### For the maintainer: settings in a reply

A reply from the repository's owner can carry settings that PC5 offers with one button (**Try the suggested settings**). Put this mark anywhere in the comment. GitHub doesn't show it:

```text
<!-- pc5-try: graphics_api=wine; direct_system_calls=on; cpu_cores=6 -->
```

- PC5 takes the mark only from the owner's own comments: the author is the owner, and GitHub says their association is `OWNER`. Marks from anyone else are ignored. If several of the owner's comments carry one, the newest counts.
- Pairs are `key=value`, separated by `;` (or `,`). Spaces and capitals don't matter.
- If any key or value isn't one of those below, PC5 ignores the whole mark. A mark with a typo is never half applied.
- The player sees what changes and confirms first. The settings are saved as the game's own, as if the player had changed them in its menu.

| Key | Values | In the game's menu |
| --- | --- | --- |
| `graphics_api` (or `graphics_mode`) | `auto`, `wine`, `wine_vulkan`, `wine_2d`, `windows_only` | Graphics mode |
| `direct_system_calls` (or `direct_syscalls`) | `on`, `off` | Manage › Direct system calls |
| `read_data_files` (or `read_files`) | `on`, `off` | Manage › Read data files |
| `cpu_cores` | `all`, `4`, `6`, `8` | Graphics › CPU cores |
| `cpu_sharing` | `on`, `off` | Stutter fix |
| `memory` | `auto`, `4gb` | Game memory (32-bit games) |
| `video_memory` | `auto`, `full`, `512mb`, `1gb`, `2gb`, `3gb`, `5gb`, `6gb` | Graphics memory |
| `frame_generation` | `off`, `on`, `mihawkgen` | Frame generation |
| `frame_rate_cap` | `off`, `30`, `40`, `60` | Frame rate cap |
| `resolution` | `1080p`, `1440p`, `2160p` | Resolution |
| `aspect_ratio` | `keep`, `stretch` | Aspect ratio |
| `steam_emulator` | `auto`, `pc5`, `off` | Manage › Steam emulator |
| `speakers` | `2`, `6`, `8` | Sound output |
| `mode` | `xinput`, `dualsense`, `xinput_dualsense`, `keyboard` | Controller |

For on/off keys, `1`/`0`, `true`/`false` and `yes`/`no` work too. Nothing else can be set this way: no launch options, Steam Online, button mapping or files.

A comment asks for the log when it says so ("please send the log"), or when the issue has the **needs log** label. PC5 then offers **Send log**. Answers from PC5 end with a hidden mark, `<!-- pc5-answer: works|fails|log log=0|1 -->`. An answer without a log (`log=0`) doesn't take the **needs log** label off.

### When there is no message

- **The game froze, or you had to restart the console.** Attach that game's newest `log-…` (or `issue-…`) zip: it holds the session up to a few seconds before it stopped. Its `about.txt` says the log has no end line. Don't play the game again before copying it, as that replaces it.
- **Something went wrong but nothing crashed** (no music, a wrong picture): attach the game's newest `log-…` zip, and say what you saw and when.
- **You started the game from its [home screen tile](Home-screen-tiles).** Leaving the game goes back to the home screen, so PC5 hasn't opened since. Open PC5 once: it files the log then.
- **An install or uninstall went wrong.** PC5 keeps that session's log as `issue-<when>_launcher.zip`, once PC5 has been closed and opened again. It doesn't show a message for it.

### Copying the log off the console

Download the zip from PC5's [web page](Web-page) (its **Logs**), or copy it from `/data/prospero-win/logs/` with the tool you use to move files to and from the console (an FTP server payload, for example). Drag it into the issue form's **Log** field.

PC5 1.6.0 and older kept logs as `.log` files (with `-earlier` and `-start` parts) rather than zips. Attach all of them if that is what you have.

## What a crash log contains

From PC5 1.3.0, when a game crashes its log has a crash report: lines starting with `wine: crash report:`. They give the module and offset the crash happened at (such as `game.exe+0x1a2b3c`), the registers, and the code addresses on the stack. From 1.6.1 this is there too when the game's own crash handler catches the crash (the line before says `handed to the program's own crash handler`). The first lines of each log name the console's firmware and PC5's version.

## A more detailed log, for one game

Sometimes the log doesn't show why a game stops, and the issue's answer asks for a more detailed one, or for the game to be started another way. [Logs and debugging](Logs-and-debugging) says how, with the lines most often asked for.

## Opening the issue

1. The easiest way is from PC5: see [Report from PC5](#report-from-pc5). To open one on GitHub instead, go to <https://github.com/bornaradusin/PC5/issues/new/choose> and choose **A game doesn't run** (**A problem with PC5** for PC5 itself). This needs your GitHub account linked in PC5 (**Settings › Network › GitHub account**): issues from other accounts are closed automatically, with the steps to link.
2. Give it a title that says what goes wrong, for example "Far Cry: closes before showing anything".
3. Fill in the form, with the details from [What to include](#what-to-include). It can't be submitted until the fields it asks for are filled in, the zip in **Log** among them: drag it there and wait for it to upload.
4. Submit.

A game's issue puts it in the [game compatibility list](Game-compatibility), by the name in its **Game** field: as being looked at while the issue is open (or as a fix out, needing testing, once a PC5 that should fix it is out: please try it and reply), then as working perfectly once the issue is closed as completed, or as unresolved (it doesn't run) once it is closed as not planned. While the issue is open, it is the game's only row: a report of the game posted then isn't listed. When a question on the issue goes unanswered for two days, it is closed and the game shows as needing testing (it didn't run for you, but another copy or version may); reply on it and it opens again.

Thank you: every report with a log helps more games run.
