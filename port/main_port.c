/* main_port.c: Cho Ren Sha 68k frontend. Desktop: SDL2 window + GL 3.3 core. Switch: libnx + EGL (mesa) + GL 3.3 core,
 * SDL2 for audio only (same layout as the other Switch ports). The core (x68core.c) renders to a 256x256 RGBA frame
 * which is uploaded as a texture and drawn by the GPU (scaling, bilinear / sharp-bilinear, scanlines in the fragment shader).
 * menu.c draws the in-game menu and FPS text into a 640x360 overlay that is alpha-blended on top. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <math.h>
#ifdef __SWITCH__
#include <switch.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <SDL2/SDL.h>
#else
#include <SDL2/SDL.h>
#endif
#include "x68core.h"
#include "menu.h"
#include "xdfprep.h"
#include "pngdec.h"
#include <dirent.h>
#include <strings.h>

/* ---------- minimal GL 3.3 loader ---------- */
typedef unsigned int GLuint; typedef int GLint; typedef int GLsizei; typedef unsigned int GLenum; typedef char GLchar; typedef unsigned char GLubyte; typedef float GLfloat; typedef unsigned int GLbitfield; typedef unsigned char GLboolean; typedef ptrdiff_t GLsizeiptr_;
#define GL_TEXTURE_2D 0x0DE1
#define GL_RGBA 0x1908
#define GL_UNSIGNED_BYTE 0x1401
#define GL_TEXTURE_MIN_FILTER 0x2801
#define GL_TEXTURE_MAG_FILTER 0x2800
#define GL_TEXTURE_WRAP_S 0x2802
#define GL_TEXTURE_WRAP_T 0x2803
#define GL_NEAREST 0x2600
#define GL_LINEAR 0x2601
#define GL_CLAMP_TO_EDGE 0x812F
#define GL_VERTEX_SHADER 0x8B31
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_TRIANGLES 0x0004
#define GL_COLOR_BUFFER_BIT 0x4000
#define GL_TEXTURE0 0x84C0
#define GL_UNPACK_ALIGNMENT 0x0CF5
#define GL_RENDERER 0x1F01
#define GL_VERSION 0x1F02
#define GL_RGBA8 0x8058
#define GL_TEXTURE1 0x84C1
#define GL_BLEND 0x0BE2
#define GL_SRC_ALPHA 0x0302
#define GL_ONE_MINUS_SRC_ALPHA 0x0303
#define GL_ONE 1
#define GL_TEXTURE2 0x84C2
#define GLFUNCS \
  F(GLuint, CreateShader, (GLenum)) F(void, ShaderSource, (GLuint, GLsizei, const GLchar *const *, const GLint *)) F(void, CompileShader, (GLuint)) \
  F(void, GetShaderiv, (GLuint, GLenum, GLint *)) F(void, GetShaderInfoLog, (GLuint, GLsizei, GLsizei *, GLchar *)) F(GLuint, CreateProgram, (void)) \
  F(void, AttachShader, (GLuint, GLuint)) F(void, LinkProgram, (GLuint)) F(void, GetProgramiv, (GLuint, GLenum, GLint *)) F(void, UseProgram, (GLuint)) \
  F(GLint, GetUniformLocation, (GLuint, const GLchar *)) F(void, Uniform1i, (GLint, GLint)) F(void, GenVertexArrays, (GLsizei, GLuint *)) F(void, BindVertexArray, (GLuint)) \
  F(void, GenTextures, (GLsizei, GLuint *)) F(void, BindTexture, (GLenum, GLuint)) F(void, TexImage2D, (GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void *)) \
  F(void, TexSubImage2D, (GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void *)) F(void, TexParameteri, (GLenum, GLenum, GLint)) \
  F(void, ActiveTexture, (GLenum)) F(void, DrawArrays, (GLenum, GLint, GLsizei)) F(void, Viewport, (GLint, GLint, GLsizei, GLsizei)) \
  F(void, ClearColor, (GLfloat, GLfloat, GLfloat, GLfloat)) F(void, Clear, (GLbitfield)) F(void, PixelStorei, (GLenum, GLint)) F(const GLubyte *, GetString, (GLenum)) \
  F(void, Uniform1f, (GLint, GLfloat)) F(void, Uniform2f, (GLint, GLfloat, GLfloat)) F(void, Uniform4f, (GLint, GLfloat, GLfloat, GLfloat, GLfloat)) F(void, Enable, (GLenum)) F(void, Disable, (GLenum)) F(void, BlendFunc, (GLenum, GLenum)) F(void, ReadPixels, (GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void *))
#define F(r, n, a) static r (*gl##n) a;
GLFUNCS
#undef F
static int gl_load(void *(*get)(const char *)) {
#define F(r, n, a) if (!(gl##n = (r (*) a)get("gl" #n))) { fprintf(stderr, "missing gl" #n "\n"); return 0; }
  GLFUNCS
#undef F
  return 1;
}

extern const uint8_t img_loading_png[], img_settings_png[]; extern const size_t img_loading_png_size, img_settings_png_size;   /* gen/embedded_images.c */
static GLuint g_imgtex[3]; static int g_imgw[3], g_imgh[3];   /* indexed by OVIMG_* */
static GLuint g_prog, g_prog_ov, g_vao, g_tex, g_ovtex; static GLint g_texfilter = -1;
static GLint u_t, u_out, u_mode, u_scan, u_o, u_adj, u_msk;
static const char *VS = "#version 330 core\nout vec2 uv;\nvoid main(){ vec2 p=vec2((gl_VertexID<<1)&2, gl_VertexID&2); uv=vec2(p.x, 1.0-p.y); gl_Position=vec4(p*2.0-1.0,0.0,1.0); }\n";
/* mode 0 nearest, 1 bilinear (texture filter), 2 sharp bilinear (bilinear only on the texel edges, crisp inside); scan = scanline strength */
static const char *FS =
  "#version 330 core\nin vec2 uv; out vec4 c; uniform sampler2D t; uniform vec2 outsz; uniform int mode; uniform float scan; uniform vec4 adj; uniform float msk;\n"
  "void main(){\n"
  "  vec2 size=vec2(256.0); vec2 uvc=0.5+(uv-0.5)*(1.0-2.0*adj.w); vec2 tx=uvc*size; vec2 p=uvc;\n"
  "  if(mode==2){ vec2 sc=outsz/size; vec2 fl=floor(tx); vec2 cd=fract(tx)-0.5; vec2 rr=max(0.5-0.5/sc,vec2(0.0));\n"
  "    p=(fl+(cd-clamp(cd,-rr,rr))*sc+0.5)/size; }\n"
  "  vec3 col=texture(t,p).rgb;\n"
  "  col=clamp((col-0.5)*adj.y+0.5+adj.x,0.0,1.0); col=pow(col,vec3(adj.z));\n"
  "  float w=0.5+0.5*cos(6.2831853*(fract(tx.y)-0.5)); col*=1.0-scan*(1.0-w);\n"
  "  int ci=int(mod(gl_FragCoord.x,3.0)); vec3 mk=vec3(ci==0?1.0:0.55,ci==1?1.0:0.55,ci==2?1.0:0.55); col*=mix(vec3(1.0),mk,msk)*(1.0+0.25*msk);\n"
  "  c=vec4(col,1.0); }\n";
static const char *FS_OV = "#version 330 core\nin vec2 uv; out vec4 c; uniform sampler2D o;\nvoid main(){ c=texture(o,uv); }\n";
static GLuint compile(GLenum type, const char *src) {
  GLuint s = glCreateShader(type); glShaderSource(s, 1, &src, 0); glCompileShader(s);
  GLint ok = 0; glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
  if (!ok) { char log[1024]; glGetShaderInfoLog(s, sizeof log, 0, log); fprintf(stderr, "shader: %s\n", log); }
  return s;
}
static GLuint link_prog(const char *fs) {
  GLuint p = glCreateProgram(); glAttachShader(p, compile(GL_VERTEX_SHADER, VS)); glAttachShader(p, compile(GL_FRAGMENT_SHADER, fs)); glLinkProgram(p);
  GLint ok = 0; glGetProgramiv(p, GL_LINK_STATUS, &ok); if (!ok) { fprintf(stderr, "link failed\n"); return 0; }
  return p;
}
static int gfx_init(void) {
  log_printf("[gl] %s | %s", glGetString(GL_RENDERER), glGetString(GL_VERSION));
  g_prog = link_prog(FS); g_prog_ov = link_prog(FS_OV); if (!g_prog || !g_prog_ov) return 0;
  u_t = glGetUniformLocation(g_prog, "t"); u_out = glGetUniformLocation(g_prog, "outsz"); u_mode = glGetUniformLocation(g_prog, "mode"); u_scan = glGetUniformLocation(g_prog, "scan"); u_adj = glGetUniformLocation(g_prog, "adj"); u_msk = glGetUniformLocation(g_prog, "msk");
  u_o = glGetUniformLocation(g_prog_ov, "o");
  glGenVertexArrays(1, &g_vao); glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  glActiveTexture(GL_TEXTURE0); glGenTextures(1, &g_tex); glBindTexture(GL_TEXTURE_2D, g_tex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, X68_W, X68_H, 0, GL_RGBA, GL_UNSIGNED_BYTE, 0);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glActiveTexture(GL_TEXTURE1); glGenTextures(1, &g_ovtex); glBindTexture(GL_TEXTURE_2D, g_ovtex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, OV_W, OV_H, 0, GL_RGBA, GL_UNSIGNED_BYTE, 0);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  /* images/*.png: premultiplied RGBA, bilinear (exact 1:1 at 720p, scaled 1.5x docked) */
  const uint8_t *src[3] = { NULL, img_loading_png, img_settings_png }; size_t sn[3] = { 0, img_loading_png_size, img_settings_png_size };
  glActiveTexture(GL_TEXTURE2);
  for (int i = 1; i < 3; i++) {
    int iw, ih; uint32_t *px = png_decode_rgba(src[i], sn[i], &iw, &ih);
    if (!px) { log_printf("[gfx] embedded image %d could not be decoded", i); continue; }
    glGenTextures(1, &g_imgtex[i]); glBindTexture(GL_TEXTURE_2D, g_imgtex[i]);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, iw, ih, 0, GL_RGBA, GL_UNSIGNED_BYTE, px); free(px);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    g_imgw[i] = iw; g_imgh[i] = ih;
  }
  glActiveTexture(GL_TEXTURE0);
  return 1;
}
/* picture rectangle inside a ww x wh window from g_cfg.aspect / g_cfg.scale */
static void layout(int ww, int wh, int *x, int *y, int *w, int *h) {
  double ar = g_cfg.aspect == 1 ? 1.0 : 4.0 / 3.0; int W, H;
  if (g_cfg.aspect == 2) { W = ww; H = wh; }
  else {
    int k = 0;
    if (g_cfg.scale == 1) { int a = wh / X68_H, b = (int)(ww / (X68_W * ar)); k = a < b ? a : b; }
    else if (g_cfg.scale >= 2) k = g_cfg.scale - 1;
    H = k * X68_H; W = (int)(H * ar + 0.5);
    if (k < 1 || H > wh || W > ww) { H = wh; W = (int)(H * ar + 0.5); if (W > ww) { W = ww; H = (int)(W / ar + 0.5); } }
  }
  *w = W; *h = H; *x = (ww - W) / 2; *y = (wh - H) / 2;
}
/* ov_up: overlay buffer changed since the last upload (0 = reuse the texture as is) */
static void gfx_draw(const uint32_t *img, const uint32_t *ov, int ov_up, int ww, int wh) {
  static const float scan_k[4] = { 0.0f, 0.25f, 0.5f, 0.75f };
  glActiveTexture(GL_TEXTURE0); glBindTexture(GL_TEXTURE_2D, g_tex);
  if (img) glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, X68_W, X68_H, GL_RGBA, GL_UNSIGNED_BYTE, img);
  int lin = g_cfg.filter != 0;
  if (g_texfilter != lin) { g_texfilter = lin; glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, lin ? GL_LINEAR : GL_NEAREST); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, lin ? GL_LINEAR : GL_NEAREST); }
  glViewport(0, 0, ww, wh); glClearColor(0, 0, 0, 1); glClear(GL_COLOR_BUFFER_BIT);
  int x, y, w, h; layout(ww, wh, &x, &y, &w, &h);
  glViewport(x, y, w, h);
  glUseProgram(g_prog); glUniform1i(u_t, 0); glUniform2f(u_out, (GLfloat)w, (GLfloat)h); glUniform1i(u_mode, g_cfg.filter); glUniform1f(u_scan, scan_k[g_cfg.scan & 3]);
  { static const float br[5] = { -0.10f, -0.05f, 0.f, 0.05f, 0.10f }, ct[5] = { 0.8f, 0.9f, 1.f, 1.1f, 1.2f }, gm[5] = { 0.8f, 0.9f, 1.f, 1.1f, 1.2f }, cr[4] = { 0, 4, 8, 16 }, mk[3] = { 0.f, 0.35f, 0.7f };
    glUniform4f(u_adj, br[g_cfg.bright], ct[g_cfg.contrast], 1.0f / gm[g_cfg.gamma], cr[g_cfg.crop] / 256.0f); glUniform1f(u_msk, mk[g_cfg.mask]); }
  glBindVertexArray(g_vao); glDrawArrays(GL_TRIANGLES, 0, 3);
  if (ov) {
    glActiveTexture(GL_TEXTURE1); glBindTexture(GL_TEXTURE_2D, g_ovtex); if (ov_up) glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, OV_W, OV_H, GL_RGBA, GL_UNSIGNED_BYTE, ov);
    int ow = ww, oh = ww * OV_H / OV_W; if (oh > wh) { oh = wh; ow = wh * OV_W / OV_H; }
    glViewport((ww - ow) / 2, (wh - oh) / 2, ow, oh);
    glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glUseProgram(g_prog_ov); glUniform1i(u_o, 1); glDrawArrays(GL_TRIANGLES, 0, 3);
    const ov_img_t *im = &g_ov_img;
    if (im->id > 0 && im->id < 3 && g_imgtex[im->id]) {   /* overlay units -> window pixels (GL origin bottom-left) */
      int ox = (ww - ow) / 2, oy = (wh - oh) / 2;
      int x0 = ox + im->x * ow / OV_W, x1 = ox + (im->x + im->w) * ow / OV_W, y0 = oy + oh - (im->y + im->h) * oh / OV_H, y1 = oy + oh - im->y * oh / OV_H;
      glViewport(x0, y0, x1 - x0, y1 - y0);
      glActiveTexture(GL_TEXTURE2); glBindTexture(GL_TEXTURE_2D, g_imgtex[im->id]);
      glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA); glUniform1i(u_o, 2); glDrawArrays(GL_TRIANGLES, 0, 3);
    }
    glDisable(GL_BLEND); glActiveTexture(GL_TEXTURE0);
  }
}

/* ---------- platform ---------- */
static SDL_AudioDeviceID g_audio;
#define AUDIO_RATE 48000
static int audio_open(void) {
  if (SDL_Init(SDL_INIT_AUDIO) != 0) { fprintf(stderr, "SDL audio: %s\n", SDL_GetError()); return 0; }
  SDL_AudioSpec want; memset(&want, 0, sizeof want); want.freq = AUDIO_RATE; want.format = AUDIO_S16SYS; want.channels = 2; want.samples = 1024;
  g_audio = SDL_OpenAudioDevice(NULL, 0, &want, NULL, 0);
  if (!g_audio) { fprintf(stderr, "[audio] %s\n", SDL_GetError()); return 0; }
  SDL_PauseAudioDevice(g_audio, 0); return 1;
}
/* Pacing is time based (see app_step); the audio queue is kept near its target by resampling at 48 kHz +-0.5 % (inaudible), not by
 * speeding up or holding back emulation. */
static int g_drc_rate = AUDIO_RATE;
static void audio_pump(void) {
  static int16_t buf[4096 * 2];
  int n = aud_available(g_drc_rate); if (n > 4096) n = 4096;
  if (n > 0) { n = aud_read(buf, n, g_drc_rate);
    if (g_cfg.volume < 10) for (int i = 0; i < n * 2; i++) buf[i] = (int16_t)(buf[i] * g_cfg.volume / 10);
    if (g_audio && n > 0) SDL_QueueAudio(g_audio, buf, n * 4); }
}
static void audio_drain(void) { static int16_t buf[4096 * 2]; int n = aud_available(AUDIO_RATE); while (n > 0) { int k = n > 4096 ? 4096 : n; k = aud_read(buf, k, AUDIO_RATE); if (k <= 0) break; n -= k; } }
static unsigned audio_queued_frames(void) { return g_audio ? SDL_GetQueuedAudioSize(g_audio) / 4 : 0; }

static int find_data(char *out, size_t n, const char *arg) {
  const char *cand[] = { arg, "./CRS68K", "./data/CRS68K", "./data/v110_disk/CRS68K",
#ifdef __SWITCH__
    "/switch/chorensha/CRS68K", "sdmc:/switch/chorensha/CRS68K",
#endif
    NULL };
  for (int i = 0; i < (int)(sizeof cand / sizeof cand[0]); i++) { if (!cand[i]) continue; char p[600]; snprintf(p, sizeof p, "%s/SZ2.X", cand[i]); FILE *f = fopen(p, "rb"); if (!f) { snprintf(p, sizeof p, "%s/sz2.x", cand[i]); f = fopen(p, "rb"); }
    if (f) { fclose(f); snprintf(out, n, "%s", cand[i]); return 1; } }
  return 0;
}

/* the v1.10 disk ships XSP_DAT / PCM_DAT inside CRS68K/assets.tgz; both the archive and its contents must be present */
static int data_complete(const char *dir) {
  static const char *need[] = { "XSP_DAT/sz2_main.sp", "assets.tgz" };   /* the game opens assets.tgz at start-up (and shows nothing without it) */
  for (int i = 0; i < 2; i++) { char p[640]; snprintf(p, sizeof p, "%s/%s", dir, need[i]); FILE *f = fopen(p, "rb"); if (!f) return 0; fclose(f); }
  return 1;
}

/* The user can supply the v1.10 disk image (CH68_110.xdf) instead of an extracted folder: the first *.xdf found in base is unpacked into base/CRS68K. */
static int find_xdf(const char *base, char *out, size_t n) {
  DIR *d = opendir(base); if (!d) return 0; struct dirent *e; int found = 0;
  while (!found && (e = readdir(d))) { size_t l = strlen(e->d_name); if (l > 4 && !strcasecmp(e->d_name + l - 4, ".xdf")) { snprintf(out, n, "%s/%s", base, e->d_name); found = 1; } }
  closedir(d); return found;
}
static int prep_from_xdf(const char *base, char *err, size_t en) {
  char x[600], o[600]; if (!find_xdf(base, x, sizeof x)) return 0;
  snprintf(o, sizeof o, "%s/CRS68K", base); unsigned n = 0;
  log_printf("[prep] extracting %s -> %s", x, o);
  int r = xdf_prepare(x, o, err, en, &n);
  if (r) log_printf("[prep] FAILED: %s", err); else log_printf("[prep] done, %u files", n);
  return r ? -1 : 1;   /* 1 = prepared, -1 = failed, 0 = no image */
}

/* Every start with existing data: check the folder this app made. With the disk image present, files that are missing or differ from
 * it are rewritten (verify mode); without it, the folder is checked against its manifest and damage is reported.
 * Returns 0 if fine/repaired, -1 with l1/l2 set when the game cannot start. */
static int data_verify(const char *dir, char *l1, size_t n1, char *l2, size_t n2) {
  char base[600]; snprintf(base, sizeof base, "%s", dir); size_t bl = strlen(base);
  if (bl < 6 || strcasecmp(base + bl - 6, "CRS68K")) return 0;   /* only the CRS68K folder made from the disk image */
  base[bl - 6] = 0; if (bl > 6 && base[bl - 7] == '/') base[bl - 7] = 0; if (!base[0]) snprintf(base, sizeof base, ".");
  char x[600], err[256] = ""; xdf_result_t r; uint64_t t0 = SDL_GetPerformanceCounter();
  if (find_xdf(base, x, sizeof x)) {
    if (xdf_prepare2(x, dir, 1, err, sizeof err, &r) < 0) { log_printf("[prep] check FAILED: %s", err); snprintf(l1, n1, "DISK IMAGE ERROR"); snprintf(l2, n2, "%s", err); return -1; }
    log_printf("[prep] checked %u files against %s in %.0f ms, repaired %u%s%s%s%s", r.checked, x, (SDL_GetPerformanceCounter() - t0) * 1000.0 / SDL_GetPerformanceFrequency(), r.repaired,
               r.repaired ? ": " : "", r.repaired ? r.names[0] : "", r.repaired > 1 ? " " : "", r.repaired > 1 ? r.names[1] : "");
    for (unsigned i = 2; i < r.repaired && i < XDF_MAX_LISTED; i++) log_printf("[prep] repaired %s", r.names[i]);
    return 0;
  }
  if (xdf_check_manifest(dir, &r) < 0) { log_printf("[prep] no manifest in %s, not checked", dir); return 0; }
  log_printf("[prep] checked %u files against the manifest in %.0f ms, %u bad", r.checked, (SDL_GetPerformanceCounter() - t0) * 1000.0 / SDL_GetPerformanceFrequency(), r.repaired);
  if (!r.repaired) return 0;
  for (unsigned i = 0; i < r.repaired && i < XDF_MAX_LISTED; i++) log_printf("[prep] bad: %s", r.names[i]);
  snprintf(l1, n1, "GAME DATA DAMAGED");
  snprintf(l2, n2, "%u file(s) missing or changed (%s). Put CH68_110.xdf in the chorensha folder to repair. + exits", r.repaired, r.names[0]);
  return -1;
}

static unsigned pace_target(void) { static const unsigned t[3] = { 1200, 2400, 4000 }; return t[g_cfg.latency]; }   /* audio frames (48 kHz) kept queued: ~25 / 50 / 83 ms */


/* MCDRV commands from the game -> the MDX player (used when the Music setting is MDX; the player always knows the current song) */
static char g_song[32];   /* shown in the stats panel */
static void bgm_event(int ev, const char *mdx, const char *mdc, void *u) {
  (void)u;
  if (ev == X68_BGM_PLAY) { const char *b = mdc ? mdc : "?", *q = strrchr(b, '/'), *r = strrchr(b, '\\'); if (r > q) q = r; snprintf(g_song, sizeof g_song, "%s%s", q ? q + 1 : b, g_cfg.music ? " (MDX)" : ""); }
  else if (ev == X68_BGM_STOP) snprintf(g_song, sizeof g_song, "stopped");
  else snprintf(g_song, sizeof g_song, "fading");
  if (ev == X68_BGM_PLAY) { log_printf("[bgm] play %s -> %s", mdc ? mdc : "?", mdx ? mdx : "(no .MDX)"); aud_bgm_play(mdx); }
  else if (ev == X68_BGM_STOP) { log_printf("[bgm] stop"); aud_bgm_stop(); }
  else { log_printf("[bgm] fade %d", ev - X68_BGM_FADE); aud_bgm_fade(ev - X68_BGM_FADE); }
}

/* ---------- shared per-frame logic (menu, pause, pacing, log, draw) ---------- */
static uint32_t g_img[X68_W * X68_H], g_ov[OV_W * OV_H];
static int g_speed_req;   /* set by the platform loop: 0 normal, 1 fast-forward (4x, silent), 2 slow motion (1/2, silent) */
static int g_suppress, g_booting = 1; static unsigned g_last_in = ~0u; static uint64_t g_t0;
static struct { double t_last, emu_sum, emu_max, fps, step_sum, step_max, gfx_sum, gfx_max; unsigned f_last, emu_n, under, step_n, swaps, pace[4]; } st;
/* Frame pacing. The game runs at the emulated machine's rate (one 180000-cycle frame at 10 MHz = 55.56 Hz) on a 60 Hz display.
 * Each display frame adds the elapsed time, rounded to a whole number of display refreshes (so vsync jitter cannot turn 1 frame into
 * 0 + 2), times EMU_HZ to an accumulator; one emulated frame is run per whole unit (at most 3). At 60 Hz that is 1 frame on 12 of
 * every 13 refreshes and 0 on the 13th, instead of the bursts of 0-3 the old audio-queue gating produced. */
#define EMU_HZ (10000000.0 / 180000.0)
static double g_pace_acc, g_pace_last, g_vsync_p = 1.0 / 60.0;
static int g_prime = 1;   /* audio device held paused until the queue reaches its target (after start, menu, focus, speed change, underrun) */
static int g_apaused = -1;   /* last state set by the priming logic; -1 = unknown (others paused/unpaused the device) */
static void pace_reset(void) { g_pace_acc = 0; g_pace_last = 0; g_prime = 1; g_apaused = -1; }
/* FPS counter: session figures since the last reset (boot done, menu closed, speed change, focus regained); the first 1-s window after a
 * reset is skipped because it straddles the pause */
static ov_stats_t g_ovs; static double g_fa_t; static unsigned g_fa_f, g_fa_skip = 1;
static void fps_reset(void) { g_fa_t = 0; g_fa_f = 0; g_fa_skip = 1; g_ovs.fps_min = g_ovs.fps_max = g_ovs.fps_avg = 0; }
static double now_s(void) { return (double)(SDL_GetPerformanceCounter() - g_t0) / (double)SDL_GetPerformanceFrequency(); }
/* CPU boost for the start-up unpack (Switch 7.0.0+: higher CPU clock, GPU throttled to minimum while on). Off whenever the menu is open or the boot is over. */
static int g_boost;
static int g_boot_pct = -1;   /* percentage last drawn on the start-up loading screen */
static void cpu_boost(int on) {
  if (on == g_boost) return; g_boost = on;
#ifdef __SWITCH__
  Result rc = appletSetCpuBoostMode(on ? ApmCpuBoostMode_FastLoad : ApmCpuBoostMode_Normal);
  log_printf("[boost] cpu boost %s (rc=0x%x)", on ? "on" : "off", (unsigned)rc);
#else
  log_printf("[boost] cpu boost %s (no-op on this platform)", on ? "on" : "off");
#endif
}
/* HOME menu / console sleep / another applet in front: stop emulating, silence the audio, and on return restart the pacing clock so the
 * time spent away is not replayed. */
static int g_infocus = 1;
static void app_set_focus(int in) {
  if (in == g_infocus) return; g_infocus = in;
  log_now = now_s(); log_printf("[focus] %s", in ? "regained" : "lost");
  if (!in) { if (g_audio) { SDL_PauseAudioDevice(g_audio, 1); SDL_ClearQueuedAudio(g_audio); } }
  else { if (g_audio && !menu_is_open()) SDL_PauseAudioDevice(g_audio, 0); g_suppress = 1; st.t_last = now_s(); st.f_last = x68_frames(); fps_reset(); pace_reset(); }
}

/* gb: X68_* game buttons held; mp: MI_* menu presses this frame; toggle: open/close request. Draws the frame; the caller swaps buffers.
 * Returns 1 when the program should end (Quit chosen, or the game exited). */
static int app_step(unsigned gb, unsigned mp, int toggle, int ww, int wh) {
  log_now = now_s(); double step_t0 = log_now;
  if (!menu_is_open() && toggle) { menu_open(); if (g_audio) { SDL_PauseAudioDevice(g_audio, 1); SDL_ClearQueuedAudio(g_audio); } }
  else if (menu_is_open()) {
    if (toggle) mp |= MI_BACK;
    if (menu_update(mp)) return 1;
    if (!menu_is_open()) { if (g_audio) SDL_PauseAudioDevice(g_audio, 0); g_suppress = 1; fps_reset(); pace_reset(); }
  }
  int open = menu_is_open();
  if (gb != g_last_in) { log_printf("[in] %03x", gb); g_last_in = gb; }
  if (g_suppress) { if (gb) gb = 0; else g_suppress = 0; }   /* a button used to close the menu must not reach the game */
  if (g_cfg.layout == 1) { unsigned a = gb & X68_A, b = gb & X68_B; gb = (gb & ~(unsigned)(X68_A | X68_B)) | (a ? X68_B : 0) | (b ? X68_A : 0); }
  if (g_cfg.turbo && !g_booting && ((x68_frames() >> 1) & 1)) gb &= ~(unsigned)((g_cfg.turbo & 1 ? X68_A : 0) | (g_cfg.turbo & 2 ? X68_B : 0));   /* ~14 Hz pulse while held */
  x68_set_input(open ? 0 : gb);
  { static const int ADPCM_PCT[9] = { 25, 50, 75, 100, 125, 150, 200, 250, 300 };   /* menu.c L_ADPCM */
    aud_set_adpcm_level(ADPCM_PCT[g_cfg.adpcm]); } aud_set_cubic(g_cfg.resample);
  x68_set_sprite_limit(g_cfg.splimit ? 32 : 0); aud_set_bgm_mdx(g_cfg.music);
  cpu_boost(g_booting && !open);
  if (open) g_boot_pct = -1;   /* the menu drew over the overlay: redraw the loading screen when it closes */
  if (g_booting && !open) {
    /* Start-up: SZ2.X unpacks assets.tgz with its own (emulated) code, about 2400 frames of work. No point pacing that to real time:
     * run it flat out, in slices of ~12 ms so the loading screen stays alive, with the audio output discarded. */
    uint64_t a = SDL_GetPerformanceCounter(), lim = SDL_GetPerformanceFrequency() / 80;
    while (x68_alive() && !x68_display_ready() && SDL_GetPerformanceCounter() - a < lim) { x68_run_frame(); audio_drain(); }
    if (x68_display_ready() || !x68_alive()) {
      g_booting = 0; cpu_boost(0); log_printf("[boot] start-up finished after %u frames, %.2f s", x68_frames(), now_s());
      st.t_last = now_s(); st.f_last = x68_frames(); fps_reset(); pace_reset();
      if (g_audio) SDL_ClearQueuedAudio(g_audio);
    } else {
      /* re-render and upload the overlay only when the percentage changes: each 640x360 upload makes Mesa allocate and free a
       * ~900 KB staging buffer, and the start-up screen used to do that every frame (crash in malloc under that upload, 2026-12-08) */
      int pct = x68_frames() >= 2380 ? 99 : (int)(x68_frames() * 100 / 2390), up = pct != g_boot_pct;
      if (up) { char l2[64]; snprintf(l2, sizeof l2, "Unpacking game data... %d%%", pct); ov_message(g_ov, "LOADING", l2); g_boot_pct = pct; }
      gfx_draw(NULL, g_ov, up, ww, wh); return 0;
    }
  }
  int ran = 0;
  if (!open && g_audio && !g_prime && audio_queued_frames() == 0) st.under++;
  int sp = open ? 0 : g_speed_req; static int sp_prev;
  if (sp != sp_prev) { sp_prev = sp; if (g_audio) SDL_ClearQueuedAudio(g_audio); log_printf("[speed] %s", sp == 1 ? "fast-forward" : sp == 2 ? "slow motion" : "normal"); st.t_last = now_s(); st.f_last = x68_frames(); fps_reset(); pace_reset(); }
  if (sp == 1) { for (int i = 0; i < 4 && x68_alive(); i++) { x68_run_frame(); ran++; } audio_drain(); }
  else if (sp == 2) { static double nxt; double t = now_s(); if (t >= nxt && x68_alive()) { x68_run_frame(); ran++; nxt = (t - nxt > 0.05 ? t : nxt) + 2.0 / 55.5; } audio_drain(); }   /* half speed, timed (does not depend on vsync) */
  else if (!open) {
    double t = now_s();
    if (g_pace_last == 0) { g_pace_last = t; g_pace_acc = 1.0; }   /* after a reset: show a frame now */
    else {
      double dt = t - g_pace_last; g_pace_last = t;
      if (dt > 0.003 && dt < 0.1) g_vsync_p += (dt - g_vsync_p) * 0.02;   /* running estimate of the display refresh period */
      /* snap dt to a whole number of refreshes only when it is close to one (vsync jitter); otherwise (no vsync, stalls) use real time */
      static double err;   /* real time not yet credited by snapping; fed back slowly so the long-run rate is exactly real time */
      int k = (int)(dt / g_vsync_p + 0.5); double q = (k >= 1 && fabs(dt - k * g_vsync_p) < 0.2 * g_vsync_p) ? k * g_vsync_p : dt;
      err += dt - q; { double f = err * 0.05; q += f; err -= f; } if (err > 0.05 || err < -0.05) err = 0;
      if (q > 0.1) q = 0.1; if (q < 0) q = 0;
      g_pace_acc += g_cfg.speed && k >= 1 ? q / g_vsync_p : q * EMU_HZ;   /* 60 Hz mode: one frame per refresh */
    }
    if (g_pace_acc > 3.0) g_pace_acc = 3.0;                           /* too slow to keep up: drop time, never run more than 3 */
    if (g_audio) {
      unsigned q = audio_queued_frames();
      if (q == 0 && !g_prime) { g_prime = 1; g_apaused = -1; log_printf("[audio] queue ran dry, refilling"); }
      /* SDL_PauseAudioDevice takes the device lock (can block on the audio thread): call it only when the state changes */
      int want = g_prime && q < pace_target(); if (!want) g_prime = 0;
      if (want != g_apaused) { g_apaused = want; SDL_PauseAudioDevice(g_audio, want); }
    }
    if (g_audio) {   /* audio drift control: queue above target -> produce slightly fewer samples, below -> slightly more */
      double e = ((double)audio_queued_frames() - pace_target()) / pace_target(); if (e > 1) e = 1; if (e < -1) e = -1;
      static double integ;   /* slow integral term: removes a steady clock mismatch between the display and the audio device */
      integ += e * 0.00002; if (integ > 0.004) integ = 0.004; if (integ < -0.004) integ = -0.004;
      double c = 0.003 * e + integ; if (c > 0.006) c = 0.006; if (c < -0.006) c = -0.006;   /* at most +-0.6 % (about 1/10 semitone) */
      g_drc_rate = (int)(AUDIO_RATE * (1.0 - c) + 0.5);
    }
    x68_set_frame_hz(g_cfg.speed ? 60.0 : EMU_HZ);   /* 60 Hz mode: each frame is 1/60 s of sound, so the music keeps its speed */
    while (g_pace_acc >= 1.0 && ran < 3 && x68_alive()) {
      uint64_t a = SDL_GetPerformanceCounter(); x68_run_frame();
      if (g_audio && audio_queued_frames() > 3 * pace_target() + 4096) audio_drain(); else audio_pump();   /* far too much queued: drop */
      double ms = (double)(SDL_GetPerformanceCounter() - a) * 1000.0 / (double)SDL_GetPerformanceFrequency();
      st.emu_sum += ms; if (ms > st.emu_max) st.emu_max = ms; st.emu_n++; ran++; g_pace_acc -= 1.0;
    }
    st.pace[ran]++;
  }
  if (ran) x68_render(g_img);
  if (log_now - st.t_last >= 1.0) {
    double dt = log_now - st.t_last; unsigned df = x68_frames() - st.f_last;
    st.fps = df / dt;
    if (!open) {
      g_ovs.fps = st.fps; g_ovs.emu_avg = st.emu_n ? st.emu_sum / st.emu_n : 0.0; g_ovs.emu_max = st.emu_max;
      g_ovs.step_avg = st.step_n ? st.step_sum / st.step_n : 0.0; g_ovs.vsync = st.swaps / dt;
      if (g_fa_skip) g_fa_skip = 0;
      else { g_fa_t += dt; g_fa_f += df; g_ovs.fps_avg = g_fa_f / g_fa_t;
        if (g_ovs.fps_min == 0 || st.fps < g_ovs.fps_min) g_ovs.fps_min = st.fps; if (st.fps > g_ovs.fps_max) g_ovs.fps_max = st.fps; }
    }
    st.swaps = 0;
    { double wa, wm; unsigned wq; aud_stats(&wa, &wm, &wq);
      if (!open) { g_ovs.aw_avg = wa; g_ovs.aw_max = wm; g_ovs.aq_ms = audio_queued_frames() * 1000.0 / AUDIO_RATE; g_ovs.under = st.under; g_ovs.drc = g_drc_rate;
        g_ovs.bands = x68_frame()->nbands; x68_video_stats(&g_ovs.sp_max, &g_ovs.sp_drop); g_ovs.frame = x68_frames(); snprintf(g_ovs.song, sizeof g_ovs.song, "%s", g_song); g_ovs.seq++; }
      log_printf("[perf] step_avg=%.2fms step_max=%.2fms gfx_avg=%.2fms gfx_max=%.2fms audio_worker_avg=%.2fms audio_worker_max=%.2fms audio_cmdq_max=%u", st.step_n ? st.step_sum / st.step_n : 0.0, st.step_max, st.step_n ? st.gfx_sum / st.step_n : 0.0, st.gfx_max, wa, wm, wq);
      st.step_sum = st.step_max = st.gfx_sum = st.gfx_max = 0; st.step_n = 0; }
    log_printf("[stat] fps=%.1f emu_avg=%.2fms emu_max=%.2fms audio_underruns=%u audio_q=%u drc=%d bands=%d pace=%u/%u/%u/%u vsync=%.2fms", st.fps, st.emu_n ? st.emu_sum / st.emu_n : 0.0, st.emu_max, st.under, audio_queued_frames(), g_drc_rate, x68_frame()->nbands, st.pace[0], st.pace[1], st.pace[2], st.pace[3], g_vsync_p * 1000.0);
    memset(st.pace, 0, sizeof st.pace);
    st.t_last = log_now; st.f_last = x68_frames(); st.emu_sum = st.emu_max = 0; st.emu_n = 0; st.under = 0;
  }
  double g0 = now_s(); st.swaps++;
  int ovr = menu_draw(g_ov, &g_ovs);
  gfx_draw(ran ? g_img : NULL, (ovr & OV_VISIBLE) ? g_ov : NULL, (ovr & OV_CHANGED) != 0, ww, wh);
  { double e = now_s(), gm = (e - g0) * 1000.0, sm = (e - step_t0) * 1000.0;
    st.gfx_sum += gm; if (gm > st.gfx_max) st.gfx_max = gm; st.step_sum += sm; if (sm > st.step_max) st.step_max = sm; st.step_n++; }
  if (!x68_alive()) { log_printf("[game] ended after %u frames", x68_frames()); return 1; }
  return 0;
}
#ifdef __SWITCH__
#include <pthread.h>
/* CMakeLists wraps thrd_create/pthread_create (same as the Contra port): mesa's GL threads need newlib's thrd_success (4) mapped to 0
 * and bigger stacks than libnx's 128 KiB default. Without these two functions the link fails with undefined __wrap_*. */
int __real_thrd_create(void *thr, int (*fn)(void *), void *arg);
int __wrap_thrd_create(void *thr, int (*fn)(void *), void *arg) {
  int r = __real_thrd_create(thr, fn, arg);
  return r == 4 ? 0 : (r ? r : 2);
}
int __real_pthread_create(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg);
int __wrap_pthread_create(pthread_t *t, const pthread_attr_t *a, void *(*fn)(void *), void *arg) {
  size_t size = 0;
  if (a && pthread_attr_getstacksize(a, &size) == 0 && size >= (1u << 20)) return __real_pthread_create(t, a, fn, arg);
  pthread_attr_t big;
  if (a) big = *a; else pthread_attr_init(&big);
  pthread_attr_setstacksize(&big, 4u << 20);
  int r = __real_pthread_create(t, &big, fn, arg);
  if (!a) pthread_attr_destroy(&big);
  return r;
}
static int g_winw = 1280, g_winh = 720;   /* size given to nwindowSetDimensions */
static EGLDisplay g_dpy; static EGLSurface g_surf; static EGLContext g_ctx;
static int egl_create(void) {
  g_dpy = eglGetDisplay(EGL_DEFAULT_DISPLAY);
  if (!g_dpy || !eglInitialize(g_dpy, NULL, NULL)) return 0;
  if (!eglBindAPI(EGL_OPENGL_API)) return 0;
  static const EGLint ca[] = { EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_SURFACE_TYPE, EGL_WINDOW_BIT, EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_DEPTH_SIZE, 0, EGL_STENCIL_SIZE, 0, EGL_NONE };
  EGLConfig cfg; EGLint n = 0; if (!eglChooseConfig(g_dpy, ca, &cfg, 1, &n) || n < 1) return 0;
  int docked = appletGetOperationMode() == AppletOperationMode_Console;
  g_winw = docked ? 1920 : 1280; g_winh = docked ? 1080 : 720;
  nwindowSetDimensions(nwindowGetDefault(), g_winw, g_winh);
  g_surf = eglCreateWindowSurface(g_dpy, cfg, (EGLNativeWindowType)nwindowGetDefault(), NULL); if (!g_surf) return 0;
  static const EGLint cx[] = { EGL_CONTEXT_MAJOR_VERSION_KHR, 3, EGL_CONTEXT_MINOR_VERSION_KHR, 3, EGL_CONTEXT_OPENGL_PROFILE_MASK_KHR, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT_KHR, EGL_NONE };
  g_ctx = eglCreateContext(g_dpy, cfg, EGL_NO_CONTEXT, cx); if (!g_ctx) return 0;
  if (!eglMakeCurrent(g_dpy, g_surf, g_surf, g_ctx)) return 0;
  eglSwapInterval(g_dpy, 1);
  return gl_load((void *(*)(const char *))eglGetProcAddress);
}
/* mesa can report 0x0 for the window surface before the first swap (seen on hardware: "[gl] surface 0x0", which made every
 * status screen drawn before the main loop invisible); fall back to the size we set. */
static void surf_size(EGLint *w, EGLint *h) {
  EGLint a = 0, b = 0; eglQuerySurface(g_dpy, g_surf, EGL_WIDTH, &a); eglQuerySurface(g_dpy, g_surf, EGL_HEIGHT, &b);
  *w = a > 0 ? a : g_winw; *h = b > 0 ? b : g_winh;
}
/* status screen shown while the disk image is extracted (xdf_prepare calls this after each file, redraw at most every ~100 ms) */
static void prep_progress(unsigned n, void *u) {
  static uint64_t last; uint64_t t = SDL_GetPerformanceCounter(); (void)u;
  if (last && t - last < SDL_GetPerformanceFrequency() / 10) return; last = t;
  char l2[80]; snprintf(l2, sizeof l2, "Checking / writing game files... %u", n);
  ov_message(g_ov, "PREPARING GAME DATA", l2);
  EGLint w, h; surf_size(&w, &h); gfx_draw(NULL, g_ov, 1, w, h); eglSwapBuffers(g_dpy, g_surf);
}
static void egl_destroy(void) {
  if (g_dpy) { eglMakeCurrent(g_dpy, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT); if (g_ctx) eglDestroyContext(g_dpy, g_ctx); if (g_surf) eglDestroySurface(g_dpy, g_surf); eglTerminate(g_dpy); }
}
static void shutdown_all(void) {
  cpu_boost(0); cfg_save(); log_printf("[exit] clean shutdown");
  if (g_audio) { SDL_CloseAudioDevice(g_audio); g_audio = 0; }
  log_stop(); SDL_Quit(); egl_destroy();
}
int main(int argc, char **argv) {
  { char lp[600]; int ln = log_open_numbered("/switch/chorensha/logs", lp, sizeof lp); if (!ln) freopen("/switch/chorensha/log.txt", "w", stderr); }
  setvbuf(stderr, NULL, _IOFBF, 1 << 16);   /* only the log writer thread writes to it */
  g_t0 = SDL_GetPerformanceCounter();
  menu_init("/switch/chorensha/settings.ini"); log_start();
  log_printf("[boot] Cho Ren Sha 68k, docked=%d", appletGetOperationMode() == AppletOperationMode_Console);
  if (!egl_create()) { fprintf(stderr, "EGL/GL init failed\n"); return 1; }
  if (!gfx_init()) return 1;
  EGLint w = 0, hh = 0; eglQuerySurface(g_dpy, g_surf, EGL_WIDTH, &w); eglQuerySurface(g_dpy, g_surf, EGL_HEIGHT, &hh);
  log_printf("[gl] surface %dx%d%s", (int)w, (int)hh, w > 0 && hh > 0 ? "" : " (not reported yet, using the window size)");
  surf_size(&w, &hh);
  ov_message(g_ov, "STARTING", "");   /* splash: first thing on screen */
  for (int i = 0; i < 2; i++) { gfx_draw(NULL, g_ov, 1, w, hh); eglSwapBuffers(g_dpy, g_surf); }
  log_printf("[audio] %s", audio_open() ? "open" : "FAILED (running without sound)");
  padConfigureInput(1, HidNpadStyleSet_NpadStandard); PadState pad; padInitializeDefault(&pad);
  char dir[512], err[256] = ""; const char *l1 = NULL, *l2 = NULL;
  int have = find_data(dir, sizeof dir, argc > 1 ? argv[1] : NULL) && data_complete(dir);
  if (!have && argc <= 1) {
    char x[600];
    if (find_xdf("/switch/chorensha", x, sizeof x)) {
      ov_message(g_ov, "PREPARING GAME DATA", "Extracting the disk image, this takes a few seconds...");
      for (int i = 0; i < 3; i++) { gfx_draw(NULL, g_ov, 1, w, hh); eglSwapBuffers(g_dpy, g_surf); }
      xdf_set_progress(prep_progress, NULL);
      int pr = prep_from_xdf("/switch/chorensha", err, sizeof err);
      xdf_set_progress(NULL, NULL);
      if (pr < 0) { l1 = "DISK IMAGE ERROR"; l2 = err; }
      else { snprintf(dir, sizeof dir, "/switch/chorensha/CRS68K"); have = data_complete(dir); }
    }
  }
  static char vl1[64], vl2[200];
  if (have && !l1 && argc <= 1) {
    ov_message(g_ov, "CHECKING GAME DATA", "Comparing the files with the disk image...");
    for (int i = 0; i < 2; i++) { gfx_draw(NULL, g_ov, 1, w, hh); eglSwapBuffers(g_dpy, g_surf); }
    xdf_set_progress(prep_progress, NULL);
    if (data_verify(dir, vl1, sizeof vl1, vl2, sizeof vl2) < 0) { l1 = vl1; l2 = vl2; }
    xdf_set_progress(NULL, NULL);
  }
  if (!have && !l1) {
    if (!find_data(dir, sizeof dir, argc > 1 ? argv[1] : NULL)) { l1 = "GAME DATA NOT FOUND"; l2 = "Put CH68_110.xdf (or the CRS68K folder) in sd:/switch/chorensha/ - + exits"; }
    else { l1 = "GAME DATA INCOMPLETE"; l2 = "XSP_DAT/PCM_DAT missing: use CH68_110.xdf or tools/xdf_extract.py - + exits"; }
  }
  if (l1) {
    log_printf("[data] %s: %s", l1, l2);
    ov_message(g_ov, l1, l2);
    while (appletMainLoop()) { padUpdate(&pad); if (padGetButtonsDown(&pad) & HidNpadButton_Plus) break; gfx_draw(NULL, g_ov, 1, w, hh); eglSwapBuffers(g_dpy, g_surf); }
    shutdown_all(); return 1;
  }
  log_printf("[data] %s", dir);
  { /* version choice: X68000 or Windows-style; each has its own settings file */
    int sel = launcher_load("/switch/chorensha/launcher.ini"); u64 prev = ~0ull;
    while (appletMainLoop()) {
      padUpdate(&pad); u64 h = padGetButtons(&pad), d = padGetButtonsDown(&pad); if (prev == ~0ull) { prev = h; d = 0; } prev = h;
      unsigned m = 0;
      if (d & (HidNpadButton_Up | HidNpadButton_StickLUp)) m |= MI_UP; if (d & (HidNpadButton_Down | HidNpadButton_StickLDown)) m |= MI_DOWN;
      if (d & (HidNpadButton_Left | HidNpadButton_StickLLeft)) m |= MI_LEFT; if (d & (HidNpadButton_Right | HidNpadButton_StickLRight)) m |= MI_RIGHT;
      if (d & HidNpadButton_A) m |= MI_OK;
      int go = launcher_update(&sel, m);
      launcher_draw(g_ov, sel); surf_size(&w, &hh); gfx_draw(NULL, g_ov, 1, w, hh); eglSwapBuffers(g_dpy, g_surf);
      if (go) break;
    }
    launcher_save("/switch/chorensha/launcher.ini", sel); g_profile = sel;
    menu_init(sel == PROF_WIN ? "/switch/chorensha/settings_windows.ini" : "/switch/chorensha/settings_x68000.ini");
    log_printf("[boot] version: %s", profile_name(sel));
    ov_message(g_ov, "STARTING", ""); gfx_draw(NULL, g_ov, 1, w, hh); eglSwapBuffers(g_dpy, g_surf);
  }
  int rc = x68_init(dir); log_printf("[init] x68_init = %d", rc); if (rc) { shutdown_all(); return 1; }
  x68_set_bgm_callback(bgm_event, NULL);
  while (appletMainLoop()) {
    app_set_focus(appletGetFocusState() == AppletFocusState_InFocus);
    if (!g_infocus) { svcSleepThread(16000000LL); continue; }
    padUpdate(&pad); u64 h = padGetButtons(&pad), d = padGetButtonsDown(&pad);
    int toggle = ((h & HidNpadButton_L) && (h & HidNpadButton_R) && (d & (HidNpadButton_L | HidNpadButton_R))) || (d & (HidNpadButton_ZL | HidNpadButton_ZR));   /* ZL / ZR or L+R: menu */
    unsigned mp = 0;
    if (d & (HidNpadButton_Up | HidNpadButton_StickLUp)) mp |= MI_UP; if (d & (HidNpadButton_Down | HidNpadButton_StickLDown)) mp |= MI_DOWN;
    if (d & (HidNpadButton_Left | HidNpadButton_StickLLeft)) mp |= MI_LEFT; if (d & (HidNpadButton_Right | HidNpadButton_StickLRight)) mp |= MI_RIGHT;
    if (d & HidNpadButton_A) mp |= MI_OK; if (d & HidNpadButton_B) mp |= MI_BACK;
    unsigned b = 0; HidAnalogStickState ls = padGetStickPos(&pad, 0);
    if (h & (HidNpadButton_Up | HidNpadButton_StickLUp) || ls.y > 16000) b |= X68_UP; if (h & (HidNpadButton_Down | HidNpadButton_StickLDown) || ls.y < -16000) b |= X68_DOWN;
    if (h & (HidNpadButton_Left | HidNpadButton_StickLLeft) || ls.x < -16000) b |= X68_LEFT; if (h & (HidNpadButton_Right | HidNpadButton_StickLRight) || ls.x > 16000) b |= X68_RIGHT;
    if (h & (HidNpadButton_A | (g_cfg.layout == 2 ? HidNpadButton_X : 0))) b |= X68_A; if (h & (HidNpadButton_B | (g_cfg.layout == 2 ? HidNpadButton_Y : 0))) b |= X68_B;
    if (h & HidNpadButton_Plus) b |= X68_START; if (h & HidNpadButton_Minus) b |= X68_SELECT;   /* + = START (pause), - = SELECT; hold both = give up */
    g_speed_req = (h & HidNpadButton_StickR) ? 1 : (h & HidNpadButton_StickL) ? 2 : 0;   /* hold R3: fast-forward, L3: slow motion */
    surf_size(&w, &hh);
    int quit = app_step(b, mp, toggle, w, hh);
    eglSwapBuffers(g_dpy, g_surf);
    if (quit) break;
  }
  shutdown_all();
  return 0;
}
#else
int main(int argc, char **argv) {
  g_t0 = SDL_GetPerformanceCounter(); menu_init("chorensha_settings.ini"); { const char *ld = getenv("X68_LOGDIR"); char lp[600]; if (ld) log_open_numbered(ld, lp, sizeof lp); } log_start();
  if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) != 0) { fprintf(stderr, "SDL: %s\n", SDL_GetError()); return 1; }
  SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3); SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 3); SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
  int winw = getenv("X68_WINW") ? atoi(getenv("X68_WINW")) : 960, winh = getenv("X68_WINH") ? atoi(getenv("X68_WINH")) : 720;
  SDL_Window *win = SDL_CreateWindow("Cho Ren Sha 68k", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED, winw, winh, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE);
  if (!win) { fprintf(stderr, "window: %s\n", SDL_GetError()); return 1; }
  SDL_GLContext ctx = SDL_GL_CreateContext(win); if (!ctx) { fprintf(stderr, "GL: %s\n", SDL_GetError()); return 1; }
  SDL_GL_SetSwapInterval(1);
  if (!gl_load(SDL_GL_GetProcAddress) || !gfx_init()) return 1;
  log_printf("[audio] %s", audio_open() ? "open" : "none");
  char dir[512], err[256] = ""; int have = find_data(dir, sizeof dir, argc > 1 ? argv[1] : NULL) && data_complete(dir);
  if (!have && argc <= 1 && prep_from_xdf(".", err, sizeof err) < 0) { fprintf(stderr, "disk image error: %s\n", err); return 1; }
  if (!have && argc <= 1) { snprintf(dir, sizeof dir, "./CRS68K"); have = data_complete(dir); }
  if (have && argc <= 1) { char a[64], b[200]; if (data_verify(dir, a, sizeof a, b, sizeof b) < 0) { fprintf(stderr, "%s: %s\n", a, b); return 1; } }
  if (!have) { fprintf(stderr, "usage: chorensha [path/to/CRS68K]   (or put CH68_110.xdf in the current folder; game data missing or incomplete)\n"); return 1; }
  { int sel = getenv("X68_VERSION") ? atoi(getenv("X68_VERSION")) : launcher_load("chorensha_launcher.ini");   /* PC: version from X68_VERSION (0 X68000, 1 Windows-style) */
    if (sel < 0 || sel >= PROF_COUNT) sel = PROF_X68; g_profile = sel;
    menu_init(sel == PROF_WIN ? "chorensha_settings_windows.ini" : "chorensha_settings_x68000.ini"); log_printf("[boot] version: %s", profile_name(sel)); }
  int rc = x68_init(dir); log_printf("[init] x68_init = %d", rc); if (rc) return 1;
  x68_set_bgm_callback(bgm_event, NULL);
  SDL_GameController *gc = NULL; for (int i = 0; i < SDL_NumJoysticks(); i++) if (SDL_IsGameController(i)) { gc = SDL_GameControllerOpen(i); break; }
  int maxframes = getenv("X68_MAXFRAMES") ? atoi(getenv("X68_MAXFRAMES")) : 0; const char *shot = getenv("X68_SHOT");
  int quit = 0, first = 1; unsigned prev_gc = 0;
  while (!quit) {
    unsigned mp = 0; int toggle = 0;
    SDL_Event e; while (SDL_PollEvent(&e)) { if (e.type == SDL_QUIT) quit = 1;
      if (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_FOCUS_LOST) app_set_focus(0);
      if (e.type == SDL_WINDOWEVENT && e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) app_set_focus(1);
      if (e.type == SDL_KEYDOWN && !e.key.repeat) { SDL_Keycode k = e.key.keysym.sym;
        if (k == SDLK_ESCAPE || k == SDLK_F10) toggle = 1;
        if (k == SDLK_UP) mp |= MI_UP; if (k == SDLK_DOWN) mp |= MI_DOWN; if (k == SDLK_LEFT) mp |= MI_LEFT; if (k == SDLK_RIGHT) mp |= MI_RIGHT;
        if (k == SDLK_RETURN || k == SDLK_z) mp |= MI_OK; if (k == SDLK_x || k == SDLK_BACKSPACE) mp |= MI_BACK; } }
    if (getenv("X68_FPS")) g_cfg.fps = 1;   /* test hook: FPS counter on */
    if (first && getenv("X68_MENU") && (int)x68_frames() >= atoi(getenv("X68_MENU"))) { toggle = 1; first = 0; }   /* test hook: open the menu at frame N */
    const Uint8 *k = SDL_GetKeyboardState(NULL); unsigned b = 0;
    if (k[SDL_SCANCODE_UP]) b |= X68_UP; if (k[SDL_SCANCODE_DOWN]) b |= X68_DOWN; if (k[SDL_SCANCODE_LEFT]) b |= X68_LEFT; if (k[SDL_SCANCODE_RIGHT]) b |= X68_RIGHT;
    g_speed_req = k[SDL_SCANCODE_TAB] ? 1 : k[SDL_SCANCODE_F6] ? 2 : 0; if (getenv("X68_TEST_SPEED") && (int)x68_frames() > 2600) g_speed_req = atoi(getenv("X68_TEST_SPEED"));   /* test hook */   /* hold Tab: fast-forward, F6: slow motion */
    if (k[SDL_SCANCODE_Z]) b |= X68_A; if (k[SDL_SCANCODE_X]) b |= X68_B; if (k[SDL_SCANCODE_RETURN]) b |= X68_START; if (k[SDL_SCANCODE_RSHIFT] || k[SDL_SCANCODE_BACKSPACE]) b |= X68_SELECT;
    if (gc) {
      unsigned g = 0; /* menu bits: 1 up 2 down 4 left 8 right 16 A 32 B 64 L 128 R */
      if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_UP)) g |= 1; if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_DOWN)) g |= 2;
      if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_LEFT)) g |= 4; if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_DPAD_RIGHT)) g |= 8;
      if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_A)) g |= 16; if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_B)) g |= 32;
      if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_LEFTSHOULDER)) g |= 64; if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_RIGHTSHOULDER)) g |= 128;
      if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_START)) b |= X68_START; if (SDL_GameControllerGetButton(gc, SDL_CONTROLLER_BUTTON_BACK)) b |= X68_SELECT;   /* as + / - on the Switch */
      if (SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 16000) g |= 256; if (SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > 16000) g |= 512;
      unsigned dn = g & ~prev_gc; prev_gc = g; mp |= dn & 63; if (((g & 192) == 192 && (dn & 192)) || (dn & 768)) toggle = 1;   /* triggers or L+R: menu (as ZL / ZR on the Switch) */
      if (g & 1) b |= X68_UP; if (g & 2) b |= X68_DOWN; if (g & 4) b |= X68_LEFT; if (g & 8) b |= X68_RIGHT; if (g & 16) b |= X68_A; if (g & 32) b |= X68_B;
      int ax = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTX), ay = SDL_GameControllerGetAxis(gc, SDL_CONTROLLER_AXIS_LEFTY);
      if (ax < -16000) b |= X68_LEFT; if (ax > 16000) b |= X68_RIGHT; if (ay < -16000) b |= X68_UP; if (ay > 16000) b |= X68_DOWN;
      }
    { static int tf_done, tf_away;   /* test hook X68_TEST_FOCUS=N: lose focus at frame N for 30 loop turns */
      if (!tf_done && getenv("X68_TEST_FOCUS") && (int)x68_frames() >= atoi(getenv("X68_TEST_FOCUS"))) { tf_done = 1; tf_away = 30; app_set_focus(0); }
      if (!g_infocus) { SDL_Delay(16); if (tf_away && --tf_away == 0) app_set_focus(1); continue; } }
    int w, h; SDL_GL_GetDrawableSize(win, &w, &h);
    if (app_step(b, mp, toggle, w, h)) quit = 1;
    static int mfr; int last = (maxframes && (int)x68_frames() >= maxframes) || (getenv("X68_MENU") && menu_is_open() && ++mfr > 3);
    if (last && shot) {   /* test hook: window contents (menu overlay included) as PPM */
      uint8_t *px = malloc((size_t)w * h * 4); glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px);
      FILE *f = fopen(shot, "wb"); if (f) { fprintf(f, "P6\n%d %d\n255\n", w, h); for (int y = h - 1; y >= 0; y--) for (int x = 0; x < w; x++) fwrite(px + ((size_t)y * w + x) * 4, 1, 3, f); fclose(f); } free(px);
    }
    if (getenv("X68_FAKEVSYNC")) {   /* test hook: hold each swap to a 60 Hz grid with +-1 ms jitter, like a vsynced display */
      static double nx; double per = 1.0 / 60.0, t = now_s(); if (nx == 0 || t > nx + per) nx = t;
      while ((t = now_s()) < nx + ((rand() % 3) - 1) * 0.001) SDL_Delay(0); nx += per; }
    SDL_GL_SwapWindow(win);
    if (last) break;
  }
  cfg_save(); log_printf("[exit] clean shutdown"); log_stop();
  if (g_audio) SDL_CloseAudioDevice(g_audio);
  SDL_GL_DeleteContext(ctx); SDL_DestroyWindow(win); SDL_Quit();
  return 0;
}
#endif
