/* pngdec.c: see pngdec.h. Only what images/*.png need: bit depth 8, colour type 2 (RGB) or 6 (RGBA), no interlace. */
#include <stdlib.h>
#include <string.h>
#include "pngdec.h"
#include "puff.h"

static uint32_t be32(const uint8_t *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
static int paeth(int a, int b, int c) { int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c); return pa <= pb && pa <= pc ? a : pb <= pc ? b : c; }

uint32_t *png_decode_rgba(const uint8_t *png, size_t n, int *w, int *h) {
  static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 13, 10, 26, 10 };
  if (n < 33 || memcmp(png, sig, 8) || memcmp(png + 12, "IHDR", 4)) return NULL;
  uint32_t W = be32(png + 16), H = be32(png + 20); int depth = png[24], ct = png[25], il = png[28];
  if (!W || !H || W > 4096 || H > 4096 || depth != 8 || (ct != 2 && ct != 6) || il) return NULL;
  int bpp = ct == 6 ? 4 : 3; size_t stride = (size_t)W * bpp, raw_n = (stride + 1) * H;
  /* concatenate IDAT */
  size_t zn = 0, pos = 8; uint8_t *z = NULL;
  while (pos + 12 <= n) {
    uint32_t len = be32(png + pos); if (len > n - pos - 12) break;
    if (!memcmp(png + pos + 4, "IDAT", 4)) { uint8_t *t = realloc(z, zn + len); if (!t) { free(z); return NULL; } z = t; memcpy(z + zn, png + pos + 8, len); zn += len; }
    if (!memcmp(png + pos + 4, "IEND", 4)) break;
    pos += 12 + len;
  }
  if (zn < 2) { free(z); return NULL; }
  uint8_t *raw = malloc(raw_n); if (!raw) { free(z); return NULL; }
  unsigned long dl = raw_n, sl = zn - 2;   /* skip the 2-byte zlib header; puff does raw deflate */
  int r = puff(raw, &dl, z + 2, &sl); free(z);
  if (r || dl != raw_n) { free(raw); return NULL; }
  uint32_t *out = malloc((size_t)W * H * 4); if (!out) { free(raw); return NULL; }
  for (uint32_t y = 0; y < H; y++) {
    uint8_t *row = raw + y * (stride + 1), *cur = row + 1, *prev = y ? raw + (y - 1) * (stride + 1) + 1 : NULL; int f = row[0];
    for (size_t i = 0; i < stride; i++) {
      int a = i >= (size_t)bpp ? cur[i - bpp] : 0, b = prev ? prev[i] : 0, c = prev && i >= (size_t)bpp ? prev[i - bpp] : 0;
      switch (f) { case 0: break; case 1: cur[i] += a; break; case 2: cur[i] += b; break; case 3: cur[i] += (a + b) >> 1; break; case 4: cur[i] += paeth(a, b, c); break; default: free(raw); free(out); return NULL; }
    }
    for (uint32_t x = 0; x < W; x++) {
      const uint8_t *p = cur + x * bpp; unsigned al = bpp == 4 ? p[3] : 255;
      out[y * W + x] = (p[0] * al / 255) | (p[1] * al / 255) << 8 | (p[2] * al / 255) << 16 | al << 24;
    }
  }
  free(raw); *w = (int)W; *h = (int)H; return out;
}
