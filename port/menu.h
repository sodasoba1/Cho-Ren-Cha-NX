/* menu.h: in-game menu, display settings, settings file, debug log switch. Platform independent (no SDL/GL). */
#ifndef MENU_H
#define MENU_H
#include <stdint.h>

#define OV_W 640   /* overlay (menu / FPS text) is drawn into a 640x360 RGBA buffer and blended over the whole picture */
#define OV_H 360

typedef struct {
  int aspect;   /* 0 = 4:3 (original monitor), 1 = 1:1 square pixels, 2 = 16:9 stretch to the window (scale ignored) */
  int scale;    /* 0 = fit window, 1 = largest integer multiple of 256 lines that fits (720p: 2x = 512, 1080p: 4x = 1024) */
  int filter;   /* 0 = nearest, 1 = bilinear, 2 = sharp bilinear */
  int scan;     /* scanline strength: 0 off, 1 light, 2 medium, 3 strong */
  int fps;      /* FPS counter panel: 0 off, 1 top, 2 bottom (settings key fps; old files: 1 = on = top) */
  int log;      /* debug log on/off */
  int bright;   /* 0..4, 2 = neutral (-0.10 .. +0.10) */
  int contrast; /* 0..4, 2 = neutral (0.8 .. 1.2) */
  int gamma;    /* 0..4, 2 = neutral (0.8 .. 1.2) */
  int crop;     /* overscan crop: 0 off, 1 = 4 px, 2 = 8 px, 3 = 16 px per side (zooms in) */
  int mask;     /* CRT aperture-grille mask: 0 off, 1 light, 2 strong */
  int latency;  /* audio queue target: 0 low (~25 ms), 1 normal (~50 ms), 2 safe (~83 ms) */
  int turbo;    /* rapid fire: 0 off, 1 shot A, 2 shot B, 3 both */
  int layout;   /* buttons: 0 default, 1 A/B swapped, 2 wide (A+X / B+Y) */
  int volume;   /* 0..10 */
  int adpcm;    /* ADPCM voice level 0..4 (25 .. 125 %, 3 = 100 %) */
  int resample; /* 0 linear, 1 cubic */
  int speed;    /* 0 = original machine rate (55.56 Hz, one repeated frame every ~13 at 60 Hz), 1 = one frame per display refresh (60 Hz: game ~8 % faster, music unchanged: x68_set_frame_hz) */
  int splimit;  /* 1 = 32 sprites per line, as the X68000 hardware; 0 = no limit */
  int music;    /* 0 = MCDRV on the emulated YM2151 (X68000), 1 = the .MDX songs through MXDRV + X68Sound (as the Windows v1.10 build) */
  int mtext;    /* menu text: 0 small (8x8 glyphs, 1 overlay unit per pixel), 1 large (2x) */
  int fps_vert; /* FPS counter panel: 0 figures side by side, 1 one per line. Its position is `fps` (0 off, 1 top, 2 bottom) */
  int fps_mask; /* FPS counter figures shown, bits FPSF_* */
  int st_pos;   /* stats panel: 0 off, 1 top, 2 bottom (below / above the FPS counter when both are on the same edge) */
  int st_vert;
  int st_mask;  /* stats figures shown, bits STF_* */
} cfg_t;
enum { FPSF_NOW, FPSF_AVG, FPSF_MIN, FPSF_MAX, FPSF_COUNT };
enum { STF_EMU, STF_FRAME, STF_VSYNC, STF_AQ, STF_UNDER, STF_DRC, STF_AW, STF_BANDS, STF_SPR, STF_DROP, STF_MUSIC, STF_FRAMENO, STF_MODE, STF_COUNT };

/* Versions offered at start-up: each has its own settings file and defaults (menu_init applies them before reading the file). */
enum { PROF_X68 = 0, PROF_WIN = 1, PROF_COUNT };
extern int g_profile;
const char *profile_name(int p);
int  launcher_load(const char *path);                       /* last choice (PROF_*), PROF_X68 if none */
void launcher_save(const char *path, int p);
int  launcher_update(int *sel, unsigned pressed);           /* MI_* bits; returns 1 when A was pressed */
void launcher_draw(uint32_t *ov, int sel);
extern cfg_t g_cfg;

enum { MI_UP = 1, MI_DOWN = 2, MI_LEFT = 4, MI_RIGHT = 8, MI_OK = 16, MI_BACK = 32 };

extern double log_now;                       /* seconds, set by the frontend each frame (used for log timestamps) */
int  log_open_numbered(const char *dir, char *path, size_t pn);   /* stderr -> dir/N.log with N the first unused number; returns N, 0 on failure */
void log_start(void);                        /* start the background writer (lines before this go straight to stderr) */
void log_stop(void);                         /* flush everything and stop the writer; call before exit */
void log_printf(const char *fmt, ...);       /* writes to stderr when g_cfg.log is on; one line, newline added */

void menu_init(const char *settings_path);   /* defaults, then load the settings file if it exists */
void cfg_save(void);
int  menu_is_open(void);
void menu_open(void);
int  menu_update(unsigned pressed);          /* edge-triggered MI_* bits while open; returns 1 when Quit was chosen */
/* picture drawn by the GL side on top of the overlay, at full screen resolution; rect in overlay (640x360) units.
 * Set by menu_draw / ov_message (id 0 = none). */
enum { OVIMG_NONE, OVIMG_LOADING, OVIMG_SETTINGS };
typedef struct { int id, x, y, w, h; } ov_img_t;
extern ov_img_t g_ov_img;
/* FPS counter figures, filled by the frontend once per second */
typedef struct { double fps, fps_avg, fps_min, fps_max, emu_avg, emu_max, step_avg, vsync, aq_ms, aw_avg, aw_max; unsigned seq, under, sp_drop, frame;
                 int drc, bands, sp_max; char song[32]; } ov_stats_t;
/* fills the overlay. Returns 0 if nothing is visible, else OV_VISIBLE, plus OV_CHANGED when the buffer was redrawn (upload needed).
 * With only the FPS counter showing, the buffer is redrawn only when its text changes (about once per second). */
enum { OV_VISIBLE = 1, OV_CHANGED = 2 };
int  menu_draw(uint32_t *ov, const ov_stats_t *st);
void ov_message(uint32_t *ov, const char *line1, const char *line2);   /* full overlay with a two-line notice (e.g. game data missing) */
#endif
