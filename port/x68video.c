/* x68video.c: software compositor (graphics pages, sprites, text) with per-raster-band state. */
#include <string.h>
#include "x68core.h"

static int g_splimit = 32;
void x68_set_sprite_limit(int n) { g_splimit = n < 0 ? 0 : n; }
static int g_vs_max; static unsigned g_vs_drop;   /* since the last x68_video_stats call */
void x68_video_stats(int *max_per_line, unsigned *dropped) { *max_per_line = g_vs_max; *dropped = g_vs_drop; g_vs_max = 0; g_vs_drop = 0; }
static inline unsigned w16(const uint8_t *p) { return (p[0] << 8) | p[1]; }
static inline uint32_t rgbw(unsigned v) {
  unsigned g = (v >> 11) & 31, r = (v >> 6) & 31, b = (v >> 1) & 31;
  return 0xFF000000u | ((b << 3 | b >> 2) << 16) | ((g << 3 | g >> 2) << 8) | (r << 3 | r >> 2);
}
static inline uint32_t rgb(const uint8_t *pal, int i) {
  unsigned v = w16(pal + 2 * i), g = (v >> 11) & 31, r = (v >> 6) & 31, b = (v >> 1) & 31;
  return 0xFF000000u | ((b << 3 | b >> 2) << 16) | ((g << 3 | g >> 2) << 8) | (r << 3 | r >> 2);
}

static void render_rows(const x68_band_t *bd, const uint8_t *m, uint32_t *out, int y0, int y1) {
  const uint8_t *cr = bd->crtc;
  unsigned vc1 = bd->vc1, vc2 = bd->vc2;
  /* VC R2 SON/TON; EB0808 bit 9 (sprite/BG display, bd->bgctl): XSP clears it at vblank and its raster IRQ sets it again, so it is off in the top band. */
  int sp_on = (vc2 & 0x40) != 0 && (bd->bgctl & 0x200) != 0, tx_on = (vc2 & 0x20) != 0;
  /* layer ranks: GR bits 9:8, TX bits 11:10, SP bits 13:12 (lower = nearer); ties: TX, SP, GR */
  int rk[3] = { (vc1 >> 10) & 3, (vc1 >> 12) & 3, (vc1 >> 8) & 3 };   /* 0=TX 1=SP 2=GR */
  int ord[3] = { 0, 1, 2 };
  for (int i = 0; i < 3; i++) for (int j = i + 1; j < 3; j++) if (rk[ord[j]] < rk[ord[i]]) { int t = ord[i]; ord[i] = ord[j]; ord[j] = t; }
  int pord[4] = { 0, 1, 2, 3 };
  for (int i = 0; i < 4; i++) for (int j = i + 1; j < 4; j++) if (((vc1 >> (2 * pord[j])) & 3) < ((vc1 >> (2 * pord[i])) & 3)) { int t = pord[i]; pord[i] = pord[j]; pord[j] = t; }
  int gmode = bd->vc0 & 3;
  int p8[2] = { 0, 1 }; if (((vc1 >> 4) & 3) < (vc1 & 3)) { p8[0] = 1; p8[1] = 0; }   /* 256 colours: page 0 rank = VC R1 bits 1:0, page 1 = bits 5:4 */
  unsigned gsx[4], gsy[4];
  for (int p = 0; p < 4; p++) { gsx[p] = w16(cr + 2 * (12 + 2 * p)) & 0x1ff; gsy[p] = w16(cr + 2 * (13 + 2 * p)) & 0x1ff; }
  unsigned tx0 = w16(cr + 2 * 10) & 0x3ff, ty0 = w16(cr + 2 * 11) & 0x3ff;
  uint32_t gr[X68_W]; uint16_t tx[X68_W], sp[X68_W];
  for (int y = y0; y < y1; y++) {
    memset(sp, 0, sizeof sp); memset(tx, 0, sizeof tx);
    /* graphics pages. gr[] holds a palette index (16/256-colour modes) or, in 65536-colour mode, the direct colour word | 0x10000 */
    if (gmode == 1) {                                     /* 256 colours: page 0 = C00000 (scroll R12/R13, GS0), page 1 = C80000 (scroll R16/R17, GS2); pixel = low byte */
      for (int x = 0; x < X68_W; x++) {
        int c = 0;
        for (int k = 0; k < 2 && !c; k++) { int p = p8[k]; if (!(vc2 & (1u << (2 * p)))) continue;
          c = m[0xC00000 + p * 0x80000 + ((y + gsy[2 * p]) & 511) * 1024 + ((x + gsx[2 * p]) & 511) * 2 + 1]; }
        gr[x] = c;
      }
    } else if (gmode == 3) {                              /* 65536 colours: one page at C00000, scroll R12/R13 */
      for (int x = 0; x < X68_W; x++) { unsigned v = (vc2 & 0x0F) ? w16(m + 0xC00000 + ((y + gsy[0]) & 511) * 1024 + ((x + gsx[0]) & 511) * 2) : 0; gr[x] = v ? 0x10000 | v : 0; }
    } else
    for (int x = 0; x < X68_W; x++) {
      int c = 0;
      for (int k = 0; k < 4 && !c; k++) { int p = pord[k]; if (!(vc2 & (1u << p))) continue; unsigned v = w16(m + 0xC00000 + ((y + gsy[p]) & 511) * 2048 + ((x + gsx[p]) & 511) * 2); c = (v >> (4 * p)) & 15; }
      gr[x] = c;
    }
    /* text */
    if (tx_on) { unsigned Y = (y + ty0) & 1023;
      for (int x = 0; x < X68_W; x++) { unsigned X = (x + tx0) & 1023, o = Y * 128 + (X >> 3), bit = 7 - (X & 7); int c = 0;
        for (int p = 0; p < 4; p++) c |= ((m[0xE00000 + p * 0x20000 + o] >> bit) & 1) << p;
        tx[x] = c ? 256 + c : 0; } }
    /* sprites: low number on top. The hardware shows at most g_splimit sprites on one line: the lowest-numbered ones that are on the
     * line with priority (PRW) != 0, counting those off the left/right edge too (as XEiJ, checked there on a real X68030). */
    int lst[128], cnt = 0;
    if (sp_on) for (int n = 0; n < 128; n++) {
      const uint8_t *a = bd->spr + 8 * n;
      if (!(w16(a + 6) & 3)) continue;
      int ty = y - ((int)(w16(a + 2) & 0x3ff) - 16); if (ty < 0 || ty > 15) continue;
      if (!g_splimit || cnt < g_splimit) lst[cnt] = n;
      cnt++;
    }
    if (cnt > g_vs_max) g_vs_max = cnt;
    if (g_splimit && cnt > g_splimit) { g_vs_drop += (unsigned)(cnt - g_splimit); cnt = g_splimit; }
    for (int k = cnt - 1; k >= 0; k--) {
      int n = lst[k]; const uint8_t *a = bd->spr + 8 * n;
      int sx = (int)(w16(a) & 0x3ff) - 16, sy = (int)(w16(a + 2) & 0x3ff) - 16; unsigned ct = w16(a + 4);
      int ty = y - sy;
      int fh = ct & 0x4000, fv = ct & 0x8000, pal = (ct >> 8) & 15; const uint8_t *base = m + 0xEB8000 + (ct & 0xff) * 128;
      int yy = fv ? 15 - ty : ty;
      for (int tx_ = 0; tx_ < 16; tx_++) {
        int X = sx + tx_; if (X < 0 || X >= X68_W) continue;
        int xx = fh ? 15 - tx_ : tx_;
        int q = ((xx >> 3) << 1) | (yy >> 3);              /* quadrants stored TL, BL, TR, BR */
        uint8_t byte = base[q * 32 + (yy & 7) * 4 + ((xx & 7) >> 1)];
        int c = (xx & 1) ? (byte & 15) : (byte >> 4);
        if (c) sp[X] = 256 + pal * 16 + c;
      }
    }
    for (int x = 0; x < X68_W; x++) {
      uint32_t px = 0xFF000000u;
      for (int k = 0; k < 3; k++) {
        int l = ord[k];
        if (l == 0 && tx[x]) { px = rgb(bd->tpal, tx[x] - 256); break; }
        if (l == 1 && sp[x]) { px = rgb(bd->tpal, sp[x] - 256); break; }
        if (l == 2 && gr[x]) { px = (gr[x] & 0x10000) ? rgbw(gr[x] & 0xFFFF) : rgb(bd->gpal, gr[x]); break; }
      }
      out[y * X68_W + x] = px;
    }
  }
}

void x68_render(uint32_t *out) {
  const x68_frame_t *f = x68_frame(); const uint8_t *m = x68_mem();
  int start[X68_MAXBANDS + 1];
  for (int i = 0; i < f->nbands; i++) {
    int r6 = (int)w16(f->band[i].crtc + 12);
    int row = (i == 0) ? 0 : (f->band[i].line_start - r6) / 2;
    if (row < 0) row = 0; if (row > X68_H) row = X68_H;
    if (i && row < start[i - 1]) row = start[i - 1];
    start[i] = row;
  }
  start[f->nbands] = X68_H;
  memset(out, 0, X68_W * X68_H * 4);
  for (int i = 0; i < f->nbands; i++) if (start[i + 1] > start[i]) render_rows(&f->band[i], m, out, start[i], start[i + 1]);
}
