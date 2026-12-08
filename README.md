# Cho Ren Sha 68k for Switch (work in progress)

Homebrew port of the Sharp X68000 shooter Cho Ren Sha 68k (v1.10). The original program (`SZ2.X`) runs unmodified on a Musashi 68000 core; the X68000 hardware (CRTC, video controller, sprites, MFP, YM2151, ADPCM) and Human68k/IOCS are emulated by a small host in `port/`.

The game files are not included and must be supplied by the user.

One `.nro`, two versions picked at start-up:
- **X68000**: the game's own MCDRV music on the emulated YM2151, at most 32 sprites per line as on the real hardware.
- **Windows-style**: the game's `.MDX` songs played with MXDRV + X68Sound (portable_mdx, the player the Windows v1.10 build uses), no sprite line limit.

Both run the same unmodified `SZ2.X`. The Windows build's own extras (replay files and utility, joystick assignment menu) are not reproduced.

- Build and SD layout: [README-switch.md](README-switch.md)
- Status, known gaps, next steps: [docs/STATUS.md](docs/STATUS.md)
- Technical findings and test method: [docs/NOTES.md](docs/NOTES.md)

Status: runs on the Switch (earlier builds hardware-tested); the two-version build is in testing. The CI workflow (`build-switch`, manual trigger) builds the `.nro` with devkitA64.

Licence: the port's own code is MIT (see [LICENSE](LICENSE)). Third-party code keeps its own licence: Musashi, SoftFloat, ymfm, portable_mdx (MXDRV by milk., K.MAEKAWA, Missy.M, Yatsube; MXDRVg by GORRY; X68Sound by m_puusan; portable version by Yosshin), puff.c and font8x8. See [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md). The game itself and the artwork in `images/` are not covered.

References used for accuracy: the game author's XSP and FTX libraries (yosshin4004/x68k_xsp, x68k_ftx; not included) and the XEiJ emulator's sprite line rule.
