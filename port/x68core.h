/* x68core: X68000 + Human68k/IOCS host around Musashi, for running Cho Ren Sha 68k (SZ2.X). */
#ifndef X68CORE_H
#define X68CORE_H
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

#define X68_W 256
#define X68_H 256
#define X68_MAXBANDS 20

/* Joystick bits as returned by IOCS JOYGET (1 = pressed here; the core inverts them). */
#define X68_UP    0x01
#define X68_DOWN  0x02
#define X68_LEFT  0x04
#define X68_RIGHT 0x08
#define X68_A     0x20
#define X68_B     0x40
#define X68_START 0x100   /* reported to the game as left+right */
#define X68_SELECT 0x200  /* reported to the game as up+down */

/* Video state in effect for raster lines [line_start, next band's line_start). */
typedef struct {
  int line_start;
  uint8_t spr[1024];     /* sprite registers EB0000.. */
  uint8_t crtc[0x30];    /* E80000.. */
  uint16_t vc0;          /* E82400 screen mode: bits 1:0 graphics colours (0 = 16, 1 = 256, 3 = 65536) */
  uint16_t vc1;          /* E82500 priority */
  uint16_t vc2;          /* E82600 ON/OFF: bit6 SON, bit5 TON, bits3:0 GS (graphics page on) */
  uint16_t bgctl;        /* EB0808 BG control: bit9 sprite/BG display on, bit3 BG1 on, bit0 BG0 on */
  uint8_t gpal[512];     /* E82000 graphic palette */
  uint8_t tpal[512];     /* E82200 text/sprite palette */
} x68_band_t;

typedef struct { int nbands; x68_band_t band[X68_MAXBANDS]; } x68_frame_t;

int  x68_init(const char *gamedir);             /* returns 0 on success */
void x68_run_frame(void);                       /* one 180000-cycle frame */
void x68_set_frame_hz(double hz);               /* sound time per frame: 10e6/180000 (55.56, default) or the display rate; CPU cycles per frame unchanged */
void x68_set_input(unsigned buttons);           /* X68_* bits, joystick port 1 */
const x68_frame_t *x68_frame(void);
const uint8_t *x68_mem(void);                   /* 16 MB address space image */
int  x68_display_ready(void);                   /* 1 once the game's start-up is done and it turned graphics/sprites on */
int  x68_alive(void);                           /* 0 once the game exited or crashed */
unsigned x68_frames(void);

/* software compositor: out is X68_W*X68_H pixels, 0xAABBGGRR (RGBA8 byte order R,G,B,A in memory) */
void x68_render(uint32_t *out);
/* sprites per raster line the hardware shows (32 on the X68000; lower-numbered sprites win, off-screen ones on the line count too).
 * 0 = no limit. */
void x68_set_sprite_limit(int n);
/* most sprites on one line (before the limit) and sprite-lines dropped by the limit, in the frames rendered since the last call */
void x68_video_stats(int *max_per_line, unsigned *dropped);

/* Music hook: called from the CPU thread when the game sends MCDRV a command. PLAY gives the host path of the matching .MDX
 * (NULL if none) and the .MDC name the game loaded; FADE + n = fade out with MCDRV speed n. */
enum { X68_BGM_PLAY = 1, X68_BGM_STOP = 2, X68_BGM_FADE = 0x100 };
typedef void (*x68_bgm_cb_t)(int ev, const char *mdx_path, const char *mdc_name, void *user);
void x68_set_bgm_callback(x68_bgm_cb_t cb, void *user);

/* audio (x68audio.cpp) */
void aud_init(void);
void aud_shutdown(void);                                    /* stop the audio worker thread */
void aud_stats(double *avg_ms, double *max_ms, unsigned *qmax);   /* audio worker: busy ms per frame (avg, max) and deepest queue since last call */
void aud_set_adpcm_level(int pct);                          /* ADPCM voice level, percent */
void aud_set_cubic(int on);                                 /* 1 = cubic (Catmull-Rom) resampler, 0 = linear */
void aud_sync(void);                                        /* wait until all queued audio work is done */
void aud_render_until(double opm_clock);
void aud_opm_write(double opm_clock, int reg, int val);
void aud_adpcm_start(const uint8_t *data, uint32_t len, int rate_idx, int pan);
int  aud_adpcm_busy(void);
int  aud_read(int16_t *stereo, int frames, int out_rate);   /* pull resampled stereo frames; returns frames written */
int  aud_available(int out_rate);                           /* frames that can be pulled now */
void aud_capture(int on);
void aud_write_wav(const char *path);
/* MDX music (portable_mdx: MXDRV + X68Sound, as the Windows v1.10 build). When on, the YM2151 output of the emulated MCDRV is muted and
 * the song the game starts is played from its .MDX file instead. */
void aud_set_bgm_mdx(int on);
int  aud_bgm_mdx_available(void);                           /* 1 if built with portable_mdx */
void aud_bgm_play(const char *mdx_path);                    /* NULL: nothing to play (MDX missing) */
void aud_bgm_stop(void);
void aud_bgm_fade(int mcdrv_speed);

#ifdef __cplusplus
}
#endif
#endif
