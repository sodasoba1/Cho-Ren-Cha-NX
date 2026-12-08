# Cho Ren Sha 68k for Switch (v1.10): how to use

Runs the original X68000 program (SZ2.X) on a 68000 emulator (Musashi) with the X68000 hardware, Human68k and IOCS
emulated by the host. Video is composited at 256x256 and drawn through OpenGL (mesa EGL), audio is YM2151 (ymfm) plus ADPCM, or the
`.MDX` songs through MXDRV + X68Sound in the Windows-style version.
You must supply the game files yourself; they are not part of this repository.

## Install
You need `chorensha.nro` and the v1.10 disk image `CH68_110.xdf` (not included; use v1.10 only).

1. Get `chorensha.nro`: run the `build-switch` workflow (Actions tab, "Run workflow") and download the `chorensha-nro` artifact, or build it yourself (below).
2. Put both files on the SD card:

       sd:/switch/chorensha/chorensha.nro
       sd:/switch/chorensha/CH68_110.xdf

3. Start the Homebrew Menu and launch "Cho Ren Sha 68k". (Launching from a game, with R held, gives homebrew full memory; launching through the Album applet is limited.)

Keep `CH68_110.xdf` on the SD card: it is also used to check and repair the game folder on every start (see below).

On the first launch the app prepares the game data itself: it shows "PREPARING GAME DATA" for a few seconds while it unpacks the disk image into `sd:/switch/chorensha/CRS68K/` (the disk's `assets.tgz` is unpacked as well and kept, because the game opens it at start-up), then starts the game. Any `.xdf` in that folder is used; the disk must contain `CRS68K/SZ2.X`.

Every later launch shows "CHECKING GAME DATA" for a moment:
- with the `.xdf` present, each file in `CRS68K` is compared with the disk image and any missing or changed file is rewritten (the log says which);
- without it, the folder is checked against `CRS68K/manifest.crc` (written at extraction); if anything is missing or changed the app stops with "GAME DATA DAMAGED" and asks for the `.xdf`.
`ETC_DAT/SCORE.DAT` (high scores, saved by the game) and `ETC_DAT/DEMO.REP` are kept as they are, and only restored when missing or cut short.

Screens you may see instead: "GAME DATA NOT FOUND" (no `.xdf` and no `CRS68K` folder), "DISK IMAGE ERROR" with a reason (wrong or damaged image), "GAME DATA INCOMPLETE", "GAME DATA DAMAGED". Press + to leave. To redo the preparation, delete the `CRS68K` folder and launch again.

Alternative without the Switch doing the work: extract on a PC with the included tool (needs only Python 3) and copy the folder to the SD card:

    python3 tools/xdf_extract.py CH68_110.xdf extracted        (Windows: py tools\xdf_extract.py CH68_110.xdf extracted)

then copy `extracted/CRS68K` (229 files, including `assets.tgz`) to `sd:/switch/chorensha/CRS68K`. `-l` only lists the disk. The PC build of the port does the same preparation when `CH68_110.xdf` is in the current folder.

## Choosing the version
After the data check a SELECT VERSION screen appears (D-pad to choose, A to start). The last choice is preselected next time.

| | X68000 | Windows-style |
|---|---|---|
| Music | MCDRV on the emulated YM2151 (the X68000 sound) | the same songs from the disk's `.MDX` files, played with MXDRV + X68Sound like the Windows v1.10 build |
| Sprites | at most 32 per line, as the real hardware (extra ones on a line are not shown) | no limit |
| Game speed | 60 Hz | 60 Hz |

Each version has its own settings file, and all three of these can be changed in the menu of either version. Game logic is the same `SZ2.X` in both; the Windows build's replay files, replay utility and joystick assignment menu are not included.

## Controls
In game:

| Switch | Action |
|---|---|
| D-pad / left stick | move |
| A | shot (trigger A) |
| B | trigger B |
| + | START (pause; sent to the game as left+right) |
| - | SELECT (sent as up+down; hold + and - to give up) |
| ZL or ZR (or L + R) | open / close the menu |

START and SELECT are unverified in actual play. The pause / give-up functions are as described for the Windows version; the X68000 version's behaviour is not confirmed.

While playing: hold **R3** (right stick click) for 4x fast-forward and **L3** for half-speed slow motion; both are silent. (PC: Tab / F6.)

## In-game menu (ZL, ZR or L + R)
The game is paused while the menu is open (audio stops too). D-pad up/down selects, left/right (or A) changes a value, B, ZL, ZR or L+R closes it.
Settings are saved when the menu closes and on quit, in `sd:/switch/chorensha/settings_x68000.ini` or `settings_windows.ini` (one per version; `launcher.ini` keeps the last version picked).

| Item | Values |
|---|---|
| Resume | close the menu |
| Aspect | **4:3 CRT** (the original monitor shape), **1:1 square** (square pixels), **16:9 stretch** (fill the screen; Scale does not apply) |
| Scale | **Fit** (as large as the screen allows), **Integer** (largest whole multiple of 256 lines that fits: 2x = 512 lines at 720p, 4x = 1024 at 1080p) |
| Filter | **Nearest** (hard pixels), **Bilinear** (smooth), **Sharp** (sharp bilinear: crisp pixels with only the edges blended; best at non-integer scales) |
| Scanlines | Off / Light / Medium / Strong (darkens the gaps between source lines; looks best at 2x or larger) |
| Brightness / Contrast / Gamma | five steps each (middle = unchanged), applied in the shader |
| Crop | cuts 4 / 8 / 16 px from every edge and zooms in (hides overscan; breaks exact integer scaling) |
| CRT mask | Off / Light / Strong: aperture-grille stripes (looks best at 3x or larger) |
| Audio latency | **Low** (~25 ms) / **Normal** (~50 ms) / **Safe** (~83 ms) of queued audio; Low reacts faster but may crackle on a slow moment |
| Rapid fire | Off / Shot A / Shot B / A + B: while held, the button pulses (~14 Hz) |
| Buttons | **Default** (A = shot A, B = shot B), **A/B swapped**, **Wide** (adds X to shot A and Y to shot B) |
| Volume | 0 to 10 |
| ADPCM level | sound-effect (ADPCM) level, 25 to 300 % (the FM music is unchanged); a soft limiter stops clipping at high settings |
| Resampler | Linear, or Cubic (keeps more high frequencies when converting 62.5 kHz to 48 kHz) |
| Game speed | **60 Hz** (default; one game frame per screen refresh, smooth scrolling, as the Windows version; the game runs about 8 % faster than on the X68000; music keeps its normal speed and pitch) or **Original** (the X68000's 55.6 Hz; one refresh in 13 repeats a frame) |
| Sprite limit | **32/line** (the hardware's limit: the lowest-numbered sprites on a line are shown, the rest are not) or **Off** |
| Music | **MCDRV (X68)** (the original driver on the emulated YM2151) or **MDX (Win)** (the `.MDX` songs through MXDRV + X68Sound); switching mid-song restarts the song |
| Stats overlay > | opens a second page, see below |
| Menu text | **Small** (default) or **Large** |
| Debug log | on / off (see below) |
| Quit | press A twice; saves settings and shuts down cleanly |

Stats overlay page (B goes back): two panels, each **Off / Top / Bottom**, laid out **Horizontal** (figures side by side, wrapped) or **Vertical** (one per line), with every figure switchable on or off. When both are on the same edge they stack.
- FPS counter: FPS now, average, min, max (min/max of 1-second windows since the menu was last closed).
- Stats panel: emulation ms (avg, max), whole frame ms, screen refresh Hz, queued audio (ms), audio underruns, audio output rate, audio worker ms, raster bands per frame, most sprites on one line, sprite lines cut by the limit, current song, frame number, version and speed.

Notes: the picture is rendered at the original 256x256, so there is no higher internal resolution; the options above only change how it is scaled and filtered on the GPU. Window size is picked at start-up (1280x720 handheld, 1920x1080 docked); switch dock state before launching.

## Debug log
With "Debug log" on (the default for now) a log is written to `sd:/switch/chorensha/logs/N.log` (N = first unused number: `1.log`, `2.log`, ...), one file per run, never overwritten. Delete old ones by hand when the card fills up. It contains:
- start-up: GL renderer, surface size, audio open, game data path, `x68_init` result (0 = ok);
- `[in]` the pressed buttons whenever they change (X68 bits: 001 up, 002 down, 004 left, 008 right, 020 A, 040 B, 100 START, 200 SELECT), useful to check START/SELECT;
- `[stat]` once per second: emulated fps, average and worst emulation time per frame, audio underruns, queued audio, raster bands in the last frame;
- `[prep]` the start-up data check (files checked, repaired or bad, time taken), `[boot] version: ...`, `[bgm]` / `[mdx]` music commands and songs started;
- `[menu]` setting changes, `[game]` if the game ends, `[exit]` on a clean shutdown.

If the app crashes or hangs, send the newest `N.log`; the last line shows how far it got. If `[exit]` is missing the shutdown was not clean. With Atmosphère, also send any file in `sd:/atmosphere/crash_reports/` from that time.

## Build
PC (native, needs SDL2 and OpenGL 3.3):

    cmake -S . -B build && cmake --build build -j
    ./build/chorensha path/to/CRS68K

On the PC, Esc or F10 opens the menu (arrows, Enter/Z = A, X/Backspace = back), Z/X fire, Enter START, right Shift SELECT.
Settings go to `chorensha_settings_x68000.ini` / `chorensha_settings_windows.ini` in the current folder; the version comes from `X68_VERSION` (0 X68000, 1 Windows-style), otherwise the last one used.

Third-party code: Musashi (MIT-style), ymfm (BSD-3), portable_mdx (Apache-2.0), puff.c inflate by Mark Adler (zlib licence), font8x8 (public domain).

Switch (CI): run the `build-switch` workflow from the Actions tab; the `.nro` is the `chorensha-nro` artifact.

Switch (local):

    docker run --rm -v "$PWD:/src" -w /src devkitpro/devkita64 bash -c \
      "dkp-pacman -Sy --needed --noconfirm switch-sdl2 switch-mesa switch-libdrm_nouveau && \
       cmake -S . -B build-nx -DCMAKE_TOOLCHAIN_FILE=\$DEVKITPRO/cmake/Switch.cmake && cmake --build build-nx --target chorensha_nro"
