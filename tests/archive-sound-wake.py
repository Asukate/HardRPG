#!/usr/bin/env python3
"""A sound inside a game archive must open, seek and play the same whenever the console wakes.

The engine's own file callbacks (filesystem.cpp) and archive reader (rgssad.cpp) play an Ogg file, loose
and from an archive, with a wake before every single call the Ogg library makes.
--rgssad FILE tests another version of the archive reader."""
from pathlib import Path
import subprocess, sys, tempfile

root = Path(__file__).resolve().parent.parent
reader = Path(sys.argv[2]).resolve() if len(sys.argv) > 2 else root / 'src/crypto/rgssad.cpp'
source = (root / 'src/filesystem/filesystem.cpp').read_text()
part = source[source.index('static void bufferReads('):source.index('/* Copies the first srcN')]
init = source[source.index('static void initReadOps('):source.index('static void strTolower')]
code = r'''
#include "READER"
#define __vita__ 1
#include "filesystem/resume-read.h"
#include <SDL2/SDL_rwops.h>
#include <SDL2/SDL_error.h>
#include <physfs.h>
#include <vorbis/vorbisfile.h>
#include <vorbis/vorbisenc.h>
#include <limits>
#include <new>
#include <cstdio>
#include <cmath>
#undef NDEBUG
#include <cassert>
static unsigned generation;
unsigned vitaResumeEpoch() { return generation; }
const Uint32 SDL_RWOPS_PHYSFS = SDL_RWOPS_UNKNOWN + 10;
#if 1
'''.replace('READER', str(reader)) + part + init + r'''
static long calls, wakeAt;
static void call() { if (++calls == wakeAt) ++generation; }
static size_t rd(void *p, size_t s, size_t n, void *o) { call(); return SDL_RWread((SDL_RWops *)o, p, s, n); }
static int sk(void *o, ogg_int64_t at, int w) { call(); return SDL_RWseek((SDL_RWops *)o, at, w); }
static long tl(void *o) { call(); return SDL_RWtell((SDL_RWops *)o); }
static void append(std::vector<unsigned char> &to, const ogg_page &g) {
    to.insert(to.end(), g.header, g.header + g.header_len); to.insert(to.end(), g.body, g.body + g.body_len);
}
static std::vector<unsigned char> encode(int blocks) {
    vorbis_info vi; vorbis_comment vc; vorbis_dsp_state vd; vorbis_block vb; ogg_stream_state os; ogg_page og; ogg_packet a, b, c;
    std::vector<unsigned char> out; unsigned seed = 1;
    vorbis_info_init(&vi); assert(!vorbis_encode_init_vbr(&vi, 2, 44100, .4)); vorbis_comment_init(&vc);
    vorbis_analysis_init(&vd, &vi); vorbis_block_init(&vd, &vb); ogg_stream_init(&os, 7);
    vorbis_analysis_headerout(&vd, &vc, &a, &b, &c); ogg_stream_packetin(&os, &a); ogg_stream_packetin(&os, &b); ogg_stream_packetin(&os, &c);
    while (ogg_stream_flush(&os, &og)) append(out, og);
    for (int i = 0; i <= blocks; ++i) {
        if (i < blocks) {
            float **pcm = vorbis_analysis_buffer(&vd, 1024);
            for (int k = 0; k < 1024; ++k) { seed = seed * 1103515245 + 12345; pcm[0][k] = std::sin((i * 1024 + k) * .05f) * .5f; pcm[1][k] = (int((seed >> 16) % 1000) - 500) / 2500.f; }
        }
        vorbis_analysis_wrote(&vd, i < blocks ? 1024 : 0);
        while (vorbis_analysis_blockout(&vd, &vb) == 1) {
            vorbis_analysis(&vb, 0); vorbis_bitrate_addblock(&vb);
            while (vorbis_bitrate_flushpacket(&vd, &a)) { ogg_stream_packetin(&os, &a); while (ogg_stream_pageout(&os, &og)) append(out, og); }
        }
    }
    while (ogg_stream_flush(&os, &og)) append(out, og);
    ogg_stream_clear(&os); vorbis_block_clear(&vb); vorbis_dsp_clear(&vd); vorbis_comment_clear(&vc); vorbis_info_clear(&vi);
    return out;
}
/* What a game hears: the length, a part from the middle, then the loop from the start. */
static bool play(const char *path, std::vector<char> &pcm) {
    PHYSFS_File *f = PHYSFS_openRead(path); SDL_RWops ops; OggVorbis_File vf; char buffer[8192]; int stream; bool ok = true;
    assert(f); memset(&ops, 0, sizeof ops); initReadOps(f, ops, false, path); pcm.clear();
    ov_callbacks cb = {rd, sk, 0, tl};
    if (ov_open_callbacks(&ops, &vf, 0, 0, cb)) { SDL_RWclose(&ops); return false; }
    const ogg_int64_t total = ov_pcm_total(&vf, -1);
    pcm.insert(pcm.end(), (const char *)&total, (const char *)&total + sizeof total);
    for (ogg_int64_t from : {total / 2, ogg_int64_t(0)}) {
        if (ov_pcm_seek(&vf, from)) { ok = false; break; }
        long n; while ((n = ov_read(&vf, buffer, sizeof buffer, 0, 2, 1, &stream)) > 0) pcm.insert(pcm.end(), buffer, buffer + n);
        if (n < 0) ok = false;
    }
    ov_clear(&vf); SDL_RWclose(&ops); return ok;
}
static uint32_t key = 0xDEADCAFE;
static uint32_t step() { const uint32_t k = key; key = key * 7 + 3; return k; }
static void put(FILE *f, const void *p, size_t n) { assert(fwrite(p, 1, n, f) == n); }
int main(int, char **argv) {
    const std::string dir = argv[1]; int bad = 0;
    FILE *arc = fopen((dir + "/Game.rgssad").c_str(), "wb"); put(arc, "RGSSAD\0\1", 8);
    for (int s = 0; s < 2; ++s) {
        const std::vector<unsigned char> ogg = encode(s ? 700 : 40);
        assert(s ? ogg.size() > 130000 : ogg.size() < 60000);
        const std::string name = s ? "long" : "short";
        FILE *f = fopen((dir + "/loose/" + name).c_str(), "wb"); put(f, ogg.data(), ogg.size()); fclose(f);
        uint32_t v = name.size() ^ step(); put(arc, &v, 4);
        for (char c : name) { c ^= step() & 255; put(arc, &c, 1); }
        v = ogg.size() ^ step(); put(arc, &v, 4);
        uint32_t k = key;
        for (size_t i = 0; i < ogg.size(); ++i) { const unsigned char c = ogg[i] ^ (k >> 8 * (i % 4)); put(arc, &c, 1); if (i % 4 == 3) k = k * 7 + 3; }
    }
    fclose(arc);
    PHYSFS_init(argv[0]); PHYSFS_registerArchiver(&RGSS1_Archiver);
    assert(PHYSFS_mount((dir + "/loose").c_str(), "loose", 1)); assert(PHYSFS_mount((dir + "/Game.rgssad").c_str(), "packed", 1));
    for (const char *name : {"short", "long"}) {
        std::vector<char> want, got;
        for (const char *where : {"loose/", "packed/"}) {
            const std::string path = std::string(where) + name; int failed = 0, differ = 0;
            wakeAt = -1; calls = 0; const bool plain = play(path.c_str(), got); const long all = calls;
            if (want.empty()) { assert(plain); want = got; }
            const bool same = plain && got == want;
            for (long at = 1; at <= all; ++at) { wakeAt = at; calls = 0; if (!play(path.c_str(), got)) ++failed; else if (got != want) ++differ; }
            printf("%s: without a wake %s; a wake at each of %ld calls: %d failed, %d played wrong\n", path.c_str(), same ? "right" : "WRONG", all, failed, differ);
            bad += !same || failed || differ;
        }
    }
    return bad != 0;
}
'''
with tempfile.TemporaryDirectory() as tmp:
    (Path(tmp) / 'loose').mkdir()
    (Path(tmp) / 'test.cpp').write_text(code)
    flags = subprocess.check_output(['pkg-config', '--cflags', '--libs', 'sdl2', 'physfs', 'vorbisfile', 'vorbisenc', 'vorbis', 'ogg'], text=True).split()
    subprocess.run(['c++', '-std=c++17', '-O1', '-g', '-fsanitize=address', *(f'-I{root / d}' for d in ('src', 'src/util', 'src/crypto')),
                    f'{tmp}/test.cpp', *flags, '-o', f'{tmp}/test'], check=True)
    sys.exit(subprocess.run([f'{tmp}/test', tmp], stderr=subprocess.DEVNULL if '-q' in sys.argv else None).returncode)
