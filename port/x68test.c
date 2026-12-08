/* x68test: headless runner. usage: x68test <gamedir> <frames> <dump_every> <prefix> [wav]
 * env X68_INPUT="from-to:bits,..." holds joystick bits (X68_* values, hex) for frames from..to; X68_SPLIMIT=n sprites per line (0 off);
 * X68_BGM_MDX=1 plays the music from the .MDX files (as the app's MDX setting); X68_OUTWAV=path writes the mixed 48 kHz output. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdarg.h>
#include "x68core.h"
void log_printf(const char *fmt, ...) { va_list ap; va_start(ap, fmt); vfprintf(stderr, fmt, ap); va_end(ap); fputc('\n', stderr); }   /* the app's version is in menu.c */
static void bgm(int ev, const char *mdx, const char *mdc, void *u) {
  (void)u; fprintf(stderr, "[bgm] %s %s\n", ev == X68_BGM_PLAY ? "play" : ev == X68_BGM_STOP ? "stop" : "fade", ev == X68_BGM_PLAY ? (mdc ? mdc : "?") : "");
  if (ev == X68_BGM_PLAY) aud_bgm_play(mdx); else if (ev == X68_BGM_STOP) aud_bgm_stop(); else aud_bgm_fade(ev - X68_BGM_FADE);
}
static void wav_hdr(FILE *f, unsigned frames) {
  unsigned v[] = { 0x46464952, 36 + frames * 4, 0x45564157, 0x20746d66, 16, 0x00020001, 48000, 48000 * 4, 0x00100004, 0x61746164, frames * 4 };
  fwrite(v, 4, 11, f);   /* little-endian host */
}
int main(int argc, char **argv) {
  if (argc < 5) { fprintf(stderr, "usage: x68test gamedir frames dump_every prefix [wav]\n"); return 1; }
  int rc = x68_init(argv[1]); if (rc) { fprintf(stderr, "init failed %d\n", rc); return 1; }
  if (argc > 5) aud_capture(1);
  int n = atoi(argv[2]), every = atoi(argv[3]); static uint32_t img[X68_W * X68_H];
  x68_set_bgm_callback(bgm, NULL); if (getenv("X68_BGM_MDX")) aud_set_bgm_mdx(atoi(getenv("X68_BGM_MDX")));
  FILE *ow = getenv("X68_OUTWAV") ? fopen(getenv("X68_OUTWAV"), "wb") : NULL; unsigned owf = 0; if (ow) wav_hdr(ow, 0);
  const char *inp = getenv("X68_INPUT"); if (getenv("X68_SPLIMIT")) x68_set_sprite_limit(atoi(getenv("X68_SPLIMIT")));
  for (int i = 0; i < n && x68_alive(); i++) {
    unsigned in = 0; for (const char *q = inp; q && *q; ) { int a, b; unsigned v; if (sscanf(q, "%d-%d:%x", &a, &b, &v) == 3 && i >= a && i <= b) in = v; q = strchr(q, ','); if (q) q++; }
    x68_set_input(in);
    x68_run_frame();
    if (ow) { static int16_t buf[8192]; aud_sync(); int k = aud_available(48000); while (k > 0) { int m = aud_read(buf, k > 4096 ? 4096 : k, 48000); if (m <= 0) break; fwrite(buf, 4, m, ow); owf += m; k -= m; } }
    if (every && i % every == 0) { char fn[400]; snprintf(fn, sizeof fn, "%s_%05d.ppm", argv[4], i); FILE *f = fopen(fn, "wb"); x68_render(img);
      fprintf(f, "P6\n256 256\n255\n"); for (int k = 0; k < X68_W * X68_H; k++) { fputc(img[k] & 255, f); fputc((img[k] >> 8) & 255, f); fputc((img[k] >> 16) & 255, f); } fclose(f);
      if (i % (every * 4) == 0) fprintf(stderr, "frame %d bands %d\n", i, x68_frame()->nbands); }
  }
  fprintf(stderr, "end: frames=%u alive=%d\n", x68_frames(), x68_alive());
  if (argc > 5) aud_write_wav(argv[5]);
  if (ow) { fseek(ow, 0, SEEK_SET); wav_hdr(ow, owf); fclose(ow); }
  return 0;
}
