// The packer's encoders for the browser: the same picture code as the PC tool (encode.cpp),
// plus zstd for data and libvorbis for music, which the PC tool takes from Python and ffmpeg.
// Copyright (C) 2026 Asukate - GNU General Public License v3.
#include "../encode.cpp"
#include <vorbis/vorbisenc.h>
#define OV_EXCLUDE_STATIC_CALLBACKS
#include <vorbis/vorbisfile.h>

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

struct Mem { const uint8_t *p; int64_t n, at; };
static size_t memRead(void *d, size_t s, size_t k, void *u) {
    Mem *m = (Mem *)u;
    const int64_t n = std::min<int64_t>((int64_t)(s * k), m->n - m->at);
    memcpy(d, m->p + m->at, (size_t)n);
    m->at += n;
    return s ? (size_t)n / s : 0;
}
static int memSeek(void *u, ogg_int64_t o, int whence) {
    Mem *m = (Mem *)u;
    const int64_t t = o + (whence == SEEK_SET ? 0 : whence == SEEK_CUR ? m->at : m->n);
    if (t < 0 || t > m->n) return -1;
    m->at = t;
    return 0;
}
static long memTell(void *u) { return (long)((Mem *)u)->at; }

// Ogg music above 128 kbit/s again at about 96 kbit/s, with the same rate, length and tags
// (loop points are sample numbers). Returns 0 when it is not worth it or not possible.
uint32_t hp_ogg(const uint8_t *in, uint32_t n, uint8_t **result) {
    Mem m{in, n, 0};
    OggVorbis_File f;
    if (ov_open_callbacks(&m, &f, nullptr, 0, {memRead, memSeek, nullptr, memTell}) < 0) return 0;
    const vorbis_info *vi = ov_info(&f, -1);
    const int64_t samples = ov_pcm_total(&f, -1);
    const int channels = vi->channels;
    const long rate = vi->rate;
    Buf out;
    vorbis_info ei;
    vorbis_info_init(&ei);
    int64_t done = 0;
    if (ov_streams(&f) == 1 && samples >= 5 * (int64_t)rate && n * 8.0 * rate / samples >= 128000 &&
        !vorbis_encode_init_vbr(&ei, channels, rate, .2f)) {
        vorbis_dsp_state v;
        vorbis_block b;
        ogg_stream_state os;
        ogg_page pg;
        ogg_packet op, head[3];
        vorbis_analysis_init(&v, &ei);
        vorbis_block_init(&v, &b);
        ogg_stream_init(&os, 0x48525047);
        auto page = [&](const ogg_page &g) {
            out.insert(out.end(), g.header, g.header + g.header_len);
            out.insert(out.end(), g.body, g.body + g.body_len);
        };
        vorbis_analysis_headerout(&v, ov_comment(&f, -1), &head[0], &head[1], &head[2]);
        for (auto &h : head) ogg_stream_packetin(&os, &h);
        while (ogg_stream_flush(&os, &pg)) page(pg);
        for (bool end = false; !end;) {
            float **pcm;
            int link = 0;
            const long got = ov_read_float(&f, &pcm, 1024, &link);
            if (got < 0) { done = -1; break; }
            if (got) {
                float **to = vorbis_analysis_buffer(&v, (int)got);
                for (int c = 0; c < channels; ++c) memcpy(to[c], pcm[c], (size_t)got * sizeof(float));
                done += got;
            }
            vorbis_analysis_wrote(&v, (int)got);
            while (vorbis_analysis_blockout(&v, &b) == 1) {
                vorbis_analysis(&b, nullptr);
                vorbis_bitrate_addblock(&b);
                while (vorbis_bitrate_flushpacket(&v, &op)) {
                    ogg_stream_packetin(&os, &op);
                    while (ogg_stream_pageout(&os, &pg)) { page(pg); if (ogg_page_eos(&pg)) end = true; }
                }
            }
            if (!got) { while (ogg_stream_flush(&os, &pg)) page(pg); end = true; }
        }
        ogg_stream_clear(&os);
        vorbis_block_clear(&b);
        vorbis_dsp_clear(&v);
    }
    vorbis_info_clear(&ei);
    ov_clear(&f);
    if (out.empty() || done != samples || out.size() > n * .85) return 0;
    // Read it back: a loop point must stay on its sample.
    Mem c{out.data(), (int64_t)out.size(), 0};
    if (ov_open_callbacks(&c, &f, nullptr, 0, {memRead, memSeek, nullptr, memTell}) < 0) return 0;
    const bool same = ov_pcm_total(&f, -1) == samples && ov_info(&f, -1)->rate == rate;
    ov_clear(&f);
    if (!same) return 0;
    *result = (uint8_t *)malloc(out.size());
    memcpy(*result, out.data(), out.size());
    return (uint32_t)out.size();
}
}
