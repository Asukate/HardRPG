// Long tracks and films while the console sleeps: every handle is lost after two reads,
// and the card refuses the first two attempts to open a file again. What is heard and
// seen must be the same as without sleep. Run by test_wake.sh.
#include "host_fs.h"
#include "mp3_file.h"
#include "wav_reader.h"
#ifdef TEST_WEBM
#include "webm_movie.h"
#endif
#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"
#include <cassert>
#include <cstdarg>
#include <functional>
#include <map>

static bool g_sleeps, g_gone;
static int g_refuse, g_wakes, g_refused, g_waits;
static std::map<int, int> g_reads;
extern "C" {
ssize_t __real_pread(int, void *, size_t, off_t);
int __real_open(const char *, int, ...);
ssize_t __wrap_pread(int fd, void *to, size_t n, off_t at) {
    if (g_sleeps && ++g_reads[fd] > 2 && fcntl(fd, F_GETFD) >= 0) {
        close(fd);
        g_refuse = 2;
        ++g_wakes;
    }
    return __real_pread(fd, to, n, at);
}
int __wrap_usleep(useconds_t) { ++g_waits; return 0; }
int __wrap_open(const char *path, int flags, ...) {
    va_list v; va_start(v, flags); const int mode = va_arg(v, int); va_end(v);
    if (g_sleeps && (g_gone || g_refuse > 0)) { --g_refuse; ++g_refused; errno = EIO; return -1; }
    const int fd = __real_open(path, flags, mode);
    g_reads[fd] = 0;
    return fd;
}
}

using Bytes = std::vector<uint8_t>;
static void add(Bytes &out, const void *p, size_t n) { out.insert(out.end(), (const uint8_t *)p, (const uint8_t *)p + n); }

static Bytes music(const char *path) {
    host::VorbisOpen t;
    assert(t.capture(path));
    t.open(16);   // never from memory
    assert(t.ready() && t.memory.empty());
    Bytes out;
    int16_t block[2048];
    for (int pass = 0; pass < 2; ++pass) {   // the second from the middle, as a loop does
        int n;
        while ((n = t.wav ? t.wav->read(block, 1024)
                          : stb_vorbis_get_samples_short_interleaved(t.decoder, 2, block, 2048)) > 0)
            add(out, block, n * 4);
        const bool ok = t.wav ? t.wav->seek(t.wav->frames() / 2)
                              : stb_vorbis_seek(t.decoder, stb_vorbis_stream_length_in_samples(t.decoder) / 2);
        assert(ok);
    }
    return out;
}
static Bytes mp3(const std::string &path) {
    drmp3 *m = mp3_file::open(path);
    assert(m);
    const auto frames = drmp3_get_pcm_frame_count(m);
    Bytes out;
    int16_t block[2048];
    for (drmp3_uint64 from : {drmp3_uint64(0), frames / 2}) {
        assert(drmp3_seek_to_pcm_frame(m, from));
        while (auto n = drmp3_read_pcm_frames_s16(m, 1024, block)) add(out, block, n * 4);
    }
    mp3_file::close(m);
    return out;
}
// As the MP4 films and their sound are read: samples in any order.
static Bytes places(const std::string &path) {
    WakeFile f;
    assert(f.open(path));
    Bytes out, part(5000);
    for (uint64_t i = 0; i < 200; ++i) {
        const uint64_t at = i * 7919 * 31 % f.size();
        add(out, part.data(), f.readAt(part.data(), part.size(), at));
    }
    assert(f.readAt(part.data(), 10, f.size()) == 0 && f.readAt(part.data(), 10, f.size() - 3) == 3);
    return out;
}
#ifdef TEST_WEBM
static Bytes film(const std::string &path) {
    Bytes out;
    std::string why;
    int64_t pts = 0;
    webm_movie::Info vi, ai;
    auto *v = webm_movie::open(path, webm_movie::Kind::Video, vi, why, 1);
    assert(v);
    const int w = (vi.width + 15) & ~15, h = (vi.height + 1) & ~1;
    Bytes picture((size_t)w * h * 3 / 2);
    for (int pass = 0; pass < 2; ++pass) {
        while (webm_movie::nextVideo(v, picture.data(), w, h, pts) > 0) add(out, picture.data(), picture.size());
        assert(webm_movie::rewind(v));
    }
    webm_movie::close(v);
    auto *a = webm_movie::open(path, webm_movie::Kind::Audio, ai, why);
    assert(a);
    std::vector<int16_t> pcm;
    int rate, ch;
    while (webm_movie::nextAudio(a, pcm, rate, ch, pts) > 0) add(out, pcm.data(), pcm.size() * 2);
    webm_movie::close(a);
    return out;
}
#endif

static void same(const char *what, const std::function<Bytes()> &play) {
    g_sleeps = false;
    const Bytes want = play();
    g_reads.clear(); g_refuse = g_wakes = g_refused = 0;
    g_sleeps = true;
    const Bytes got = play();
    g_sleeps = false;
    printf("%-12s %9zu bytes, %4d sleeps, %s\n", what, want.size(), g_wakes, got == want ? "same" : "DIFFERENT");
    assert(!want.empty() && got == want && g_wakes >= 3 && g_refused >= 2 * (g_wakes - 1));
}

int main(int, char **argv) {
    const std::string root = argv[1];
    host::hostimpl::setGameRoot(root.c_str());
    for (const char *f : {"t.ogg", "t.rpgmvo", "w.ogg"}) same(f, [=] { return music(f); });
    same("t.mp3", [=] { return mp3(root + "/t.mp3"); });
    same("places", [=] { return places(root + "/t.mp3"); });
#ifdef TEST_WEBM
    same("t.webm", [=] { return film(root + "/t.webm"); });
#endif
    // Two files lost together: each finds its own again, though the numbers are given out anew.
    WakeFile a, b;
    assert(a.open(root + "/t.ogg") && b.open(root + "/t.mp3"));
    char a0[4], b0[4], x[4];
    a.readAt(a0, 4, 0); b.readAt(b0, 4, 0);
    g_reads.clear(); g_refuse = 0; g_sleeps = true;
    for (int i = 0; i < 50; ++i) {
        assert(a.readAt(x, 4, 0) == 4 && !memcmp(x, a0, 4));
        assert(b.readAt(x, 4, 0) == 4 && !memcmp(x, b0, 4));
    }
    // A card that is gone: an end, not a hang. It waits once, then not again; and it recovers.
    g_gone = true;
    size_t got = 1;
    while (got) got = a.readAt(x, 4, 0);
    const int before = g_refused, waits = g_waits;
    for (int i = 0; i < 100; ++i) assert(a.readAt(x, 4, 0) == 0);
    assert(g_refused == before + 100 && g_waits == waits);
    g_gone = false; g_refuse = 0;
    assert(a.readAt(x, 4, 0) == 4 && !memcmp(x, a0, 4));
    // A file that was replaced meanwhile is not read as the old one.
    g_sleeps = false;
    const std::string other = root + "/other";
    FILE *o = fopen(other.c_str(), "wb"); fwrite("12345678", 1, 8, o); fclose(o);
    WakeFile c;
    assert(c.open(other));
    o = fopen(other.c_str(), "wb"); fwrite("1234", 1, 4, o); fclose(o);
    assert(c.readAt(x, 4, 4) == 0);
    puts("ok");
}
