# Working notes

Personal project. Version: v1.10 only.

## Approach
Run the original X68000 binary (`SZ2.X`) on a Musashi 68000 core, with the X68000 hardware and Human68k/IOCS emulated by a small host. Same architecture as the Amiga port (apolkosnik/chorensha).

## Input findings (measured on a 20000-frame headless attract run + disassembly of SZ2.X)
- IOCS BITSNS ($04) is called from one wrapper only; groups polled: 14 (~every frame), 0 (~half the frames), 7 (~40%), 2 (~4%).
- Keyboard is only an additive alternative to JOYGET ($3B): group 7 bits 3-6 -> cursor keys (if 0, joystick value is used); group 14 bits 0/1 -> fire bits; group 0 bit 1 -> START (joystick left+right otherwise); group 2 bit 0 -> SELECT (joystick up+down otherwise). START/SELECT paths are gated by a flag at text-relative $4A10E.
- So the joystick path alone covers all game input; BITSNS returns 0. START/SELECT via JOYGET still unverified in actual play.
- ETC_DAT/DEMO.REP (1600 bytes) is the attract replay; not decoded.

## Video findings (20000-frame attract run)
- IOCS numbers (from the Atari port): $90 G_CLR_ON, $B2 VPAGE, $B3 HOME, $C1 SP_ON, $C2 SP_OFF, $CA BGCTRLST, $CE BGTEXTGT. The game calls $90, $C1, $CA twice at frame ~2382 and never SP_OFF.
- VC R2 (E82600): never written directly by the game; layer on/off only through those IOCS calls. Bits: 6 SON, 5 TON, 4 GS4, 3-0 GS3-0. Implemented: boot value TON only; $90 sets GS3-0, $C1/$C2 set/clear SON.
- BG: BGCTRLST is called for BG0 and BG1 with d3=0 (off); EB0800-0806 are never written; EB0808 low byte ends as $12. BG tile rendering is not implemented. BGTEXTGT ($CE) reads EBC000 + area*0x2000 + (y*64+x)*2 (register order unverified, never called in the attract run).
- EB0808 bit 9 (sprite/BG display on): XSP clears it at every vblank (`bclr #1,$EB0808`) and a raster IRQ (`sp_disp_on`, 36+ lines in) sets it again. It looked missing in ~40% of frames; cause was the frame scheduler (see STATUS.md, raster IRQ fix). Now applied per band.

## Local test method (no Switch toolchain needed)
- `build_core.sh` builds `x68test` with gcc/g++. Musashi's generated `m68kops.c/.h` are checked in (force-added: upstream's `.gitignore` ignores them).
- Static checks done without devkitPro: aarch64 cross compile with `zig cc` against the real libnx/SDL2/EGL headers (musl stands in for newlib; a shim `sys/lock.h` is needed for libnx's mutex.h), CMake Switch branch configured with a fake DEVKITPRO. Not covered: real newlib/devkitA64 link, mesa runtime context creation, hardware behaviour.
- Fixes from those checks: `__wrap_thrd_create` / `__wrap_pthread_create` added (CMake passes `--wrap`); `LINKER_LANGUAGE CXX` and trailing `-lm` for the Switch target (m68kcpu.c uses sin/cos); no-audio pacing = 1 frame per vsync.
- Instrumenting without touching the port: copy `x68core.c`, patch `wr_io` / the IOCS switch to log, build `x68test` from the copy.

## Ideas (not decided)
- MP3 music instead of live YM2151: pre-render each BGM song once (MCDRV + ymfm), encode, play with dr_mp3/minimp3. Live ymfm is already cheap, so optional.
- Display path: EGL + desktop GL 3.3 core via mesa-switch (danfromtico/mesa-switch); plain libnx framebuffer is the fallback.

## References
- apolkosnik/chorensha (Amiga port: I/O map, annotated sz2.s, XSP sprite library source, MCDRV render tools)
- AnimaInCorpore/chorensha (Atari Falcon port)
- sidecartridge/md-chorensha (Atari ST)

## Frontend test method (PC, no display needed)
`SDL_AUDIODRIVER=nonexistent xvfb-run -a ./chorensha CRS68K` with env hooks: `X68_MAXFRAMES=N` stops after N frames, `X68_SHOT=file.ppm` writes the window contents (overlay included), `X68_MENU=N` opens the menu at frame N, `X68_WINW/X68_WINH` set the window size. The game screen stays black until frame ~2382 (VC R2 gating), so use N >= 2800 for a visible picture. Settings come from `chorensha_settings.ini` in the working directory.

## Game data
- The v1.10 disk (`CH68_110.xdf`, 1261568 bytes) holds `CRS68K/` with SZ2.X, MCDRV068.x, BGM_DAT, ETC_DAT, DOC and `assets.tgz` (185 files: XSP_DAT, PCM_DAT contents). Total 229 files once unpacked.
- SZ2.X opens `assets.tgz` right after start-up (seen with strace). With the archive absent the screen stays black and the game never loads BGM, even when XSP_DAT/PCM_DAT are already unpacked. Keep the archive next to the unpacked folders.

## Start-up, audio thread, logging, options (2026-12)
- Start-up cost: from `x68_init` to the first visible frame is ~2386 emulated frames (SZ2.X inflates `assets.tgz`). `x68_display_ready()` is `(ram[0xE82601] & 0x4F) != 0` (VC R2 SON/TON/GS set by the game's `_G_CLR_ON` / `_SP_ON`). Callgrind: ~2.7 M x86 instructions per frame during start-up, ~4.4 M per frame in the attract demo (ymfm ~60 %, 68000 core + memory + hooks ~25 %).
- Audio worker design: the CPU thread stamps each OPM register write and each frame end with a sample index; the worker produces exactly the samples the single-threaded code would. Checked: identical WAV (3500 frames) with the worker on and off; ThreadSanitizer on the headless runner reported nothing. Threading builds need `-pthread`; on Switch the `--wrap` of pthread_create gives the helper threads 4 MiB stacks.
- Log design: `log_printf` formats into a stack buffer and copies it into a 64 KiB ring under a mutex; a writer thread flushes every 200 ms. A full ring drops the line and reports the count. `log_start()` must be called after stderr is redirected.
- Fast-forward runs 4 frames per vsync with the audio discarded; slow motion runs one frame per 2/55.5 s (timed, not vsync-based) with the audio discarded. Rapid fire pulses on `(frames >> 1) & 1` (~14 Hz). Layout and rapid fire are applied in `app_step` after the button mask is built.
- Picture options are uniforms of one fragment shader (`adj` = brightness, contrast, 1/gamma, crop fraction; `msk` = mask strength). Crop zooms the texture coordinates, so exact integer scaling is lost while it is on.
- Test hooks added (PC only): `X68_TEST_FOCUS=N` (lose focus at frame N for 30 loop turns), `X68_TEST_SPEED=1|2` (force fast-forward / slow motion after frame 2600), `X68_LOGDIR=dir` (numbered logs on PC), `X68_AUDIO_THREAD=0`.
- Run `Xvfb` inside the same shell command as the test: background processes did not survive between tool calls in the dev environment.
