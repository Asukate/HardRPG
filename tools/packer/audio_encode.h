// Unified Vita-tuned audio encoder for the HardRPG game packer (encode.so and codec.wasm).
// Decodes Ogg Vorbis, WAV (PCM/float + smpl loops), and MP3 (dr_mp3), caps sample rate at 44.1 kHz,
// folds dual-mono stereo tracks to mono for Vita SE PCM RAM savings, and encodes Ogg Vorbis.
// Copyright (C) 2026 Asukate - GNU General Public License v3.
#pragma once
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include <vorbis/vorbisenc.h>
#define OV_EXCLUDE_STATIC_CALLBACKS
#include <vorbis/vorbisfile.h>

#define DR_MP3_IMPLEMENTATION
#define DR_MP3_NO_STDIO
#include "dr_mp3.h"

namespace hp_audio_detail {

struct Mem {
    const uint8_t *p;
    int64_t n, at;
};

static size_t memRead(void *d, size_t s, size_t k, void *u) {
    Mem *m = (Mem *)u;
    const int64_t n = std::min<int64_t>((int64_t)(s * k), m->n - m->at);
    if (n > 0) {
        memcpy(d, m->p + m->at, (size_t)n);
        m->at += n;
    }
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

static inline uint16_t u16le(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }
static inline uint32_t u32le(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

enum SourceKind { kNone = 0, kOgg = 1, kWav = 2, kMp3 = 3 };

struct Decoded {
    SourceKind kind = kNone;
    int channels = 0;
    long rate = 0;
    int64_t frames = 0;
    std::vector<float> pcm; // interleaved [frame * channels + ch]
    std::vector<std::string> comments;
};

static bool decodeOgg(const uint8_t *in, uint32_t n, Decoded &out) {
    if (n < 32 || memcmp(in, "OggS", 4) != 0) return false;
    Mem m{in, (int64_t)n, 0};
    OggVorbis_File f;
    if (ov_open_callbacks(&m, &f, nullptr, 0, {memRead, memSeek, nullptr, memTell}) < 0) return false;
    const vorbis_info *vi = ov_info(&f, -1);
    const int64_t total = ov_pcm_total(&f, -1);
    bool ok = false;
    if (vi && ov_streams(&f) == 1 && vi->channels >= 1 && vi->channels <= 2 &&
        vi->rate >= 8000 && vi->rate <= 192000 && total > 0 && total <= 48000ll * 3600ll) {
        out.kind = kOgg;
        out.channels = vi->channels;
        out.rate = vi->rate;
        out.frames = total;
        if (const vorbis_comment *vc = ov_comment(&f, -1)) {
            for (int i = 0; i < vc->comments; ++i)
                if (vc->user_comments[i] && vc->comment_lengths[i] > 0)
                    out.comments.emplace_back(vc->user_comments[i], (size_t)vc->comment_lengths[i]);
        }
        out.pcm.resize((size_t)total * (size_t)out.channels);
        int64_t done = 0;
        for (;;) {
            float **pcm = nullptr;
            int link = 0;
            const long got = ov_read_float(&f, &pcm, 4096, &link);
            if (got < 0) { done = -1; break; }
            if (got == 0) break;
            const int64_t take = std::min<int64_t>(got, total - done);
            for (int64_t i = 0; i < take; ++i)
                for (int c = 0; c < out.channels; ++c)
                    out.pcm[(size_t)(done + i) * out.channels + c] = pcm[c][i];
            done += take;
            if (done >= total) break;
        }
        ok = (done == total);
    }
    ov_clear(&f);
    if (!ok) out = {};
    return ok;
}

static bool decodeWav(const uint8_t *in, uint32_t n, Decoded &out) {
    if (n < 44 || memcmp(in, "RIFF", 4) != 0 || memcmp(in + 8, "WAVE", 4) != 0) return false;
    uint16_t fmtTag = 0, channels = 0, bits = 0, blockAlign = 0;
    uint32_t rate = 0;
    const uint8_t *dataPtr = nullptr;
    uint32_t dataSize = 0;
    int64_t loopStart = -1, loopLength = -1;
    uint32_t pos = 12;
    while (pos + 8 <= n) {
        const uint8_t *id = in + pos;
        const uint32_t sz = u32le(in + pos + 4);
        const uint32_t body = pos + 8;
        if (body > n) break;
        const uint32_t avail = std::min<uint32_t>(sz, n - body);
        if (!memcmp(id, "fmt ", 4) && avail >= 16) {
            fmtTag = u16le(in + body);
            channels = u16le(in + body + 2);
            rate = u32le(in + body + 4);
            blockAlign = u16le(in + body + 12);
            bits = u16le(in + body + 14);
            if (fmtTag == 0xFFFE && avail >= 40) fmtTag = u16le(in + body + 24);
        } else if (!memcmp(id, "data", 4)) {
            dataPtr = in + body;
            dataSize = avail;
        } else if (!memcmp(id, "smpl", 4) && avail >= 60) {
            const uint32_t numLoops = u32le(in + body + 28);
            if (numLoops >= 1) {
                const uint32_t ls = u32le(in + body + 36 + 8);
                const uint32_t le = u32le(in + body + 36 + 12);
                if (le > ls) {
                    loopStart = (int64_t)ls;
                    loopLength = (int64_t)(le - ls + 1);
                }
            }
        }
        const uint64_t next = (uint64_t)body + sz + (sz & 1u);
        if (next <= pos || next > n) break;
        pos = (uint32_t)next;
    }
    if (!dataPtr || !dataSize || (fmtTag != 1 && fmtTag != 3)) return false;
    if (channels < 1 || channels > 2 || rate < 8000 || rate > 192000) return false;
    const uint32_t bps = bits / 8;
    if ((fmtTag == 1 && bits != 8 && bits != 16 && bits != 24 && bits != 32) ||
        (fmtTag == 3 && bits != 32)) return false;
    const uint32_t stride = blockAlign ? blockAlign : (channels * bps);
    if (stride < channels * bps) return false;
    const int64_t frames = dataSize / stride;
    if (frames <= 0 || frames > 48000ll * 3600ll) return false;

    out.kind = kWav;
    out.channels = channels;
    out.rate = (long)rate;
    out.frames = frames;
    out.pcm.resize((size_t)frames * channels);
    for (int64_t i = 0; i < frames; ++i) {
        const uint8_t *f = dataPtr + (size_t)i * stride;
        for (int c = 0; c < channels; ++c) {
            const uint8_t *s = f + (size_t)c * bps;
            float v = 0.f;
            if (fmtTag == 3) {
                memcpy(&v, s, 4);
                v = std::clamp(v, -1.f, 1.f);
            } else if (bits == 8) {
                v = ((int)s[0] - 128) / 128.f;
            } else if (bits == 16) {
                int16_t x = (int16_t)u16le(s);
                v = x / 32768.f;
            } else if (bits == 24) {
                int32_t x = (int32_t)((uint32_t)s[0] | ((uint32_t)s[1] << 8) | ((uint32_t)s[2] << 16));
                if (x & 0x800000) x |= ~0xFFFFFF;
                v = x / 8388608.f;
            } else if (bits == 32) {
                int32_t x = (int32_t)u32le(s);
                v = (float)(x / 2147483648.0);
            }
            out.pcm[(size_t)i * channels + c] = v;
        }
    }
    if (loopStart >= 0 && loopLength > 0 && loopStart + loopLength <= frames) {
        out.comments.push_back("LOOPSTART=" + std::to_string(loopStart));
        out.comments.push_back("LOOPLENGTH=" + std::to_string(loopLength));
    }
    return true;
}

static bool looksLikeMp3(const uint8_t *in, uint32_t n) {
    if (n < 16) return false;
    if (!memcmp(in, "ID3", 3)) return true;
    return in[0] == 0xFF && (in[1] & 0xE0) == 0xE0;
}

static bool decodeMp3(const uint8_t *in, uint32_t n, Decoded &out) {
    if (!looksLikeMp3(in, n)) return false;
    drmp3 mp3{};
    if (!drmp3_init_memory(&mp3, in, n, nullptr)) return false;
    const uint32_t ch = mp3.channels;
    const uint32_t sr = mp3.sampleRate;
    bool ok = false;
    if (ch >= 1 && ch <= 2 && sr >= 8000 && sr <= 192000) {
        std::vector<float> pcm;
        float chunk[4096 * 2];
        int64_t total = 0;
        for (;;) {
            const drmp3_uint64 got = drmp3_read_pcm_frames_f32(&mp3, 4096, chunk);
            if (!got) break;
            if (total + (int64_t)got > 48000ll * 3600ll) { total = 0; break; }
            pcm.insert(pcm.end(), chunk, chunk + (size_t)got * ch);
            total += (int64_t)got;
        }
        if (total > 0) {
            out.kind = kMp3;
            out.channels = (int)ch;
            out.rate = (long)sr;
            out.frames = total;
            out.pcm.swap(pcm);
            ok = true;
        }
    }
    drmp3_uninit(&mp3);
    return ok;
}

// Windowed-sinc low-pass filtering for downsampling >44.1 kHz audio to Vita's native 44.1 kHz.
static void resampleTo(Decoded &d, long targetRate) {
    if (d.rate == targetRate || d.frames < 4) return;
    const int64_t outFrames = std::max<int64_t>(1, (int64_t)llround((double)d.frames * targetRate / d.rate));
    std::vector<float> out((size_t)outFrames * d.channels);
    const double step = (double)d.rate / (double)targetRate;
    const int ch = d.channels;
    const int64_t last = d.frames - 1;
    // Band-limit before decimation. Each fractional phase has unity DC gain.
    // A 32-lobe Blackman window scales with the input rate, so 96/192 kHz
    // sources get the same transition band as 48 kHz sources.
    constexpr int phases = 256;
    constexpr double pi = 3.14159265358979323846;
    const int radius = (int)ceil(32 * step), taps = 2 * radius;
    const double cutoff = 0.91 / step;
    std::vector<float> kernel(phases * taps);
    for (int p = 0; p < phases; ++p) {
        double sum = 0;
        float *row = kernel.data() + p * taps;
        for (int k = 0; k < taps; ++k) {
            const double x = k - radius + 1 - (double)p / phases;
            const double w = pi * x / radius;
            const double window = 0.42 + 0.5 * cos(w) + 0.08 * cos(2 * w);
            row[k] = (float)(window * (x == 0 ? cutoff : sin(pi * cutoff * x) / (pi * x)));
            sum += row[k];
        }
        for (int k = 0; k < taps; ++k) row[k] /= sum;
    }
    for (int64_t i = 0; i < outFrames; ++i) {
        const int64_t pos = llround(i * step * phases);
        const float *row = kernel.data() + (pos % phases) * taps;
        const int64_t first = pos / phases - radius + 1;
        for (int c = 0; c < ch; ++c) {
            double v = 0;
            for (int k = 0; k < taps; ++k) {
                const auto frame = std::clamp<int64_t>(first + k, 0, last);
                v += row[k] * d.pcm[(size_t)frame * ch + c];
            }
            out[(size_t)i * ch + c] = (float)std::clamp(v, -1.0, 1.0);
        }
    }
    // Scale sample-indexed loop tags proportionally.
    for (std::string &tag : d.comments) {
        const size_t eq = tag.find('=');
        if (eq == std::string::npos) continue;
        std::string key = tag.substr(0, eq);
        for (char &chKey : key) chKey = (char)toupper((unsigned char)chKey);
        if (key == "LOOPSTART" || key == "LOOPLENGTH" || key == "LOOPEND") {
            const std::string valStr = tag.substr(eq + 1);
            char *end = nullptr;
            const long long val = strtoll(valStr.c_str(), &end, 10);
            if (end && *end == '\0' && val >= 0) {
                const long long scaled = llround((double)val * targetRate / d.rate);
                tag = tag.substr(0, eq + 1) + std::to_string(scaled);
            }
        }
    }
    d.pcm.swap(out);
    d.frames = outFrames;
    d.rate = targetRate;
}

static bool isEffectivelyMono(const Decoded &d, bool looseSfx) {
    if (d.channels != 2 || d.frames <= 0) return false;
    double midSq = 0.0, diffSq = 0.0;
    float maxDiff = 0.f;
    for (int64_t i = 0; i < d.frames; ++i) {
        const float l = d.pcm[(size_t)i * 2];
        const float r = d.pcm[(size_t)i * 2 + 1];
        const float diff = fabsf(l - r);
        if (diff > maxDiff) maxDiff = diff;
        const double mid = 0.5 * (l + r);
        const double side = 0.5 * (l - r);
        midSq += mid * mid;
        diffSq += side * side;
    }
    if (maxDiff <= 0.003f) return true;
    if (midSq > 1e-12) {
        const double ratio = sqrt(diffSq / midSq);
        if (ratio <= (looseSfx ? 0.02 : 0.005)) return true;
    }
    return false;
}

static void foldToMono(Decoded &d) {
    if (d.channels != 2) return;
    std::vector<float> mono((size_t)d.frames);
    for (int64_t i = 0; i < d.frames; ++i)
        mono[(size_t)i] = 0.5f * (d.pcm[(size_t)i * 2] + d.pcm[(size_t)i * 2 + 1]);
    d.pcm.swap(mono);
    d.channels = 1;
}

static std::vector<uint8_t> encodeVorbis(const Decoded &d, float quality) {
    std::vector<uint8_t> out;
    vorbis_info ei;
    vorbis_info_init(&ei);
    if (vorbis_encode_init_vbr(&ei, d.channels, d.rate, quality) != 0) {
        vorbis_info_clear(&ei);
        return out;
    }
    vorbis_comment vc;
    vorbis_comment_init(&vc);
    for (const std::string &tag : d.comments) {
        const size_t eq = tag.find('=');
        if (eq != std::string::npos && eq > 0) {
            vorbis_comment_add_tag(&vc, tag.substr(0, eq).c_str(), tag.substr(eq + 1).c_str());
        } else {
            vorbis_comment_add(&vc, tag.c_str());
        }
    }
    vorbis_dsp_state v;
    vorbis_block b;
    ogg_stream_state os;
    ogg_page pg;
    ogg_packet op, head[3];
    vorbis_analysis_init(&v, &ei);
    vorbis_block_init(&v, &b);
    ogg_stream_init(&os, 0x48525047);
    auto emitPage = [&](const ogg_page &g) {
        out.insert(out.end(), g.header, g.header + g.header_len);
        out.insert(out.end(), g.body, g.body + g.body_len);
    };
    vorbis_analysis_headerout(&v, &vc, &head[0], &head[1], &head[2]);
    for (auto &h : head) ogg_stream_packetin(&os, &h);
    while (ogg_stream_flush(&os, &pg)) emitPage(pg);

    int64_t pos = 0;
    for (bool end = false; !end;) {
        const int chunk = (int)std::min<int64_t>(4096, d.frames - pos);
        if (chunk > 0) {
            float **to = vorbis_analysis_buffer(&v, chunk);
            for (int i = 0; i < chunk; ++i)
                for (int c = 0; c < d.channels; ++c)
                    to[c][i] = d.pcm[(size_t)(pos + i) * d.channels + c];
            pos += chunk;
        }
        vorbis_analysis_wrote(&v, chunk);
        while (vorbis_analysis_blockout(&v, &b) == 1) {
            vorbis_analysis(&b, nullptr);
            vorbis_bitrate_addblock(&b);
            while (vorbis_bitrate_flushpacket(&v, &op)) {
                ogg_stream_packetin(&os, &op);
                while (ogg_stream_pageout(&os, &pg)) {
                    emitPage(pg);
                    if (ogg_page_eos(&pg)) end = true;
                }
            }
        }
        if (chunk == 0) {
            while (ogg_stream_flush(&os, &pg)) emitPage(pg);
            end = true;
        }
    }
    ogg_stream_clear(&os);
    vorbis_block_clear(&b);
    vorbis_dsp_clear(&v);
    vorbis_comment_clear(&vc);
    vorbis_info_clear(&ei);
    return out;
}

} // namespace hp_audio_detail

extern "C" {

// Universal Vita-tuned audio encoder.
// mode: 0 = lossless (returns 0), 4 = balanced (~112 kbps music / ~96 kbps SFX),
//       3 = small (~88 kbps music / ~64 kbps SFX).
// is_sfx: 1 for sound effects (SE/Sound), 0 for music/ambience (BGM/BGS/ME).
// Returns byte length of new Ogg Vorbis buffer in *result, or 0 to keep original.
uint32_t hp_audio(const uint8_t *in, uint32_t n, int32_t mode, int32_t is_sfx, uint8_t **result) {
    using namespace hp_audio_detail;
    *result = nullptr;
    if (!in || n < 32 || mode == 0) return 0;

    Decoded d;
    if (!decodeOgg(in, n, d) && !decodeWav(in, n, d) && !decodeMp3(in, n, d))
        return 0;

    // Skip empty or ultra-short sub-10ms clicks.
    if (d.frames < std::max<int64_t>(256, d.rate / 100)) return 0;

    const double srcBps = (double)n * 8.0 * (double)d.rate / (double)d.frames;
    const bool small = (mode == 3);
    const bool wav = (d.kind == kWav);
    const bool needDownsample = (d.rate > 44100);
    const bool canMono = isEffectivelyMono(d, small && is_sfx);
    const int outCh = canMono ? 1 : d.channels;

    // Skip already-compact Ogg/MP3 files that neither save disk nor Vita RAM.
    if (!wav && !needDownsample && !canMono) {
        const double minBps = small
            ? (outCh == 1 ? 56000.0 : 96000.0)
            : (outCh == 1 ? 80000.0 : 135000.0);
        if (srcBps < minBps) return 0;
    }

    if (canMono) foldToMono(d);
    if (needDownsample) resampleTo(d, 44100);

    // Vorbis quality targets tuned for PS Vita speakers, Bluetooth, and 3.5mm jack.
    const float q = small
        ? (is_sfx ? 0.00f : 0.15f)   // ~64 kbps SFX / ~88 kbps music (stereo); ~38-52 kbps mono
        : (is_sfx ? 0.20f : 0.30f);  // ~96 kbps SFX / ~112 kbps music (stereo); ~56-64 kbps mono

    std::vector<uint8_t> out = encodeVorbis(d, q);
    if (out.empty()) return 0;

    // Require meaningful size savings (or keep if RAM-saving downsample/mono-fold + smaller).
    const double maxRatio = (wav || needDownsample || canMono) ? 0.95 : (small ? 0.88 : 0.85);
    if ((double)out.size() > (double)n * maxRatio) return 0;

    // Read back to verify integrity, sample count, and rate.
    Mem verify{out.data(), (int64_t)out.size(), 0};
    OggVorbis_File vf;
    if (ov_open_callbacks(&verify, &vf, nullptr, 0, {memRead, memSeek, nullptr, memTell}) < 0)
        return 0;
    const bool valid = ov_pcm_total(&vf, -1) == d.frames && ov_info(&vf, -1)->rate == d.rate &&
                       ov_info(&vf, -1)->channels == d.channels;
    ov_clear(&vf);
    if (!valid) return 0;

    *result = (uint8_t *)malloc(out.size());
    if (!*result) return 0;
    memcpy(*result, out.data(), out.size());
    return (uint32_t)out.size();
}

// Legacy entry point kept for compatibility.
uint32_t hp_ogg(const uint8_t *in, uint32_t n, uint8_t **result) {
    return hp_audio(in, n, 3, 0, result);
}

} // extern "C"
