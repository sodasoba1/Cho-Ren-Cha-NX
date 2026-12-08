# Third-party notices

This port includes or links the following code. Each keeps its own licence; the MIT licence in `LICENSE` does not apply to it.

| Component | Where | Licence |
|---|---|---|
| Musashi 68000 core (Karl Stenerud) | `third_party/musashi/` | MIT-style, see `third_party/musashi/readme.txt` |
| SoftFloat 2b (John R. Hauser, MAME repackage) | `third_party/musashi/softfloat/` | SoftFloat licence, see `third_party/musashi/softfloat/README.txt` |
| ymfm (Aaron Giles) | `third_party/ymfm/` | BSD-3-Clause, see `third_party/ymfm/LICENSE` |
| portable_mdx (Yosshin) | `third_party/portable_mdx/` | Mixed, see below and `third_party/portable_mdx/readme.md` |
| puff.c (Mark Adler) | `port/puff.c`, `port/puff.h` | zlib licence (in the file header) |
| font8x8 (Daniel Hepper, from IBM VGA fonts) | `port/font8x8_basic.h` | Public domain |

## portable_mdx

As stated in its `readme.md` (summarised from Japanese):
- Files written by Yosshin (`include/mxdrv_context.h`, `include/x68sound_context.h`, `include/mdx_util.h`, `src/mdx_util.c`): Apache License 2.0.
- MXDRVg / MXDRV.X derived files (`include/mxdrv.h`, `src/mxdrv/*`): MXDRV.X by milk., K.MAEKAWA, Missy.M, Yatsube; C conversion (MXDRVg) by GORRY; changes by Yosshin. No formal licence document exists; the readme describes it as the X68000 scene's customary free-software terms.
- X68Sound.dll derived files (`include/x68sound.h`, `src/x68sound/*`): X68Sound by m_puusan; changes by Yosshin. The original terms allow modification, publication of modified versions, and inclusion in and distribution with other software, with no report needed; no liability is accepted by the author.

## Linked at build time, not included

libnx, SDL2 (zlib licence), Mesa and libdrm_nouveau come from the devkitPro toolchain packages. Their licences have not been reviewed for this project.

## Not included

- The game Cho Ren Sha 68k (c) 1995 1998 Famibe no Yosshin, sound (c) 1995 1998 Loser Kashiwagi. Its files are not part of this repository and must be supplied by the user (official page: https://yosshin4004.github.io/x68k/crs68k/official/index.html).
- `images/` (icon, loading and settings artwork) is not covered by the MIT licence.
