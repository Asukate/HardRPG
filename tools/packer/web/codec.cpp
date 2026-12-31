// The packer's encoders for the browser: the same picture and audio code as the PC tool (encode.cpp + audio_encode.h),
// plus zstd for data, which the PC tool takes from Python.
// Copyright (C) 2026 Asukate - GNU General Public License v3.
#include "../encode.cpp"

extern "C" {
void *hp_alloc(uint32_t n) { return malloc(n); }

// One zstd frame at the level of the PC tool. Returns its size, 0 on failure.
uint32_t hp_zstd(const uint8_t *in, uint32_t n, uint8_t **out) {
    const size_t room = ZSTD_compressBound(n);
    if (!(*out = (uint8_t *)malloc(room))) return 0;
    ZSTD_CCtx *c = ZSTD_createCCtx();
    if (!c) return 0;
    ZSTD_CCtx_setParameter(c, ZSTD_c_compressionLevel, 19);
    ZSTD_CCtx_setParameter(c, ZSTD_c_checksumFlag, 1);   // a flipped bit on the card is noticed (hpak.h)
    const size_t r = ZSTD_compress2(c, *out, room, in, n);
    ZSTD_freeCCtx(c);
    return ZSTD_isError(r) ? 0 : (uint32_t)r;
}
int hp_unzstd(const uint8_t *in, uint32_t n, uint8_t *out, uint32_t size) {
    return ZSTD_decompress(out, size, in, n) == size;
}
// What is seen on the Vita of a picture in the package: straight RGBA, w x h.
int hp_shown(const uint8_t *in, uint32_t n, int32_t w, int32_t h, uint8_t **out) {
    int sw = 0, sh = 0;
    Buf b;
    HpicInfo i;
    if (hpic_info(in, n, &i)) {   // the stored pixels, which the Vita stretches itself
        sw = i.storedWidth; sh = i.storedHeight;
        b.resize((size_t)sw * sh * 4);
        struct Ctx { uint8_t *p; int w; } c{b.data(), sw};
        if (!hpic_decode_stored(in, n, 64, [](void *p, int y, int) -> uint8_t * {
                return ((Ctx *)p)->p + (size_t)y * ((Ctx *)p)->w * 4; }, nullptr, &c)) return 0;
    } else b = decodeAny(in, n, sw, sh);
    if (b.empty()) return 0;
    b = scale(b, sw, sh, w, h);
    *out = (uint8_t *)malloc(b.size());
    memcpy(*out, b.data(), b.size());
    return 1;
}
}
