/* pngdec.h: minimal PNG decoder for the app's own embedded images (8-bit RGB / RGBA, non-interlaced; inflate via puff.c). */
#ifndef PNGDEC_H
#define PNGDEC_H
#include <stddef.h>
#include <stdint.h>
/* returns malloc'd RGBA pixels (premultiplied alpha, R in the low byte like menu.c's RGBA()), or NULL if the file is not supported. */
uint32_t *png_decode_rgba(const uint8_t *png, size_t n, int *w, int *h);
#endif
