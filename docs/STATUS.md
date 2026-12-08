# Status and next steps

## Where we are
The original X68000 program SZ2.X (v1.10) runs on Musashi (68000) inside a host that emulates the hardware, Human68k and IOCS.
Tested on a PC (Linux, headless): boots, attract mode runs, video composited correctly, audio generated, about 40x real time (20000-frame run: alive, no crash).
A native PC build (SDL2 + GL 3.3 core via llvmpipe) runs paced by a frame clock: 60 fps in the default Game speed 60 Hz mode (one emulated frame per refresh, music and sound effects at normal speed), or 55.56 fps in Original mode.

Two versions in one .nro, picked at start-up (the choice is remembered; each has its own settings file):
- X68000: MCDRV music on the emulated YM2151, 32 sprites per raster line as the real hardware. Starts at 60 Hz like the other version; Game speed Original (55.56 Hz, the machine's own rate) is in the menu.
- Windows-style: 60 Hz, the game's .MDX songs played with MXDRV + X68Sound (portable_mdx, the library the Windows v1.10 build uses), no sprite line limit. Same SZ2.X game code; all three settings can be changed in the menu of either version.
The Windows build's own extras (replay files, replay utility, joystick assignment menu) are not reproduced.

Start-up data check: every start with an existing `CRS68K` folder made from the disk image compares it with `CH68_110.xdf` (if still present) and rewrites only missing or different files; `SCORE.DAT` / `DEMO.REP` (written by the game) are only restored when missing or cut short. Without the image the folder is checked against `CRS68K/manifest.crc` (CRC-32 + size per file, written at extraction) and a damaged folder stops start-up with a message. PC: 229 files checked in ~40 ms; Switch time unmeasured (logged as `[prep] checked N files ... in X ms`).

Stats overlay (menu > Stats overlay): an FPS panel (now / avg / min / max) and a stats panel (emulation ms, frame ms, refresh Hz, audio queue, underruns, audio rate, audio worker, raster bands, sprites per line, sprite lines cut by the limit, current song, frame number, version/speed). Each panel: Off / Top / Bottom, horizontal (wrapped) or vertical, each figure on/off; both on one edge stack. Menu text Small (default) / Large.

Frontend features (all checked on a PC under Mesa llvmpipe and, where possible, by tests; none run on a Switch):
- Pause menu (ZL, ZR or L+R) with settings file; display: aspect 4:3 / 1:1 square / 16:9 stretch, scale fit / integer, nearest / bilinear / sharp bilinear, scanlines, brightness, contrast, gamma, overscan crop, CRT mask; audio latency (Low / Normal / Safe), rapid fire, button layout (default / swapped / wide), volume, ADPCM level, linear or cubic resampler; game speed (60 Hz / Original); FPS counter (FPS, avg, min, max, emulation ms, frame ms, refresh Hz); debug log. + = START (pause), - = SELECT.
- Hold R3 = 4x fast-forward, L3 = half-speed slow motion (both silent). PC: Tab / F6.
- Start-up fast-forward: SZ2.X unpacks `assets.tgz` with its own emulated code (about 2390 frames); the app runs that unpaced behind a LOADING screen (0.5-1.5 s on a PC) with CPU boost on the Switch.
- Audio synthesis (ymfm YM2151 + ADPCM) runs on a worker thread; the Switch build pins it to a core other than the game thread's. Output is byte-identical to the single-threaded path (checked on a 3500-frame capture).
- Focus handling (Switch): HOME menu / sleep / applet in front pauses emulation and audio and resumes without catch-up.
- Logging: lines go to a ring buffer and a low-priority writer thread; one file per run, `logs/N.log`.
- On-console disk preparation from `CH68_110.xdf`.

Not done / not tested: nothing has run on a Switch. The last green `build-switch` run was before the menu, disk-preparation, threading, focus, boost and option work; the Switch-only code paths (core pinning, `appletSetCpuBoostMode`, focus state, `svcSetThreadCoreMask`) have never been compiled. Input has never been exercised in-game, BGM/SFX are not compared against the real game, performance on the console is unmeasured.

## Layout
- `CMakeLists.txt`  PC + Switch (Switch.cmake) build; targets `chorensha`, `x68test`, `chorensha_nro`. Switch branch: C++ link language, trailing `-lm`, `--wrap` of thrd_create/pthread_create.
- `port/x68core.c/.h`  Musashi host: memory map, MFP/CRTC/OPM timing, raster/V-DISP/OPM IRQs, DOS (line-F) and IOCS emulation, per-raster-band video snapshots (incl. VC R2 and EB0808), joystick via IOCS $3B.
- `port/x68video.c`  software compositor: GVRAM 16-colour pages (R12-R19 scroll), sprites, text; layer order from VC R1; layer on/off from VC R2 and EB0808 bit 9 (sprites); per raster band.
- `port/x68audio.cpp`  ymfm YM2151 + OKI ADPCM voice. The CPU thread only queues commands (register writes, render-to-clock, ADPCM start); a worker thread (`X68_AUDIO_THREAD=0` disables it) runs ymfm and fills the FIFO; `aud_read` resamples 62500 Hz -> 48000 (linear or Catmull-Rom). When an ADPCM voice ends or is cut off by the next one, its last level decays over ~3 ms instead of dropping to 0 (removes a click of up to ~-19 dBFS); a soft limiter above -2.5 dBFS keeps raised ADPCM levels (up to 300 %) from clipping. `_ADPCMSNS` waits for the worker only while a voice may be playing.
- `port/main_port.c`  frontend: SDL2 window/keys/pad on PC; libnx pad + EGL (mesa, GL 3.3 core) on Switch, `__wrap_thrd_create/__wrap_pthread_create` for mesa threads; SDL2 audio only; audio-queue pacing (1 frame per vsync if no audio device). GPU: one shader does scaling, nearest/bilinear/sharp-bilinear and scanlines; a second pass blends the menu overlay. `app_step()` is the shared per-frame logic (menu, pause, pacing, log stats, draw).
- `port/menu.c/.h`  in-game menu (+ / - / L+R, scrolling list), settings file (`settings.ini`), asynchronous debug log (`log_printf`, ring buffer + writer thread, `log_open_numbered`), 640x360 text overlay (font8x8, public domain).
- `port/x68test.c`  headless runner: `x68test gamedir frames dump_every prefix [wav]` writes PPM frames. Env: `X68_INPUT="from-to:bits,..."` (joystick bits per frame range), `X68_SPLIMIT=n`, `X68_BGM_MDX=1`, `X68_OUTWAV=path` (mixed 48 kHz output, MDX included).
- `third_party/portable_mdx`  MXDRV + X68Sound (Apache-2.0, see its readme.md; upstream commit in VERSION.txt), used for the MDX music setting.
- `build_core.sh`  gcc-only build of `x68test`. `tools/xdf_extract.py`  PC extractor for an X68000 2HD .xdf image (Python 3 only): extracts the disk and unpacks the disk's `CRS68K/assets.tgz` (XSP_DAT, PCM_DAT) into `CRS68K`, keeping the archive; `-l` lists.
- `port/xdfprep.c/.h`, `port/puff.c/.h`  the same extraction inside the app (FAT12 reader + gzip/tar unpacker with CRC check, bounds- and path-checked). First launch with `CH68_110.xdf` next to the .nro builds `CRS68K` automatically. Output is byte-identical to the Python tool (229 files); 300 + 120 randomly corrupted or truncated images under ASan/UBSan: no crash, all damaged ones rejected with a message.
- `.github/workflows/build-switch.yml`  manual workflow: builds `chorensha.nro` in the `devkitpro/devkita64` image and uploads it as an artifact.
- Game data goes in `sd:/switch/chorensha/CRS68K/` (see README-switch.md).

## Done
- Input: BITSNS is only an additive keyboard alternative to JOYGET; the Switch pad through JOYGET covers everything. No BITSNS mapping needed.
- VC R2 on/off (text TON, sprites SON, graphic pages GS3-0) via boot value + IOCS $90/$C1/$C2.
- IOCS $CA (BGCTRLST) updates EB0808; $CE (BGTEXTGT) reads the BG data area (untested, never called in the attract run).
- BG layers: the game turns BG0/BG1 off and never writes BG scroll; tile rendering is not implemented.
- Raster IRQ fix: `run_frame_inner` decided once per slice whether a raster IRQ was due, from CRTC R9 and MFP IER at slice start. XSP parks R9 at 1023 after its raster handler and the next vblank handler re-programs it mid-slice, so every second frame had no raster IRQ. `wr_io` now calls `m68k_end_timeslice()` on writes to R9 (E80012-13) and MFP IER/IMR (E88007-09). Frames 2001-2400 of the attract run: raster IRQ in 201/400 frames before, 399/399 after.
- EB0808 bit 9 is applied per band in `render_rows`: sprites are off in the top band (before the raster at line R9) and on after it. 200 frames sampled every 100 over 20000 frames are byte-identical with and without applying it.

- Accuracy pass with the developer's reference repos (XSP 2.04 source, FTX, portable_mdx), 2026-12-08:
  - MFP: a pending interrupt is delivered only while its IMR bit is set (raster IMRA bit 6, V-DISP IMRB bit 6, FM IMRB bit 3); IMR writes end the timeslice. Before, an OPM Timer IRQ held over XSP's vsync handler ran MCDRV for ~120 lines and made XSP's raster IRQs late (4 of 8000 attract frames, 2 with sprite bands skipped); now 0, max latency 1 line.
  - Frame timing: the emulated frame starts at R7 (V-DISP falls, vblank IRQ), raster R9 is timed from there, and GPIP V-DISP follows the same raster count. Before, vblank came at raster 0, ~15 lines later than the hardware.
  - Sprites: at most 32 per raster line, lowest numbers first, off-screen ones on the line counted (XEiJ's rule, checked there on a real X68030); setting "Sprite limit". In 12000 attract frames 883 frames have rows with more than 32 (up to 56).
  - XSP doubler check: no sprite that is visible across a band boundary is replaced at that boundary (0 in 9613 frames, XSP modes 1, 2 and 3).
  - IOCS VPAGE ($B2) and HOME ($B3) implemented. The game hides the graphic pages with VPAGE(0) on the title/ranking screens and shows them with VPAGE(3) when play starts; before, stale GVRAM showed for a few frames.
  - DOS: `_CREATE`, `_OPEN` write modes, `_WRITE` to files, `_DELETE`, `_CHMOD` (read). High scores and the configure menu's INIT SCORE DATA are saved to `ETC_DAT/SCORE.DAT` (checked: INIT SCORE DATA rewrites the file).
  - Game data check: the disk image's sha256 matches the official one; 197 files are byte-identical to the Windows v1.10 data (3 differ there: bg_pcg.sp, demo.rep, sz_text.pcg); every file the game opens in a 8000-frame run is found.
  - MCDRV hook: trap #4 d0 = 2 (play), 5 (stop), $14 (fade); the song is found from the address the game loaded the .MDC to, and the .MDX next to it on the disk is played in MDX mode.

## Known gaps, in priority order
1. START = left+right and SELECT = up+down via JOYGET are from the notes, unverified in-game.
2. CRTMOD does not program the CRTC (the game writes its own values); VC R1 order decode is from memory plus the game's value 0x12E4, unverified. G_CLR_ON does not clear GVRAM or set palette; $B1, $B4, $B5, $BA are no-ops.
3. Raster bands: state is captured at each raster IRQ (state before handler = end of previous band). Row = (line - R6)/2. Raster IRQs now fire every frame; only the attract run was compared.
4. The attract screen shows the ranking table with long scrolling names overlapping the SCORE column. Judged real; confirm against the original.
5. Speed: about 2300 frames/s on a desktop; Switch unmeasured. Hot path is `instr_hook`.
6. GPU: composition is on the CPU (256x256); the GPU scales, filters, adds scanlines and blends the menu. Moving the palette lookup/compositing to shaders is not done.
7. Dock/undock: window size is picked once at start (1280x720 or 1920x1080).
8. Optional: MP3 BGM instead of MCDRV.

## Accuracy checks to run
Compare against the original (title/attract timing, sprite positions per stage, score digits, text palettes, sound effects, BGM tempo, input response, frame rate: 31 kHz mode, 567 lines = about 55.5 Hz).
For video changes: dump `x68test gamedir 20000 100 prefix` before and after and compare the PPMs byte for byte.

## Play-test guide (what to look at and what to send back)
Files: `sd:/switch/chorensha/` holds `chorensha.nro`, `CH68_110.xdf` (first run only), `CRS68K/` (made on first run), `launcher.ini` (last version picked), `settings_x68000.ini` / `settings_windows.ini` (one per version; the old `settings.ini` is only read for the debug-log switch before the version is picked), and `logs/1.log`, `2.log`, ... (one per run, never overwritten, nothing prunes them).
Send the newest log. A clean run ends with `[exit] clean shutdown`; if it is missing the run crashed, hung or the console was powered off. The last 200 ms before a hard crash may be missing.

Log lines:
- `[boot] Cho Ren Sha 68k, docked=N` start, `[gl] surface WxH`, `[audio] open|FAILED`, `[data]` / `[prep]` (disk extraction), `[init] x68_init = 0` (non-zero = failed).
- `[log] writer: allowed core mask 0x.., game thread on core N, writer -> core M` and `[audio] worker: ...` : which cores the process may use and where the helper threads went. rc=0x0 means the call worked; `core M = -1` means no pin (mask not readable or no other core).
- `[boost] cpu boost on|off (rc=0x..)`: non-zero rc on the console means the boost call failed (it needs firmware 7.0.0+).
- `[boot] start-up finished after ~2386 frames, X s`: how long the start-up unpack took on the console.
- `[perf]` every second: `step_avg/step_max` (whole frame step incl. emulation, compositing and draw submit), `gfx_avg/gfx_max` (CPU time to submit the draw only; excludes GPU time and the vsync wait in the swap), `audio_worker_avg/max` (worker busy ms per frame), `audio_cmdq_max` (deepest audio command queue; the cap is 2048).
- `[stat]` every second: `fps` (~60 in 60 Hz mode, ~55.5 in Original mode), `emu_avg/emu_max` (68000 emulation + audio pump per frame), `audio_underruns` (crackle events), `audio_q` (queued audio frames at 48 kHz; target 1200/2400/4000 for Low/Normal/Safe), `drc` (audio output rate after drift correction, 48000 +-0.6 %), `bands` (raster bands per frame), `pace=a/b/c/d` (screen refreshes in the last second that ran 0/1/2/3 emulated frames; 60 Hz mode should be almost all b), `vsync` (measured refresh period). `[audio] queue ran dry, refilling` marks an audio dropout.
- `[boot] version: X68000|Windows-style`; `[mdx] MXDRV_Start(48000 Hz) = 0`; `[bgm] play <MDC> -> <MDX path>` / `stop` / `fade n` for each music command the game sends; `[mdx] play <path>` when the MDX player starts a song.
- `[in] xxx` every button change as X68 bits (check START = left+right and SELECT = up+down actually work in the game), `[menu]`, `[focus] lost|regained`, `[speed] ...`, `[game] ended after N frames`.
Budget for judging: one frame is about 18 ms. Estimates only (not measured on a console): the emulation thread about 2-3 ms and the audio worker about 3-4 ms per frame on a 1020 MHz A57.

Checks worth doing: does it boot and show the title/attract; does the picture match the PC build; is audio clean at Normal latency, then at Low; do START (+, pause) / SELECT (-; + and - held = give up?) / shots / rapid fire / swapped buttons behave; is scrolling smooth in 60 Hz mode; do music and sound effects keep their normal speed; fast-forward (R3) and slow motion (L3); HOME menu and sleep, then resume; docked vs handheld (the window size is picked once at launch, so launch it in the mode you want to test); does the menu scroll and save; `[perf]` numbers.

## Ideas not done
Dock/undock re-size at run time, save states / rewind / run-ahead, rumble, TATE rotation, re-extract option in the menu, MP3 BGM, a log-pruning option, moving compositing off the main thread (only if `step_avg` shows it is needed). The compositor draws all 128 sprites with no per-line limit, so any flicker comes from the game itself (not investigated).
