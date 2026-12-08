/* menu.c: in-game menu, settings file and log gate. See menu.h. */
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include "menu.h"
#include "font8x8_basic.h"

static const cfg_t CFG_DEF = { 0, 0, 2, 0, 0, 1, 2, 2, 2, 0, 0, 1, 0, 0, 10, 3, 1, 1, 1, 0, 0, 0, 0xF, 0, 0, 0x1FF };   /* 4:3, fit, sharp bilinear, no scanlines, no FPS, log ON */
cfg_t g_cfg = { 0, 0, 2, 0, 0, 1, 2, 2, 2, 0, 0, 1, 0, 0, 10, 3, 1, 1, 1, 0, 0, 0, 0xF, 0, 0, 0x1FF };
int g_profile = PROF_X68;
/* X68000: 32 sprites per line, MCDRV on the YM2151. Windows-style: no sprite line limit, MDX songs through MXDRV + X68Sound (the
 * Windows v1.10 build plays the same .MDX files with portable_mdx). Both start at 60 Hz (Game speed Original = 55.56 Hz, the machine's
 * rate, judders on a 60 Hz screen). All of these stay changeable in the menu. */
static void profile_defaults(void) {
  g_cfg = CFG_DEF;
  if (g_profile == PROF_WIN) { g_cfg.speed = 1; g_cfg.splimit = 0; g_cfg.music = 1; }
  else { g_cfg.speed = 1; g_cfg.splimit = 1; g_cfg.music = 0; }
}
const char *profile_name(int p) { return p == PROF_WIN ? "Windows-style" : "X68000"; }
double log_now;
static char g_path[512];
static int g_open, g_sel, g_confirm;

/* Asynchronous log: log_printf() only formats the line and copies it into a ring buffer (microseconds, no file I/O); a low-priority
 * writer thread, pinned to a core the game does not use when the platform allows it, writes the ring to stderr a few times a second.
 * If the ring is full the line is dropped and counted, never waited for. */
#include <pthread.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __SWITCH__
#include <switch.h>
#endif
#define LOG_RING 65536
static char g_ring[LOG_RING]; static unsigned g_rhead, g_rtail, g_rdrop;   /* head: write pos, tail: read pos (monotonic) */
static pthread_mutex_t g_lm = PTHREAD_MUTEX_INITIALIZER;
static pthread_t g_lth; static int g_lrun, g_lstarted;

static void log_drain(void) {
  static char tmp[LOG_RING + 64]; unsigned n, drop;
  pthread_mutex_lock(&g_lm);
  n = g_rhead - g_rtail; drop = g_rdrop; g_rdrop = 0;
  for (unsigned i = 0; i < n; i++) tmp[i] = g_ring[(g_rtail + i) % LOG_RING];
  g_rtail = g_rhead;
  pthread_mutex_unlock(&g_lm);
  if (drop) n += (unsigned)snprintf(tmp + n, 64, "[log] %u line(s) dropped (ring full)\n", drop);
  if (n) { fwrite(tmp, 1, n, stderr); fflush(stderr); }
}
static void *log_writer(void *arg) {
  (void)arg;
#ifdef __SWITCH__
  { u64 allowed = 0; int here = (int)svcGetCurrentProcessorNumber(), pick = -1;
    if (R_SUCCEEDED(svcGetInfo(&allowed, InfoType_CoreMask, CUR_PROCESS_HANDLE, 0)))
      for (int c = 3; c >= 0; c--) if ((allowed >> c & 1) && c != here) { pick = c; break; }   /* highest allowed core that is not the game's */
    if (pick >= 0) svcSetThreadCoreMask(CUR_THREAD_HANDLE, pick, (u32)(1u << pick));
    svcSetThreadPriority(CUR_THREAD_HANDLE, 59);                                                /* lowest application priority */
    fprintf(stderr, "[log] writer: allowed core mask 0x%llx, game thread on core %d, writer -> core %d\n", (unsigned long long)allowed, here, pick); }
#endif
  while (__atomic_load_n(&g_lrun, __ATOMIC_ACQUIRE)) { usleep(200000); log_drain(); }
  return NULL;
}
/* Redirect stderr to <dir>/N.log, N = first number (from 1) with no file yet, so every run keeps its own log. */
int log_open_numbered(const char *dir, char *path, size_t pn) {
  mkdir(dir, 0777);
  for (int n = 1; n < 100000; n++) {
    snprintf(path, pn, "%s/%d.log", dir, n);
    FILE *t = fopen(path, "r"); if (t) { fclose(t); continue; }
    return freopen(path, "w", stderr) ? n : 0;
  }
  return 0;
}
void log_start(void) {
  if (g_lstarted) return; g_lrun = 1; g_lstarted = pthread_create(&g_lth, NULL, log_writer, NULL) == 0;
}
void log_stop(void) {
  if (!g_lstarted) { log_drain(); return; }
  __atomic_store_n(&g_lrun, 0, __ATOMIC_RELEASE); pthread_join(g_lth, NULL); g_lstarted = 0; log_drain();
}
void log_printf(const char *fmt, ...) {
  if (!g_cfg.log) return;
  char b[512]; int n = snprintf(b, sizeof b, "[%9.3f] ", log_now);
  va_list ap; va_start(ap, fmt); int k = vsnprintf(b + n, sizeof b - n - 1, fmt, ap); va_end(ap);
  if (k < 0) k = 0; n += k; if (n > (int)sizeof b - 2) n = (int)sizeof b - 2; b[n++] = '\n';
  if (!g_lstarted) { fwrite(b, 1, n, stderr); return; }          /* before log_start(): direct */
  pthread_mutex_lock(&g_lm);
  if (LOG_RING - (g_rhead - g_rtail) < (unsigned)n) g_rdrop++;
  else { for (int i = 0; i < n; i++) g_ring[(g_rhead + i) % LOG_RING] = b[i]; g_rhead += n; }
  pthread_mutex_unlock(&g_lm);
}

static void clampcfg(void) {
  if (g_cfg.aspect < 0 || g_cfg.aspect > 2) g_cfg.aspect = 0;
  if (g_cfg.scale < 0 || g_cfg.scale > 1) g_cfg.scale = 0;   /* old fixed 1x..4x values (2..5) -> Fit */
  if (g_cfg.filter < 0 || g_cfg.filter > 2) g_cfg.filter = 2;
  if (g_cfg.scan < 0 || g_cfg.scan > 3) g_cfg.scan = 0;
  if (g_cfg.fps < 0 || g_cfg.fps > 2) g_cfg.fps = 0; if (g_cfg.st_pos < 0 || g_cfg.st_pos > 2) g_cfg.st_pos = 0; g_cfg.log = !!g_cfg.log;
  g_cfg.fps_vert = !!g_cfg.fps_vert; g_cfg.st_vert = !!g_cfg.st_vert; g_cfg.mtext = !!g_cfg.mtext;
  g_cfg.fps_mask &= (1 << FPSF_COUNT) - 1; g_cfg.st_mask &= (1 << STF_COUNT) - 1;
  if (g_cfg.bright < 0 || g_cfg.bright > 4) g_cfg.bright = 2; if (g_cfg.contrast < 0 || g_cfg.contrast > 4) g_cfg.contrast = 2; if (g_cfg.gamma < 0 || g_cfg.gamma > 4) g_cfg.gamma = 2;
  if (g_cfg.crop < 0 || g_cfg.crop > 3) g_cfg.crop = 0; if (g_cfg.mask < 0 || g_cfg.mask > 2) g_cfg.mask = 0; if (g_cfg.latency < 0 || g_cfg.latency > 2) g_cfg.latency = 1;
  if (g_cfg.turbo < 0 || g_cfg.turbo > 3) g_cfg.turbo = 0; if (g_cfg.layout < 0 || g_cfg.layout > 2) g_cfg.layout = 0;
  if (g_cfg.volume < 0 || g_cfg.volume > 10) g_cfg.volume = 10; if (g_cfg.adpcm < 0 || g_cfg.adpcm > 8) g_cfg.adpcm = 3; g_cfg.resample = !!g_cfg.resample; g_cfg.speed = !!g_cfg.speed;
  g_cfg.splimit = !!g_cfg.splimit; g_cfg.music = !!g_cfg.music;
}

void menu_init(const char *settings_path) {
  snprintf(g_path, sizeof g_path, "%s", settings_path ? settings_path : "");
  profile_defaults();
  FILE *f = g_path[0] ? fopen(g_path, "r") : NULL;
  if (f) {
    char line[128]; int v;
    while (fgets(line, sizeof line, f)) {
      if (sscanf(line, "aspect=%d", &v) == 1) g_cfg.aspect = v;
      else if (sscanf(line, "scale=%d", &v) == 1) g_cfg.scale = v;
      else if (sscanf(line, "filter=%d", &v) == 1) g_cfg.filter = v;
      else if (sscanf(line, "scanlines=%d", &v) == 1) g_cfg.scan = v;
      else if (sscanf(line, "fps=%d", &v) == 1) g_cfg.fps = v;
      else if (sscanf(line, "log=%d", &v) == 1) g_cfg.log = v;
      else if (sscanf(line, "bright=%d", &v) == 1) g_cfg.bright = v;
      else if (sscanf(line, "contrast=%d", &v) == 1) g_cfg.contrast = v;
      else if (sscanf(line, "gamma=%d", &v) == 1) g_cfg.gamma = v;
      else if (sscanf(line, "crop=%d", &v) == 1) g_cfg.crop = v;
      else if (sscanf(line, "mask=%d", &v) == 1) g_cfg.mask = v;
      else if (sscanf(line, "latency=%d", &v) == 1) g_cfg.latency = v;
      else if (sscanf(line, "turbo=%d", &v) == 1) g_cfg.turbo = v;
      else if (sscanf(line, "layout=%d", &v) == 1) g_cfg.layout = v;
      else if (sscanf(line, "volume=%d", &v) == 1) g_cfg.volume = v;
      else if (sscanf(line, "adpcm=%d", &v) == 1) g_cfg.adpcm = v;
      else if (sscanf(line, "resample=%d", &v) == 1) g_cfg.resample = v;
      else if (sscanf(line, "speed=%d", &v) == 1) g_cfg.speed = v;
      else if (sscanf(line, "splimit=%d", &v) == 1) g_cfg.splimit = v;
      else if (sscanf(line, "music=%d", &v) == 1) g_cfg.music = v;
      else if (sscanf(line, "fps_vert=%d", &v) == 1) g_cfg.fps_vert = v;
      else if (sscanf(line, "fps_mask=%d", &v) == 1) g_cfg.fps_mask = v;
      else if (sscanf(line, "stats=%d", &v) == 1) g_cfg.st_pos = v;
      else if (sscanf(line, "stats_vert=%d", &v) == 1) g_cfg.st_vert = v;
      else if (sscanf(line, "stats_mask=%d", &v) == 1) g_cfg.st_mask = v;
      else if (sscanf(line, "menu_text=%d", &v) == 1) g_cfg.mtext = v;
    }
    fclose(f);
  }
  clampcfg();
}

void cfg_save(void) {
  if (!g_path[0]) return;
  FILE *f = fopen(g_path, "w"); if (!f) return;
  fprintf(f, "aspect=%d\nscale=%d\nfilter=%d\nscanlines=%d\nfps=%d\nlog=%d\n", g_cfg.aspect, g_cfg.scale, g_cfg.filter, g_cfg.scan, g_cfg.fps, g_cfg.log);
  fprintf(f, "bright=%d\ncontrast=%d\ngamma=%d\ncrop=%d\nmask=%d\nlatency=%d\nturbo=%d\nlayout=%d\nvolume=%d\nadpcm=%d\nresample=%d\nspeed=%d\n",
          g_cfg.bright, g_cfg.contrast, g_cfg.gamma, g_cfg.crop, g_cfg.mask, g_cfg.latency, g_cfg.turbo, g_cfg.layout, g_cfg.volume, g_cfg.adpcm, g_cfg.resample, g_cfg.speed);
  fprintf(f, "splimit=%d\nmusic=%d\nfps_vert=%d\nfps_mask=%d\nstats=%d\nstats_vert=%d\nstats_mask=%d\nmenu_text=%d\n", g_cfg.splimit, g_cfg.music,
          g_cfg.fps_vert, g_cfg.fps_mask, g_cfg.st_pos, g_cfg.st_vert, g_cfg.st_mask, g_cfg.mtext);
  fclose(f);
}

/* ---- menu ---- */
/* Two pages: the main list, and "Stats overlay" (FPS counter and stats panel: position, layout, which figures). */
enum { IT_RESUME, IT_ASPECT, IT_SCALE, IT_FILTER, IT_SCAN, IT_BRIGHT, IT_CONTRAST, IT_GAMMA, IT_CROP, IT_MASK, IT_LATENCY, IT_TURBO, IT_LAYOUT,
       IT_VOLUME, IT_ADPCM, IT_RESAMPLE, IT_SPEED, IT_SPLIMIT, IT_MUSIC, IT_STATS, IT_MTEXT, IT_LOG, IT_QUIT, IT_COUNT };
static const char *const L_ASPECT[] = { "4:3 CRT", "1:1 square", "16:9 stretch" };
static const char *const L_SCALE[]  = { "Fit", "Integer" };
static const char *const L_FILTER[] = { "Nearest", "Bilinear", "Sharp" };
static const char *const L_SCAN[]   = { "Off", "Light", "Medium", "Strong" };
static const char *const L_ONOFF[]  = { "Off", "On" };
static const char *const L_STEP5[]  = { "-2", "-1", "0", "+1", "+2" };
static const char *const L_GAMMA[]  = { "0.8", "0.9", "1.0", "1.1", "1.2" };
static const char *const L_CROP[]   = { "Off", "4 px", "8 px", "16 px" };
static const char *const L_MASK[]   = { "Off", "Light", "Strong" };
static const char *const L_LAT[]    = { "Low", "Normal", "Safe" };
static const char *const L_TURBO[]  = { "Off", "Shot A", "Shot B", "A + B" };
static const char *const L_LAYOUT[] = { "Default", "A/B swapped", "Wide" };
static const char *const L_VOL[]    = { "0", "1", "2", "3", "4", "5", "6", "7", "8", "9", "10" };
static const char *const L_ADPCM[]  = { "25%", "50%", "75%", "100%", "125%", "150%", "200%", "250%", "300%" };   /* indices 0-4 keep their old meaning; percentages in main_port.c ADPCM_PCT */
static const char *const L_RES[]    = { "Linear", "Cubic" };
static const char *const L_SPEED[]  = { "Original", "60 Hz" };
static const char *const L_SPLIM[]  = { "Off", "32/line" };
static const char *const L_MUSIC[]  = { "MCDRV (X68)", "MDX (Win)" };
static const char *const L_MTEXT[]  = { "Small", "Large" };
static const char *const L_POS[]    = { "Off", "Top", "Bottom" };
static const char *const L_STACK[]  = { "Horizontal", "Vertical" };
static const char *const LABEL[IT_COUNT] = { "Resume", "Aspect", "Scale", "Filter", "Scanlines", "Brightness", "Contrast", "Gamma", "Crop", "CRT mask",
  "Audio latency", "Rapid fire", "Buttons", "Volume", "ADPCM level", "Resampler", "Game speed", "Sprite limit", "Music", "Stats overlay  >", "Menu text",
  "Debug log", "Quit" };

/* stats overlay page: FPS panel (position, layout, 4 figures), stats panel (position, layout, ST_COUNT figures), back */
static const char *const FPS_FIELD[FPSF_COUNT] = { "FPS now", "FPS average", "FPS min", "FPS max" };
static const char *const ST_FIELD[STF_COUNT] = { "Emulation ms", "Frame ms", "Refresh Hz", "Audio queue", "Underruns", "Audio rate", "Audio worker",
  "Raster bands", "Sprites/line", "Sprite lines cut", "Music", "Frame no.", "Version / speed" };
enum { SP_FPOS, SP_FSTACK, SP_FFIELD, SP_SPOS = SP_FFIELD + FPSF_COUNT, SP_SSTACK, SP_SFIELD, SP_BACK = SP_SFIELD + STF_COUNT, SP_COUNT };
static int g_page, g_sel2;

static int *item_val(int i, const char *const **names, int *n) {
  switch (i) {
    case IT_ASPECT: *names = L_ASPECT; *n = 3; return &g_cfg.aspect;
    case IT_SCALE:  *names = L_SCALE;  *n = 2; return &g_cfg.scale;
    case IT_FILTER: *names = L_FILTER; *n = 3; return &g_cfg.filter;
    case IT_SCAN:   *names = L_SCAN;   *n = 4; return &g_cfg.scan;
    case IT_BRIGHT: *names = L_STEP5;  *n = 5; return &g_cfg.bright;
    case IT_CONTRAST: *names = L_STEP5; *n = 5; return &g_cfg.contrast;
    case IT_GAMMA:  *names = L_GAMMA;  *n = 5; return &g_cfg.gamma;
    case IT_CROP:   *names = L_CROP;   *n = 4; return &g_cfg.crop;
    case IT_MASK:   *names = L_MASK;   *n = 3; return &g_cfg.mask;
    case IT_LATENCY: *names = L_LAT;   *n = 3; return &g_cfg.latency;
    case IT_TURBO:  *names = L_TURBO;  *n = 4; return &g_cfg.turbo;
    case IT_LAYOUT: *names = L_LAYOUT; *n = 3; return &g_cfg.layout;
    case IT_VOLUME: *names = L_VOL;    *n = 11; return &g_cfg.volume;
    case IT_ADPCM:  *names = L_ADPCM;  *n = 9; return &g_cfg.adpcm;
    case IT_RESAMPLE: *names = L_RES;  *n = 2; return &g_cfg.resample;
    case IT_SPEED:  *names = L_SPEED;  *n = 2; return &g_cfg.speed;
    case IT_SPLIMIT: *names = L_SPLIM; *n = 2; return &g_cfg.splimit;
    case IT_MUSIC:  *names = L_MUSIC;  *n = 2; return &g_cfg.music;
    case IT_MTEXT:  *names = L_MTEXT;  *n = 2; return &g_cfg.mtext;
    case IT_LOG:    *names = L_ONOFF;  *n = 2; return &g_cfg.log;
  }
  return NULL;
}
/* stats page: value pointer, or a bit in a mask (*bit != 0) */
static int *stat_val(int i, const char *const **names, int *n, int *bit, const char **label) {
  *bit = 0;
  if (i == SP_FPOS)   { *label = "FPS counter";  *names = L_POS;   *n = 3; return &g_cfg.fps; }
  if (i == SP_FSTACK) { *label = "  layout";     *names = L_STACK; *n = 2; return &g_cfg.fps_vert; }
  if (i >= SP_FFIELD && i < SP_FFIELD + FPSF_COUNT) { *label = FPS_FIELD[i - SP_FFIELD]; *names = L_ONOFF; *n = 2; *bit = 1 << (i - SP_FFIELD); return &g_cfg.fps_mask; }
  if (i == SP_SPOS)   { *label = "Stats panel";  *names = L_POS;   *n = 3; return &g_cfg.st_pos; }
  if (i == SP_SSTACK) { *label = "  layout";     *names = L_STACK; *n = 2; return &g_cfg.st_vert; }
  if (i >= SP_SFIELD && i < SP_SFIELD + STF_COUNT) { *label = ST_FIELD[i - SP_SFIELD]; *names = L_ONOFF; *n = 2; *bit = 1 << (i - SP_SFIELD); return &g_cfg.st_mask; }
  *label = "Back"; return NULL;
}

int menu_is_open(void) { return g_open; }
void menu_open(void) { g_open = 1; g_sel = 0; g_page = 0; g_confirm = 0; log_printf("[menu] open"); }

int menu_update(unsigned p) {
  if (!g_open) return 0;
  if (g_page == 1) {   /* stats overlay page: B goes back to the main page */
    if (p & MI_UP) g_sel2 = (g_sel2 + SP_COUNT - 1) % SP_COUNT;
    if (p & MI_DOWN) g_sel2 = (g_sel2 + 1) % SP_COUNT;
    const char *const *nm; const char *lb; int n, bit, *v = stat_val(g_sel2, &nm, &n, &bit, &lb);
    int d = (p & MI_RIGHT) || (p & MI_OK) ? 1 : (p & MI_LEFT) ? -1 : 0;
    if (v && d) { if (bit) *v ^= bit; else *v = (*v + d + n) % n; log_printf("[menu] %s = %s", lb, bit ? ((*v & bit) ? "On" : "Off") : nm[*v]); }
    if ((!v && (p & MI_OK)) || (p & MI_BACK)) { g_page = 0; cfg_save(); }
    return 0;
  }
  if (p & MI_UP) { g_sel = (g_sel + IT_COUNT - 1) % IT_COUNT; g_confirm = 0; }
  if (p & MI_DOWN) { g_sel = (g_sel + 1) % IT_COUNT; g_confirm = 0; }
  const char *const *nm; int n, *v = item_val(g_sel, &nm, &n);
  if (v) {
    int d = (p & MI_RIGHT) || (p & MI_OK) ? 1 : (p & MI_LEFT) ? -1 : 0;
    if (g_sel == IT_SCALE && g_cfg.aspect == 2) d = 0;   /* stretch fills the screen: scale has no effect, leave it alone */
    if (d) {
      *v = (*v + d + n) % n;
      if (g_sel == IT_LOG) { if (g_cfg.log) log_printf("[log] enabled"); else { g_cfg.log = 1; log_printf("[log] disabled"); g_cfg.log = 0; } }
      else log_printf("[menu] %s = %s", LABEL[g_sel], nm[*v]);
    }
  } else if (p & (MI_OK | MI_RIGHT)) {
    if (g_sel == IT_STATS) { g_page = 1; g_sel2 = 0; return 0; }
    if (!(p & MI_OK)) {}
    else if (g_sel == IT_RESUME) p |= MI_BACK;
    else if (g_sel == IT_QUIT) { if (g_confirm) { cfg_save(); return 1; } g_confirm = 1; }
  }
  if (p & MI_BACK) { g_open = 0; g_confirm = 0; cfg_save(); log_printf("[menu] close"); }
  return 0;
}

/* ---- drawing ---- */
#define RGBA(r, g, b, a) ((uint32_t)(r) | ((uint32_t)(g) << 8) | ((uint32_t)(b) << 16) | ((uint32_t)(a) << 24))
static void rect(uint32_t *o, int x, int y, int w, int h, uint32_t c) {
  for (int j = y; j < y + h; j++) if (j >= 0 && j < OV_H) for (int i = x; i < x + w; i++) if (i >= 0 && i < OV_W) o[j * OV_W + i] = c;
}
static void text(uint32_t *o, int x, int y, int sc, uint32_t col, const char *s) {
  for (; *s; s++, x += 8 * sc) {
    unsigned char ch = (unsigned char)*s; if (ch > 127) ch = '?';
    for (int r = 0; r < 8; r++) for (int b = 0; b < 8; b++) if (font8x8_basic[ch][r] & (1 << b)) rect(o, x + b * sc, y + r * sc, sc, sc, col);
  }
}
static void text_shadow(uint32_t *o, int x, int y, int sc, uint32_t col, const char *s) {
  text(o, x + sc, y + sc, sc, RGBA(0, 0, 0, 255), s); text(o, x, y, sc, col, s);
}

ov_img_t g_ov_img;
/* ---- stats overlay ---- */
/* Builds the figures of one panel as separate items, then lays them out on one wrapped line (horizontal) or one per line (vertical). */
static int panel_items(int which, const ov_stats_t *s, char it[][48]) {
  int k = 0;
  if (which == 0) {
    if (g_cfg.fps_mask & (1 << FPSF_NOW)) snprintf(it[k++], 48, "%.1f FPS", s->fps);
    if (g_cfg.fps_mask & (1 << FPSF_AVG)) snprintf(it[k++], 48, "avg %.1f", s->fps_avg);
    if (g_cfg.fps_mask & (1 << FPSF_MIN)) snprintf(it[k++], 48, "min %.1f", s->fps_min);
    if (g_cfg.fps_mask & (1 << FPSF_MAX)) snprintf(it[k++], 48, "max %.1f", s->fps_max);
    return k;
  }
  unsigned m = (unsigned)g_cfg.st_mask;
  if (m & (1u << STF_EMU))    snprintf(it[k++], 48, "emu %.2f ms (max %.2f)", s->emu_avg, s->emu_max);
  if (m & (1u << STF_FRAME))  snprintf(it[k++], 48, "frame %.2f ms", s->step_avg);
  if (m & (1u << STF_VSYNC))  snprintf(it[k++], 48, "refresh %.1f Hz", s->vsync);
  if (m & (1u << STF_AQ))     snprintf(it[k++], 48, "audio queue %.0f ms", s->aq_ms);
  if (m & (1u << STF_UNDER))  snprintf(it[k++], 48, "underruns %u", s->under);
  if (m & (1u << STF_DRC))    snprintf(it[k++], 48, "audio rate %d Hz", s->drc);
  if (m & (1u << STF_AW))     snprintf(it[k++], 48, "audio worker %.2f ms (max %.2f)", s->aw_avg, s->aw_max);
  if (m & (1u << STF_BANDS))  snprintf(it[k++], 48, "raster bands %d", s->bands);
  if (m & (1u << STF_SPR))    snprintf(it[k++], 48, "sprites/line max %d", s->sp_max);
  if (m & (1u << STF_DROP))   snprintf(it[k++], 48, "sprite lines cut %u", s->sp_drop);
  if (m & (1u << STF_MUSIC))  snprintf(it[k++], 48, "music %s", s->song[0] ? s->song : "-");
  if (m & (1u << STF_FRAMENO)) snprintf(it[k++], 48, "frame %u", s->frame);
  if (m & (1u << STF_MODE))   snprintf(it[k++], 48, "%s, %s", profile_name(g_profile), g_cfg.speed ? "60 Hz" : "55.6 Hz");
  return k;
}
/* lines of one panel (max 16 lines of 78 chars) */
static int panel_lines(int which, const ov_stats_t *s, char ln[][80]) {
  char it[16][48]; int k = panel_items(which, s, it), n = 0; int vert = which == 0 ? g_cfg.fps_vert : g_cfg.st_vert;
  if (!k) return 0;
  if (vert) { for (int i = 0; i < k && n < 16; i++) snprintf(ln[n++], 80, "%s", it[i]); return n; }
  ln[0][0] = 0; n = 1;
  for (int i = 0; i < k; i++) {
    size_t a = strlen(ln[n - 1]), b = strlen(it[i]);
    if (a && a + 3 + b > 78) { if (n == 16) break; ln[n++][0] = 0; a = 0; }
    snprintf(ln[n - 1] + a, 80 - a, "%s%s", a ? "   " : "", it[i]);
  }
  return n;
}
static int draw_panels(uint32_t *o, const ov_stats_t *s) {
  int any = 0, ytop = 2, ybot = OV_H - 2;
  for (int which = 0; which < 2; which++) {
    int pos = which == 0 ? g_cfg.fps : g_cfg.st_pos; if (!pos) continue;
    char ln[16][80]; int n = panel_lines(which, s, ln); if (!n) continue;
    int w = 0; for (int i = 0; i < n; i++) { int l = (int)strlen(ln[i]) * 8; if (l > w) w = l; }
    int h = n * 10 + 4, y = pos == 1 ? ytop : ybot - h;
    rect(o, 2, y, w + 8, h, RGBA(0, 0, 0, 140));
    for (int i = 0; i < n; i++) text_shadow(o, 6, y + 3 + i * 10, 1, which == 0 ? RGBA(255, 255, 255, 255) : RGBA(190, 220, 255, 255), ln[i]);
    if (pos == 1) ytop += h + 2; else ybot -= h + 2;
    any = 1;
  }
  return any;
}

int menu_draw(uint32_t *o, const ov_stats_t *st) {
  static int was_open, had_ov; static unsigned last_seq = ~0u; static int last_cfg;
  int ov = st && (g_cfg.fps || g_cfg.st_pos);
  int cfgsig = g_cfg.fps * 7 + g_cfg.st_pos * 13 + g_cfg.fps_vert * 17 + g_cfg.st_vert * 19 + g_cfg.fps_mask * 23 + g_cfg.st_mask * 29;
  if (!g_open && !was_open) {   /* overlay panels only: redraw when the figures (about once a second) or the layout change */
    if (!ov) { int ch = had_ov; had_ov = 0; if (ch) { memset(o, 0, sizeof(uint32_t) * OV_W * OV_H); g_ov_img.id = OVIMG_NONE; } return 0; }
    if (had_ov && st->seq == last_seq && cfgsig == last_cfg) return OV_VISIBLE;
  }
  was_open = g_open; had_ov = ov; last_seq = st ? st->seq : ~0u; last_cfg = cfgsig;
  memset(o, 0, sizeof(uint32_t) * OV_W * OV_H);
  g_ov_img.id = OVIMG_NONE;
  int any = 0;
  if (ov) any = draw_panels(o, st);   /* under the menu, so the layout can be seen while it is changed */
  if (g_open) {
    any = 1;
    int big = g_cfg.mtext == 1, sc = big ? 2 : 1, rh = big ? 24 : 14, vx = big ? 220 : 190;
    const int px = 100, py = 12, pw = 440, ph = 336;
    rect(o, px, py, pw, ph, RGBA(16, 16, 40, 235)); rect(o, px, py, pw, 2, RGBA(255, 255, 255, 255)); rect(o, px, py + ph - 2, pw, 2, RGBA(255, 255, 255, 255));
    /* header: images/settings.png (264x94 px = 132x47 overlay units, i.e. 1:1 on a 720p screen) */
    g_ov_img.id = OVIMG_SETTINGS; g_ov_img.w = 132; g_ov_img.h = 47; g_ov_img.x = px + (pw - 132) / 2; g_ov_img.y = py + 14;
    { char vb[64]; snprintf(vb, sizeof vb, g_page ? "Version: %s   - Stats overlay -" : "Version: %s", profile_name(g_profile)); text(o, px + 16, py + 70, 1, RGBA(255, 220, 80, 255), vb); }
    int count = g_page ? SP_COUNT : IT_COUNT, sel = g_page ? g_sel2 : g_sel, rows = (ph - 84 - 40) / rh;
    if (rows > count) rows = count;
    int top = sel < rows / 2 ? 0 : sel - rows / 2; if (top > count - rows) top = count - rows;
    if (top > 0) text(o, px + pw - 52, py + 70, 1, RGBA(200, 200, 220, 255), "^ more");
    if (top < count - rows) text(o, px + pw - 52, py + ph - 46, 1, RGBA(200, 200, 220, 255), "v more");
    for (int i = top; i < top + rows && i < count; i++) {
      int y = py + 84 + (i - top) * rh; uint32_t col = i == sel ? RGBA(255, 255, 255, 255) : RGBA(170, 170, 190, 255);
      if (i == sel) rect(o, px + 8, y - (big ? 4 : 3), pw - 16, rh - 2, RGBA(60, 60, 130, 255));
      const char *const *nm; int n, *v; const char *label; int bit = 0;
      if (g_page) v = stat_val(i, &nm, &n, &bit, &label); else { v = item_val(i, &nm, &n); label = LABEL[i]; }
      text(o, px + 20, y, sc, col, label);
      if (!g_page && v && i == IT_SCALE && g_cfg.aspect == 2) text(o, px + vx, y, sc, RGBA(110, 110, 130, 255), "(n/a)");
      else if (v) { char buf[32]; const char *val = bit ? ((*v & bit) ? "On" : "Off") : nm[*v]; snprintf(buf, sizeof buf, i == sel ? "< %s >" : "%s", val); text(o, px + vx, y, sc, col, buf); }
      else if (!g_page && i == IT_QUIT && g_confirm && i == sel) text(o, px + vx, y, sc, RGBA(255, 120, 120, 255), "A = sure?");
    }
    text(o, px + 16, py + ph - 32, 1, RGBA(200, 200, 220, 255), g_page ? "D-pad: select / change   A: toggle   B: back" : "D-pad: select / change   A: ok   B, ZL or ZR: back");
    text(o, px + 16, py + ph - 20, 1, RGBA(200, 200, 220, 255), "In game: hold R3 = fast-forward, L3 = slow motion");
  }
  return any ? OV_VISIBLE | OV_CHANGED : OV_CHANGED;
}

void ov_message(uint32_t *o, const char *l1, const char *l2) {
  memset(o, 0, sizeof(uint32_t) * OV_W * OV_H);
  rect(o, 0, 0, OV_W, OV_H, RGBA(0, 0, 0, 255));   /* splash / loading / error screens: opaque black behind the logo */
  /* images/loading.png (468x247 px = 234x124 overlay units, 1:1 on a 720p screen) */
  g_ov_img.id = OVIMG_LOADING; g_ov_img.w = 234; g_ov_img.h = 124; g_ov_img.x = (OV_W - 234) / 2; g_ov_img.y = 28;
  rect(o, 40, 176, 560, 100, RGBA(16, 16, 40, 230));
  text_shadow(o, 56, 192, 2, RGBA(255, 220, 80, 255), l1);
  char a[80], b[80]; snprintf(a, sizeof a, "%.66s", l2); b[0] = 0; if (strlen(l2) > 66) snprintf(b, sizeof b, "%.66s", l2 + 66);
  text(o, 56, 232, 1, RGBA(230, 230, 240, 255), a); text(o, 56, 246, 1, RGBA(230, 230, 240, 255), b);
}

/* ---- start-up version choice ---- */
int launcher_load(const char *path) {
  int v = PROF_X68; FILE *f = fopen(path, "r"); if (f) { char line[64]; while (fgets(line, sizeof line, f)) sscanf(line, "version=%d", &v); fclose(f); }
  return v >= 0 && v < PROF_COUNT ? v : PROF_X68;
}
void launcher_save(const char *path, int p) { FILE *f = fopen(path, "w"); if (f) { fprintf(f, "version=%d\n", p); fclose(f); } }
int launcher_update(int *sel, unsigned p) {
  if (p & (MI_UP | MI_LEFT)) *sel = (*sel + PROF_COUNT - 1) % PROF_COUNT;
  if (p & (MI_DOWN | MI_RIGHT)) *sel = (*sel + 1) % PROF_COUNT;
  return (p & MI_OK) != 0;
}
void launcher_draw(uint32_t *o, int sel) {
  static const char *const desc[PROF_COUNT][2] = {
    { "The X68000 original: MCDRV music on the YM2151, 32 sprites", "per line as the real hardware. 55.6 Hz speed is in the menu." },
    { "As the Windows v1.10 build: 60 Hz, MDX music (MXDRV +", "X68Sound), no sprite line limit. Same game code." } };
  memset(o, 0, sizeof(uint32_t) * OV_W * OV_H);
  rect(o, 0, 0, OV_W, OV_H, RGBA(0, 0, 0, 255));
  g_ov_img.id = OVIMG_LOADING; g_ov_img.w = 234; g_ov_img.h = 124; g_ov_img.x = (OV_W - 234) / 2; g_ov_img.y = 12;
  text_shadow(o, (OV_W - 14 * 16) / 2, 144, 2, RGBA(255, 220, 80, 255), "SELECT VERSION");
  for (int i = 0; i < PROF_COUNT; i++) {
    int y = 172 + i * 76; uint32_t col = i == sel ? RGBA(255, 255, 255, 255) : RGBA(150, 150, 170, 255);
    rect(o, 60, y, 520, 66, i == sel ? RGBA(60, 60, 130, 255) : RGBA(16, 16, 40, 230));
    if (i == sel) { rect(o, 60, y, 520, 2, RGBA(255, 255, 255, 255)); rect(o, 60, y + 64, 520, 2, RGBA(255, 255, 255, 255)); }
    text(o, 76, y + 8, 2, col, profile_name(i));
    text(o, 76, y + 32, 1, col, desc[i][0]); text(o, 76, y + 44, 1, col, desc[i][1]);
  }
  text(o, 76, 334, 1, RGBA(200, 200, 220, 255), "D-pad: choose   A: start   (each version keeps its own settings)");
}
