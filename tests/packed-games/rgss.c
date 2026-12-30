/* The RGSS engine's image code with packed pictures: rgss LIST GAME (see run.sh). */
#include <assert.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "SDL_surface.h"
#include "SDL_error.h"
#include "SDL_image.h"
#include "SDL_rwops.h"
#include <webp/decode.h>
void vitaImageFailure(const char *stage, unsigned w, unsigned h, size_t n) { (void)stage; (void)w; (void)h; (void)n; }
static char error[256];
int SDL_SetError(const char *f, ...) { va_list a; va_start(a, f); vsnprintf(error, sizeof error, f, a); va_end(a); return -1; }
const char *SDL_GetError(void) { return error; }
Sint64 SDL_RWsize(SDL_RWops *s) { return s->size(s); }
Sint64 SDL_RWseek(SDL_RWops *s, Sint64 n, int w) { return s->seek(s, n, w); }
size_t SDL_RWread(SDL_RWops *s, void *p, size_t n, size_t c) { return s->read(s, p, n, c); }
int SDL_RWclose(SDL_RWops *s) { return s->close(s); }
static unsigned char *bytes;
static size_t length, position;
static Sint64 size_fn(SDL_RWops *s) { (void)s; return (Sint64)length; }
static Sint64 seek_fn(SDL_RWops *s, Sint64 n, int w) { (void)s; position = (w == RW_SEEK_CUR ? position : 0) + (size_t)n; return (Sint64)position; }
static size_t read_fn(SDL_RWops *s, void *p, size_t n, size_t c) {
    size_t want = n * c; (void)s;
    if (want > length - position) want = length - position;
    memcpy(p, bytes + position, want); position += want; return want / n;
}
static int close_fn(SDL_RWops *s) { (void)s; return 0; }
static SDL_Surface *decode(void) {
    SDL_RWops s; memset(&s, 0, sizeof s);
    s.size = size_fn; s.seek = seek_fn; s.read = read_fn; s.close = close_fn; position = 0; error[0] = 0;
    return IMG_LoadTyped_RW(&s, 1, "PNG");
}
static unsigned char *slurp(const char *path, size_t *n) {
    FILE *f = fopen(path, "rb"); unsigned char *p; long size;
    if (!f) { fprintf(stderr, "cannot open %s\n", path); abort(); }
    fseek(f, 0, SEEK_END); size = ftell(f); rewind(f); p = malloc((size_t)size + 1);
    assert(fread(p, 1, (size_t)size, f) == (size_t)size); fclose(f); *n = (size_t)size; return p;
}
/* The shim is built with WebPDecode renamed to this: one call can be told that memory ran out. */
static int no_memory;
VP8StatusCode test_webp_decode(const uint8_t *data, size_t size, WebPDecoderConfig *config) {
    if (no_memory) return VP8_STATUS_OUT_OF_MEMORY;
    return WebPDecode(data, size, config);
}
int main(int argc, char **argv) {
    char line[4096]; int count = 0, webps = 0; FILE *list;
    assert(argc == 3); list = fopen(argv[1], "r"); assert(list);
    while (fgets(line, sizeof line, list)) {
        char *want_path = strchr(line, '\t'), path[4096]; size_t n, i, full; double sum = 0;
        unsigned char *want; SDL_Surface *s; int y, k;
        *want_path++ = 0; want_path[strcspn(want_path, "\n")] = 0;
        snprintf(path, sizeof path, "%s/%s", argv[2], line);
        bytes = slurp(path, &length); want = slurp(want_path, &n); s = decode();
        if (!s) { fprintf(stderr, "%s: %s\n", line, error); return 1; }
        assert((size_t)s->w * s->h * 4 == n);
        for (y = 0; y < s->h; ++y) for (i = 0; i < (size_t)s->w; ++i) {
            const unsigned char *a = (unsigned char *)s->pixels + (size_t)y * s->pitch + i * 4, *b = want + ((size_t)y * s->w + i) * 4;
            for (k = 0; k < 4; ++k) { const double d = (k < 3 ? (a[k] * a[3] - b[k] * b[3]) / 255. : a[3] - b[3]); sum += d * d; }
        }
        if (sum / n > 65025. / 630.) { fprintf(stderr, "%s: too different (%.1f)\n", line, sum / n); return 1; }   /* 28 dB */
        SDL_FreeSurface(s);
        if (!memcmp(bytes, "RIFF", 4)) {   /* the engine frees memory and tries again on these words */
            no_memory = 1; assert(!decode() && strstr(error, "out of memory")); no_memory = 0; ++webps;
            bytes[length / 2] ^= 0x55; bytes[20] ^= 0x55; s = decode(); assert(s || !strstr(error, "out of memory")); if (s) SDL_FreeSurface(s);
            bytes[length / 2] ^= 0x55; bytes[20] ^= 0x55;
        }
        full = length;   /* cut off or changed: an error or a picture, never a crash */
        for (k = 1; k < 12; ++k) { length = full * k / 12; s = decode(); if (s) SDL_FreeSurface(s); else assert(error[0]); }
        length = full;
        for (k = 0; k < 40; ++k) {
            const size_t at = 28 + (size_t)k * 7919 % (full - 28); bytes[at] ^= 0x55; s = decode(); if (s) SDL_FreeSurface(s); bytes[at] ^= 0x55;
        }
        free(bytes); free(want); ++count;
    }
    fclose(list); assert(count > 10 && webps);
    printf("rgss: %d pictures decoded\n", count);
    return 0;
}
