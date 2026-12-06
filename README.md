<p align="center"><img src="assets/wallflow-logo.png" alt="WallFlow logo" width="160"></p>

# WallFlow

[![CI](https://github.com/Niranjen99/WallFlow/actions/workflows/ci.yml/badge.svg)](https://github.com/Niranjen99/WallFlow/actions/workflows/ci.yml)

A lightweight live wallpaper app for Windows: it plays videos behind the desktop icons, rotates through a folder of videos with seamless switches, and pauses whenever a maximized or full-screen window (such as a game) covers the screen.

**Status: work in progress.** WallFlow plays videos behind the desktop icons, decoded on the GPU. It loops a video (or a start-to-end part of it), or rotates through a folder, without a black frame or a seek stall at the switch, and notices videos added to or deleted from the folder. With several monitors, each one plays its own video, or monitors share one video in sync, with any mix of resolutions and scaling. It pauses while a maximized or full-screen window covers the screen (per monitor), the PC is locked or the display is off, lives in the system tray, and recovers by itself when Explorer restarts. A settings window (light or dark, following Windows) changes everything with one Apply, and the same settings live in a JSON file you can also edit by hand. See the [Roadmap](#roadmap).

**Tech stack:** C++20, Win32 API, libmpv (FFmpeg, Direct3D 11), nlohmann/json, MSVC, CMake, GoogleTest, GitHub Actions.

## Download and use

Get the zip from the [latest release](https://github.com/Niranjen99/WallFlow/releases/latest), unzip it anywhere and run `wallflow.exe`. Nothing is installed.

- Needs Windows 10 or 11, 64-bit, and a graphics driver (any current NVIDIA, AMD or Intel driver; libmpv needs the `vulkan-1.dll` those drivers install).
- WallFlow lives in the system tray. Click its icon to open the settings. Right-click it for **Next wallpaper** (skip to the next video of the folder now; with several monitors a submenu: all monitors, or one video group), **Settings...** and **Quit WallFlow**, which gives you your normal wallpaper back.
- The settings window and the tray menu follow the Windows light or dark app theme, and switch live when you change it.

## Settings

| Dark | Light |
|---|---|
| ![Settings window, dark](docs/settings-dark.png) | ![Settings window, light](docs/settings-light.png) |

Pick a folder, set the **Duration** each video plays in seconds (on time, or at the end of a loop), shuffle, mute or volume, and run on startup. Pick a video in the list to give it its own loop: type its start and end in seconds (`2`, `4.5`) or as `1:30` (hover over the fields to see this; the time fields take only digits, `:` and, for loops, `.`); **Reset** clears them, so the whole video loops again. Hover over a per-video switch for what it does. Nothing changes until you click **Apply** (or press Enter); a typo is shown in red and nothing is applied. Closing with changes not applied asks whether to apply them. The same hover note explains memory: a loop of 4 seconds or less keeps a second video player loaded all the time.

Volume and mute are heard as soon as you change them (closing without Apply puts the old sound back). A click on the volume track jumps straight to that point.

**Play only this video** loops the selected video forever: no rotation, no shuffle (both grey out). Turn it off, or delete that file from the folder, and the folder rotates again.

**Preview** shows the selected video on the desktop right away, with the loop and decoding you set but have not applied yet. The folder rotation stops while you look; **Apply** or closing the window brings it back.

**Play now** switches to the selected video right away (it is not a setting and is not saved). The rotation goes on from there: in name order the next video is the one after it, shuffled it counts as played in this round. Its timer starts again with a full duration. With two or more groups of monitors a menu asks where: **All monitors** or one group (groups that play only one video are greyed out). A monitor that already shows that video keeps it, so clicking twice loads nothing.

**Memory saving mode** (experimental, off by default): when a game or another maximized or full-screen window has covered the wallpaper for 60 seconds, the video is unloaded, which frees its GPU memory and most of its RAM. It is not seamless: when the desktop shows again, your normal Windows wallpaper shows for about half a second while the video loads, then it starts from its loop start. See [How memory saving mode works](#how-memory-saving-mode-works).

**Compatible decoding** (per video): turn it on for a video that shows blocks of wrong colours. See [A driver bug: corrupted blocks at the bottom](#a-driver-bug-corrupted-blocks-at-the-bottom).

### Several monitors

| Dark | Light |
|---|---|
| ![Settings window with three monitors, dark](docs/settings-monitors-dark.png) | ![Settings window with three monitors, light](docs/settings-monitors-light.png) |

With two or more monitors the window gets a **Monitors** column (with one monitor it stays exactly as it was). Each monitor has a **Video** letter: monitors with the same letter show the same video, in step; by default every monitor has its own letter, so its own video. The picture shows the monitors as Windows arranges them, coloured by letter, and **Identify** shows each monitor's number on that monitor for 3 seconds.

**Switch all groups at the same time** is off by default: the switches of the groups are spread over the duration (with 3 groups and 5 minutes, one switches every 100 seconds), because switching all at once loads several videos at the same moment and uses more CPU, GPU and memory at once (the tooltip says so). **Advanced timing** gives each group a timer: groups on the same timer switch together, different timers are spread out; a mix shows the switch as *custom*.

Each timer row also has a **seconds** field: empty means the **Duration** above, a number gives that timer its own duration (at least 10 seconds), e.g. monitor 2 every 2 minutes and monitor 3 every 4 minutes. Timers with different seconds sometimes switch at the same moment (at 4 minutes both switch), which uses more CPU, GPU and memory at once, like switching all groups at the same time; the field's tooltip says so. Play now on one group restarts its timer, and every group on the same timer with it, so they stay together.

With two or more monitors **Play only this video** is a drop-down: **Off**, **On all monitors** (the same as one monitor's switch), or **On** one group, e.g. *On Monitor 2*. That group loops the video forever while the other groups keep rotating and skip it. The list's Options column shows *Only on B*. When every group plays only one video, **Duration**, **Wait for the loop** and **Shuffle** grey out (they keep their values); while one group still rotates they stay active, because they decide that group's order and timing.

These per-monitor choices (and the timers' own seconds below) count only while two or more monitors are connected. Back on one monitor the window has no control for them, so they rest: the monitor rotates with the Duration as usual and the list shows no *Only on B*. They stay in `settings.json` and count again when the monitor comes back. A pinned video that was deleted meanwhile is simply skipped.

A monitor covered by a maximized window pauses alone. When it is uncovered, it catches up with the other monitors of its group: it jumps ahead of them by half a second, waits, and starts when they get there (measured: back in step within 17 ms, about one frame).

The window writes `%APPDATA%\WallFlow\settings.json`, which you can also edit by hand (the open window follows). Saving from the window rewrites the file, so `//` comments in it are lost.

The first start creates `%APPDATA%\WallFlow\settings.json`. Save it and WallFlow applies the change at once: another folder or a new loop range switches over seamlessly, a typo is reported in the log and ignored, and a half-saved file is ignored until it is valid again.

```json
{
  "folder": "C:\\Users\\me\\Videos\\Wallpapers",
  "interval": "5:00",
  "shuffle": true,
  "wait_for_loop_end": false,
  "mute": true,
  "volume": 50,
  "lock_screen_picture": false,
  "start_with_windows": true,
  "videos": {
    "goku-hero.mp4": { "start": "0:02", "end": "0:05" },
    "glitchy.mp4": { "compatible_decoding": true }
  }
}
```

| Setting | Meaning | Default |
|---|---|---|
| `folder` | Folder of videos to play (not its subfolders). Backslashes are written `\\` in JSON. | none: your normal wallpaper stays |
| `interval` | Playing time per video before the next one, at least 10 s. Paused time does not count. | `"5:00"` |
| `wait_for_loop_end` | `false`: switch when the time is up, even mid-video. `true`: wait for the end of the current loop. | `false` |
| `shuffle` | Random order, each video once per round, never the same one twice in a row. | `false` |
| `mute`, `volume` | Muted means the audio is not even decoded. Volume 0 to 100. | `true`, `50` |
| `start_with_windows` | Start when you log in (current user only, no admin rights). | `false` |
| `only_video` | File name of the one video to play, looping, with no rotation, on all monitors. Ignored if that file is not in the folder. | not set: rotate |
| `only_videos` | Play only one video on one group of monitors: file name per Video letter, e.g. `{ "B": "koi.mp4" }`. Other groups rotate. `only_video` wins if both are set. | not set |
| `videos` | Per-video settings by file name: loop `start`, `end` or both, as seconds (`90`) or text (`"1:30"`); `compatible_decoding` decodes the video with Vulkan instead of DirectX. | whole video, DirectX |
| `monitors` | Video letter per monitor, by Windows' device id (the settings window writes it). Only monitors that differ from the default are needed. | each monitor its own letter |
| `switch_together` | `true`: all groups switch at the same moment. `false`: spread over the duration. | `false` |
| `timers` | Advanced timing: a timer number (1 to 26) per letter, e.g. `{ "A": 1, "B": 1 }`. | each group its own |
| `timer_durations` | Advanced timing: a duration per timer number (at least 10 s), e.g. `{ "2": "4:00" }`. Timers not listed use `interval`. | all use `interval` |
| `lock_screen_picture` | Reserved for the lock screen feature (not active yet). | `false` |

Times can be `90`, `"1:30"` or `"1:02:03.5"`. `//` comments are allowed.

## Build and run

Needs Visual Studio 2022 or later with the **Desktop development with C++** workload and the **C++ CMake tools for Windows** component.

**In Visual Studio:** File > Open > Folder, pick the `WallFlow` folder, choose the `Debug` preset, then Build > Build All.

**From a command prompt:** open the *x64 Native Tools Command Prompt* (Start menu, under Visual Studio), then:

```bat
cd path\to\WallFlow
cmake --preset debug
cmake --build --preset debug
ctest --preset debug
build\debug\wallflow.exe "C:\Videos\clip.mp4"
build\debug\wallflow.exe "C:\Videos\clip.mp4" --start 0:02 --end 0:05
build\debug\wallflow.exe --folder "C:\Videos" --interval 5:00 --shuffle
```

The first configure downloads libmpv (about 32 MB) and nlohmann/json and checks their SHA-256. With no arguments, WallFlow plays what settings.json says. A video or folder on the command line overrides the file for what plays (handy for testing): `--start` and `--end` (seconds, `m:ss` or `h:mm:ss.s`) loop only that part of the video; without them the whole video loops. `--folder` rotates through the videos in a folder (not its subfolders): each one plays for at least `--interval` of playing time (default 5 minutes, paused time does not count) and the switch happens at the end of its current loop. `--shuffle` plays them in random order, each once per round. WallFlow runs in the system tray. Right-click its icon and choose **Quit WallFlow** to stop it and get your normal wallpaper back.

Presets: `debug`, `release`, and `asan` (Debug with AddressSanitizer, which CI also runs). The `debug` and `release` builds link the C++ runtime statically, so the exe runs on PCs without the Visual C++ Redistributable.

A release is built by pushing a tag: `git tag v0.1.0 && git push origin v0.1.0` runs `.github/workflows/release.yml`, which builds, tests, zips `wallflow.exe`, `libmpv-2.dll` and the licence files, and publishes a GitHub Release.

## Layout

```
src/
  main.cpp         the program's entry point
  wallflow/        everything else, built as a library so tests can link it
    desktop_layout   where the wallpaper window must go (pure logic, unit tested)
    coverage         the pause rule: is a real window covering the monitor? (pure logic, unit tested)
    loop_range       checks a loop start/end against the video, parses typed times (unit tested)
    command_line     the command-line arguments (unit tested)
    playlist         folder scan, play order, shuffle without repeats (unit tested)
    settings         settings.json: parse, validate, write (unit tested)
    settings_form    what the settings window's fields mean: times, loops, list rows (unit tested)
    rotation         when to switch and when to preload, on a fake clock in tests (unit tested)
    monitors         the monitor list: display order, stable ids, what changed (unit tested)
    groups           which monitors share a video, and each group's switch timing (unit tested)
    monitor_form     what the Monitors section shows and how an edit changes the settings (unit tested)
    win/             Win32 code: desktop attachment, wallpaper window, tray icon, window
                     events, libmpv player, two-player video engine, folder watcher,
                     settings file, settings window, autostart, theme, app
  wallflow.rc.in   icon and version info for the exe; wallflow.manifest: modern controls
assets/            logo and app icon (tools/make_icon.py builds the .ico from the logo)
docs/              screenshots
tests/             GoogleTest unit tests (the player tests run headless, on CI too)
bench/             loop_bench: measures the pause at a loop point, two-player vs mpv's A-B loop
.github/workflows/ CI (Debug and AddressSanitizer builds); release.yml publishes a zip for a v* tag
```

## How it gets behind the desktop icons

Windows has no official API for this. WallFlow sends Explorer the undocumented message `0x052C`, which makes it create a wallpaper layer behind the icons, then makes its own window a child of the right desktop window:

- **Windows 11 24H2 and later:** a child of `Progman`, placed directly below the icon view (`SHELLDLL_DefView`). `Progman` has no off-screen drawing surface on these versions (`WS_EX_NOREDIRECTIONBITMAP`), so the window is created as a layered window, which gets its own surface.
- **Older versions:** a child of the `WorkerW` window that sits behind the one holding the icons.

The choice is made by a pure function over a snapshot of the window tree, so both layouts are unit tested.

The message's two arguments are undocumented too, and the usual `0, 0` is not enough everywhere: on a laptop with Windows animations turned off, Explorer answered it but created no layer, and WallFlow gave up with "could not find the desktop to draw on". A small diagnostic script showed that `0xD, 1` does create it there, so WallFlow sends both. If attaching still fails, the log (`WALLFLOW_LOG`) records the desktop window layout it saw.

Being attached once is not enough. After the PC woke from sleep, the app was still playing, but the static wallpaper's `WorkerW` sat *above* WallFlow's window inside `Progman`, so the desktop showed the plain picture. Now, on resume, display on, unlock and a Windows wallpaper change, WallFlow checks the order (again 3 s later, in case Explorer reorders after it) and moves its window back below the icons if the `WorkerW` covers it. These events are pushed by Windows, so this adds no polling either. The check ("is a `WorkerW` sibling above ours?") is another pure function over the window snapshot, tested with the real broken layout.

That list of events turned out to be incomplete: with Windows Spotlight as the desktop background, Explorer creates a *new* `WorkerW` on top of WallFlow each time Spotlight changes the picture, and tells no app about it. The trigger was reproduced by invoking the desktop menu's "Next background" item from a script. So WallFlow now also watches for the effect itself: its existing `EVENT_OBJECT_SHOW` hook, which used to ignore child windows, now notices a `WorkerW` shown inside `Progman` and runs the same order check 200 ms later. It costs one class-name lookup per child window shown, and still no polling.

## How it knows when to pause

Nothing is polled. WallFlow subscribes to Windows' accessibility events (`SetWinEventHook`): focus changes, windows shown, hidden, minimized, cloaked, moved or resized. A burst of events (dragging a window sends dozens) is collapsed into one check 200 ms after it ends. The check takes a snapshot of the visible windows and asks a pure, unit-tested function whether one covers the monitor:

- **Covers:** a maximized window on that monitor, or a window as big as the whole monitor (full-screen games and videos).
- **Does not:** the desktop and taskbar, minimized windows, click-through overlays, and *cloaked* windows. Windows 11 keeps suspended apps and some system windows "visible" but undrawn; on the development machine a cloaked Settings app was maximized and a cloaked system window was exactly screen-sized, so without this filter the wallpaper would never play.

Lock/unlock (`WTSRegisterSessionNotification`) and display on/off (`RegisterPowerSettingNotification`) are pushed by Windows the same way.

A wallpaper must also never keep the PC awake. mpv, made for watching films, by default tells Windows "keep the system awake and the display on" while a video plays (`stop-screensaver`), so up to v0.5.5 the display never turned off and the PC never slept on its timer. WallFlow now sets `stop-screensaver=no`. Checked by reading the system-wide execution state (`CallNtPowerInformation(SystemExecutionState)`, no admin needed): "system and display required" with v0.5.5 running, nothing with v0.5.6. Turning the display off then pauses the video (0.00 s CPU in 5 s); after waking and unlocking, it plays on.

## How it loops without a gap

The obvious way to loop part of a video is to seek back to the start at the end (mpv's built-in A-B loop does this). A seek has to decode from the keyframe before the start point, so the picture freezes for a moment at every loop.

WallFlow uses two players instead, each drawing into its own wallpaper window. The two windows are on top of each other, and only one is visible:

1. Player A plays. Player B has already loaded the same video, sought exactly to the loop start, and waits there, paused, in a fully transparent window.
2. At the loop end, A pauses on its last frame (`keep-open`, so the picture never goes black) and mpv reports `eof-reached` as an event.
3. WallFlow starts B, makes B's window opaque, then makes A's transparent. The screen goes from A's last frame straight to B's first.
4. A rewinds to the loop start, invisibly, and becomes the waiting player.

Two details made it reliable:

- **Which "frame ready" belongs to which seek?** mpv's `playback-restart` event doesn't say which command caused it, and one from an earlier seek can still be queued. Each load and seek gets its own reply id, and a restart only counts once mpv has replied to that command.
- **A bad loop range never breaks playback.** A start past the end of the file, or a loop shorter than 0.5 s, falls back to the whole video. That can only be checked once the file is loaded and its length is known.

Folder rotation uses the same swap, with the next video in the waiting player.

**Switching on time.** By default a video is switched when its time is up, even in the middle of a loop: 2 seconds before, the next video is loaded into the waiting player, and a timer swaps it in on time. Whichever comes first, the loop end or the switch, decides what is preloaded, so memory use stays the same: at most two players, the second one only for those 2 seconds. Two exceptions: a switch due less than 1 second after a loop end happens at that loop end (otherwise the loop would restart and the next video would cut in a moment later), and loops of 4 seconds or less switch at a loop end (both of their players stay loaded, and a third would cost another decoder). With **Wait for the loop to end before switching** on, every switch happens at a loop end, so a video can play longer than its time. Measured with an interval of 10 s on 4K videos: on time, every switch came 10.0 s after the last (within 0.03 s, or up to 1 s early at a loop end); waiting for the loop end, they came after 11 to 19 s.

**Next wallpaper (tray menu).** Skipping uses the same seamless swap: the next video of the playlist loads into the waiting player and is swapped in as soon as its first frame is ready (0.05 to 0.26 s after the click, 4K videos). If the next video is already preloaded for a coming switch, that one is used, so the playlist does not jump over a video. The interval starts again for the new video. The item is greyed out when there is nothing to skip to: one video in the folder, **Play only this video**, or a preview.

**The waiting player is only loaded when it is needed.** A loaded 4K player holds a pool of decoded frames, so two loaded players double the memory. Instead, a timer loads the waiting player 2 seconds before the loop end, and after the swap the old player unloads and frees its decoder. Because paused time does not count towards the rotation interval, it is already certain 2 seconds early whether the end restarts the loop or switches to the next video, so the right one is loaded. The timer is stopped while paused and re-armed on resume with the real time left. Loops of 4 seconds or less keep both players loaded: there is no time to unload in between.

## How the settings window works

- **Plain Win32, laid out in code.** No UI framework: the exe stays under 1 MB with no extra DLLs. Every position is written at 96 DPI and scaled with the monitor's DPI, and dragging the window to a monitor with other scaling lays it out again (`WM_DPICHANGED`).
- **Light and dark.** The title bar uses the documented `DWMWA_USE_IMMERSIVE_DARK_MODE`. Buttons, text fields, the list and its scrollbars use the dark theme classes Windows ships for File Explorer (`DarkMode_Explorer`, `DarkMode_CFD`, `DarkMode_ItemsView`). Colours come from answering `WM_CTLCOLOR*`. A standard checkbox ignores the text colour in dark mode, so the switches are owner-drawn (`BS_OWNERDRAW`), and the volume slider is custom-drawn (`NM_CUSTOMDRAW`). A light/dark change arrives as `WM_SETTINGCHANGE` with `"ImmersiveColorSet"`, and the window repaints in the new theme.
- **One path for every change.** The window keeps two copies of the settings: what WallFlow uses now, and what the window shows with your edits. Apply checks the fields and hands the edited copy to the app. The app saves it to settings.json and applies it through the same code as a hand edit, so a new loop or folder still switches seamlessly. The folder watcher then reports that write, but the file matches what is already applied, so nothing happens twice.
- **Smooth switches.** GDI draws curves without anti-aliasing (each pixel is either in or out, so edges look stair-stepped), so the switches and the volume knob are drawn with GDI+ in `SmoothingModeAntiAlias`, which blends edge pixels with the background.
- **The slider repaints fully.** A standard slider repaints only where its knob was and is. Because the track is coloured up to the knob, a jump left the old colour behind, so every change repaints the whole control.
- **The logic is testable.** What a typed time means, when a loop is too short, and how an edit changes the settings live in `settings_form`, with no window, so they are unit tested.
- **Clicks only where the switch is.** An owner-drawn button is clickable over its whole rectangle, so each switch is sized to what it draws: pill, gap, the text's measured width (`GetTextExtentPoint32` in the window's font at its DPI) and room for the focus rectangle. The same constants feed the drawing and the sizing.
- **Tooltips on disabled switches.** The per-video switches are disabled until a video is picked, and a disabled control gets no mouse messages (they go to the window below it). So each has two tooltip tools: the control itself, and its rectangle on the settings window, updated in the layout.
- **Time fields filter input.** A subclass drops typed characters a time cannot contain (`WM_CHAR`) and checks pastes (`WM_PASTE`, which skips `WM_CHAR`). A paste with a wrong character is refused, not filtered: dropping the `.` from `4.5` would paste `45`.
- **A bug found while testing.** Quitting from the tray while the folder picker was open left WallFlow running with no windows. The picker runs its own message loop, which swallowed the `WM_QUIT` that ends the main loop. Now quitting closes the picker (`IFileDialog::Close`), and the main loop also stops on a flag set when the controller window is destroyed, so a swallowed `WM_QUIT` can't leave it waiting forever.

## How multiple monitors work

- **One engine per group.** A group is the monitors with one Video letter. Its engine has one window and one mpv player per monitor (two while switching), each placed on its monitor in real pixels (the process is per-monitor DPI aware, so a 2560x1440 monitor at 125% gets 2560x1440 pixels). Monitors are matched by Windows' device id, which stays the same when a monitor is unplugged and plugged back in.
- **Same video, same frame, without a shared clock.** Each mpv player has its own clock. The players of a group load paused and start in one go, and swap together at a loop end or a switch. A covered monitor pauses alone; when it is uncovered, its player seeks to where the others will be in half a second (an exact seek takes an unknown time, so seeking to "now" always lands behind), waits, and starts when they get there; if the seek was too slow it tries 1, 2, then 4 seconds ahead. Measured: back in step within 17 ms. A screen capture compare of two monitors on one letter differed less than the same monitor half a second later.
- **Spread switching.** Group timers are offset by an equal share of the duration, so with 3 groups the switches never stack up. Measured with a 30 s duration: switches exactly 10.0 s apart; with **Switch all groups at the same time**, within 4 ms of each other.
- **A race with Explorer.** When a monitor is added or removed, Explorer moves its desktop window about 0.35 s *after* Windows reports the change, sometimes in the middle of WallFlow placing its windows, which left a video off-screen. WallFlow now watches the desktop window's position changes for 5 seconds after a display change (event hook, no polling) and puts any misplaced video back.
- **Duplicate mode** (Win+P): Windows reports one screen, so one video plays; back to Extend, every monitor gets its own video again. A bug found in that check: after Extend both monitors briefly showed the same video, because the playlist's first video was handed out without checking it against the video a rebuilt group carried over.
- **One monitor stays the same.** Checked by capturing the settings window of the old and the new version and comparing every pixel (0 differ), and by measuring CPU and memory against the previous release (1.23% vs 1.09% CPU, 509 vs 501 MB, one run each).

## How memory saving mode works

A paused wallpaper uses no CPU and no GPU time, but its memory stays: the decoder keeps its pool of frames. That memory is what a game wants. With **Memory saving mode** on:

- **When.** Once every monitor showing a video has been covered for 60 seconds (a short Alt+Tab or a window maximized for a moment does not count), both of its players are stopped (mpv `stop`). The wallpaper windows are hidden first, so the normal Windows wallpaper is what's underneath.
- **What it frees, measured.** A small test program showed that stopping a paused 4K player frees all of its GPU memory (566 MB to 0); destroying the whole player frees nothing more, so the players are kept. In the app with two 4K videos on two monitors: 695 MB private memory, 339 MB working set and 1,103 MB GPU memory before, 82 MB, 91 MB and 0 MB while unloaded.
- **Coming back.** When the desktop shows again, the video is loaded into the waiting player, still invisible, and swapped in like any loop restart. That takes about 0.55 s (measured 0.54 to 0.58 s), and the normal wallpaper shows in between.
- **Why not show a still picture meanwhile.** I tried it: a screenshot of the loop start from mpv, drawn in the window while the video loads. On an HDR display mpv sends HDR output, so the live video is brighter than the picture (mean red 174 vs 129 in one test) and the swap jumps visibly. Matching them would mean darkening the wallpaper all the time, so the feature stays honest instead: off by default, labelled experimental and not seamless.

## A bug found by a user: the NVIDIA overlay

The first release paused forever on a PC with the NVIDIA app installed. Its GeForce Overlay keeps a screen-sized window open even while the overlay is closed: layered, at opacity 0, and not click-through. The pause rule saw "a window as big as the monitor" and paused. Now a layered window whose opacity (`GetLayeredWindowAttributes`, `LWA_ALPHA`) is 0 never counts as covering the screen. When the overlay is opened with Alt+Z its opacity rises and the wallpaper pauses as it should. A unit test covers both cases.

## A driver bug: corrupted blocks at the bottom

A user's 4K H.264 video showed a band of orange and purple blocks along the bottom of the screen. To find out whether the file or the decoder was at fault, a small libmpv script saved the same frame with each decoder and compared the pictures, pixel by pixel, with software (CPU) decoding:

| Decoder (RTX 3070) | Mean difference, bottom 10% of the frame |
|---|---|
| `d3d11va`, `dxva2` (DirectX video) | 17.5 |
| `nvdec` (NVIDIA CUDA), `vulkan` | 0.0 (identical to software) |

The top 90% was identical for every decoder, so the file is fine: the GPU driver's DirectX decode path gets this stream wrong. Then the real cost of each fix, measured in WallFlow on that video (20 s average):

| Setup | CPU (12 cores) | Private memory | Picture |
|---|---|---|---|
| DirectX `d3d11va`, zero copy (default) | 1.2% | 698 MB | corrupted |
| `vulkan-copy` | 2.7% | 951 MB | correct |
| `nvdec-copy` | 2.4% | 1494 MB | correct |
| Vulkan renderer + Vulkan decoding | 2.1% | 1298 MB | correct |

DirectX stays the default because it is the cheapest and correct for almost every video. A video that shows the bug gets **Compatible decoding**: mpv's `hwdec=vulkan-copy`, passed as a per-file option with `loadfile`, so it applies to that video only and the next one is back on DirectX. Vulkan works on NVIDIA, AMD and Intel (not only NVIDIA like `nvdec`) and needs no change to the renderer. Without Vulkan video support mpv falls back to software decoding, which is slower but also correct.

## How it watches the folder

A background thread waits on `ReadDirectoryChangesW` (overlapped, together with a stop event, so quitting cancels it cleanly). It does not parse what changed: any change posts one message to the UI thread, which rescans the folder 1 second after the last change (copying a file sends many events). New videos join the shuffle round at random places; deleted ones never play again; in order, playback continues after the last video played even if that one was deleted. A video that fails to load is skipped. Deleting the video on screen is a special case: it keeps playing from its open file, but its next loop restart opens the file again and fails, so WallFlow switches to the next video instead of retrying. At most 10 loads in a row may fail; after that it holds the last frame and loads nothing until the folder or the settings change (v0.5.3 retried at once, forever, and kept a CPU core busy; a repro script measured 76 s of CPU in 55 s). The first read is issued in the constructor, before the thread starts, because Windows only records changes from the first call on: a unit test caught a file added right after start being missed.

## Measured so far

Windows 11 build 26300, NVIDIA RTX 3070, 1920x1080 monitor, release build (2026-11-27):

| | Value |
|---|---|
| No video loaded | 42 KB executable, 1.5 MB private memory, 0 ms CPU over 30 s |
| Playing a 4K H.264 video | 0.4% of total CPU (12 logical cores), GPU video decoder 14.9%, GPU 3D 2.1% |
| Paused (4K video loaded, covered by a maximized window) | 31 ms of CPU in 30 s, GPU video decoder 0%, GPU 3D 0% |
| Memory while playing 4K | 177 MB working set, about 345 MB private; mpv with nothing loaded: 19 MB |
| Same video decoded on the CPU instead | 61.5% of one core and 681 MB private: why hardware decoding is on |

Almost all of the memory is the decoder's pool of 4K frames (about 12 MB each). A 1080p video needs about a quarter of that. Memory with the two-player engine, same 4K video (24 s long, looping), private memory sampled every 0.5 s for 42 s:

| | Private memory |
|---|---|
| One player (before the engine) | about 345 MB |
| Both players loaded all the time (first engine version) | 694 MB |
| Waiting player loaded only 2 s before the loop end (now) | 410 MB mean, 348 MB min, 708 MB peak |

The peak lasts the 2-second preload plus about 3 seconds until mpv has freed the old decoder.

**Pause at a loop point**, measured with `bench/loop_bench.exe` (10 loops per video, 4K H.264, GPU decoding, no drawing, so the compositor is not included). Overrun = how much longer a loop took than its length in whole frames, i.e. how long the picture stood still too long:

| Video, loop | Two-player (WallFlow) | mpv A-B loop (one player, seek back) |
|---|---|---|
| 30 fps, 2.0 to 5.0 s | 0.2 ms mean, 0.3 ms max | 43.1 ms mean, 43.5 ms max |
| 30 fps, 1.1 to 4.6 s | 0.3 ms mean, 1.2 ms max | 57.0 ms mean, 58.2 ms max |
| 60 fps, 3.3 to 7.7 s | 13.7 ms mean, 14.5 ms max | 113.9 ms mean, 115.2 ms max |

At 30 fps the seek-back loop freezes the picture for one to two frames at every loop, while the two-player swap is under 2 ms. At 60 fps the two-player swap measured 8 to 14 ms on every loop range tried, still under one frame (16.7 ms); the cause of that delay is not identified yet.

```bat
build\release\loop_bench.exe "C:\Videos\clip.mp4" 2 5 10
```

## Troubleshooting

Set `WALLFLOW_LOG` to a file path before starting WallFlow and it logs what it does there, with timestamps (attached, paused and why, playing). Set `WALLFLOW_MPV_LOG` and mpv writes its own detailed log (which decoder was used, whether hardware decoding worked, errors).

## Roadmap

- [x] Project skeleton: CMake presets, unit tests, CI
- [x] A window behind the desktop icons, tray icon, survives an Explorer restart
- [x] Play one video with hardware decoding (libmpv)
- [x] Pause when a maximized or full-screen window covers the screen, while locked, and while the display is off
- [x] Two-player engine: loop between a start and end point with no visible gap
- [x] Rotate through a folder of videos with seamless switches, watch the folder for changes
- [x] Settings file applied live, audio settings, start with Windows, app icon, release zip
- [x] Settings window (follows the Windows light/dark theme live)
- [x] Preview a video before applying; per-video compatible decoding for GPU driver bugs
- [x] Play only one video; live volume and mute
- [x] Several monitors: own or shared video per monitor, per-monitor pause, spread or shared switch timing
- [x] Memory saving mode: unload the video while covered for a minute (experimental)
- [ ] Lock screen picture that matches the wallpaper
- [ ] Measured results: memory, CPU and GPU use, switch gap

## License

WallFlow is licensed under the [GNU General Public License v3.0](LICENSE). It uses [libmpv](https://mpv.io/), whose Windows builds include FFmpeg compiled with GPL components, so the combined program is GPLv3. [THIRD_PARTY.md](THIRD_PARTY.md) lists every component, its licence and where to get its exact source.

The dark tray menu uses two functions that `uxtheme.dll` exports only by number (#135 and #136). They are undocumented; if a future Windows removes them, the menu simply stays light.
