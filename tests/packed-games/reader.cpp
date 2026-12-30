// Reads a packed MV/MZ game through the runtime's own file layer.
//   reader GAME pictures LIST    LIST: path + expected raw RGBA file per line
//   reader GAME files LIST       LIST: path + expected contents file per line
//   reader GAME sounds LOOSE_GAME  every sound decodes as in the unpacked game
//   reader GAME sleep LIST       as files, with the open files taken away again and again
//   reader GAME misc
//   reader GAME problem            prints what is wrong, and that nothing of the container is used
#include "host_fs.h"
#include "host_iface.h"
#include "hpic.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <dirent.h>
#include <fcntl.h>
#include <unistd.h>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <algorithm>
#include <atomic>
#include <thread>
#include <vector>
#define STB_VORBIS_HEADER_ONLY
#include "stb_vorbis.c"
#include "wav_reader.h"
typedef std::vector<uint8_t> Buf;
static Buf slurp(const std::string &p) {
    std::ifstream f(p, std::ios::binary);
    return Buf(std::istreambuf_iterator<char>(f), {});
}
static int fail(const std::string &what) { fprintf(stderr, "FAIL %s\n", what.c_str()); return 1; }
struct Rows { Buf px; int w = 0, h = 0, next = 0; };

static std::vector<short> sound(const std::string &root, const std::string &path) {
    host::hostimpl::setGameRoot(root);
    host::VorbisOpen job;
    std::vector<short> out(2 * 44100 * 3);
    if (!job.capture(path)) return {};
    job.open(1536 * 1024);
    int n = 0;
    if (job.decoder) n = stb_vorbis_get_samples_short_interleaved(job.decoder, 2, out.data(), (int)out.size());
    else if (job.wav) n = 1;
    if (!n) return {};
    // The decoders read the same bytes in both games; what was loaded is what matters.
    return std::vector<short>((const short *)job.memory.data(), (const short *)job.memory.data() + job.memory.size() / 2);
}

// What sleep does to the open files. Taken: every read fails, the number stays in use. Closed: the number is free again.
static int loseHandles(bool closed) {
    int n = 0;
    std::vector<int> all;
    DIR *d = opendir("/proc/self/fd");
    while (dirent *e = readdir(d)) {
        char to[4096];
        const ssize_t len = readlink((std::string("/proc/self/fd/") + e->d_name).c_str(), to, sizeof(to) - 1);
        if (len > 0 && (to[len] = 0, strstr(to, "/hardrpg."))) all.push_back(atoi(e->d_name));
    }
    closedir(d);
    const int useless = open("/dev/null", O_WRONLY);
    for (int fd : all) { ++n; if (closed) close(fd); else dup2(useless, fd); }
    close(useless);
    return n;
}

// Packed files keep reading after the open files are lost, also with several threads in the middle of it.
static int sleepTest(const std::string &root, const char *list) {
    int bad = 0;
    std::vector<std::pair<std::string, Buf>> files;
    std::ifstream in(list);
    std::string path, expected;
    while (std::getline(in, path, '\t') && std::getline(in, expected)) files.emplace_back(path, slurp(expected));
    auto check = [&](const std::string &p, const Buf &want) {
        host::FileData *f = host::readFile(p);
        bool ok = f && f->size == want.size() && (want.empty() || !memcmp(f->data, want.data(), want.size()));
        host::freeFile(f);
        if (ok && !want.empty()) {
            const size_t at = want.size() / 2;
            Buf part(want.size() - at);
            ok = host::readPackedPart(p, at, part.size(), part.data()) == 1 && !memcmp(part.data(), &want[at], part.size());
        }
        return ok;
    };
    for (bool closed : {false, true}) {
        const auto names = host::listDir("img/pictures");
        if (!loseHandles(closed)) bad += fail("nothing was open");
        for (auto &f : files) if (!check(f.first, f.second)) bad += fail(f.first + " after a sleep");
        loseHandles(closed);
        if (names.empty() || host::listDir("img/pictures") != names) bad += fail("listing after a sleep");
    }
    std::atomic<int> wrong{0}, reads{0}, each[4] = {};
    std::atomic<bool> stop{false};
    std::vector<std::thread> readers;
    for (int t = 0; t < 4; ++t) readers.emplace_back([&, t] {
        for (size_t i = t; !stop; ++i, ++reads, ++each[t]) if (!check(files[i % files.size()].first, files[i % files.size()].second)) ++wrong;
    });
    for (int i = 0; i < 100; ++i) {   // one sleep per read: every thread gets a whole read done before the next
        loseHandles(false);
        for (auto &e : each) {
            const int before = e;
            while (e < before + 2) std::this_thread::yield();
        }
    }
    stop = true;
    for (auto &t : readers) t.join();
    if (wrong) bad += fail(std::to_string(wrong) + " of " + std::to_string(reads) + " reads with several threads");
    if (*host::hostimpl::packedProblem()) bad += fail("a sleep was taken for damage");
    // Really gone: a file that cannot be opened again. It is said, and forgotten when the card answers again.
    const std::string p00 = root + "/hardrpg.p00";
    loseHandles(false);
    rename(p00.c_str(), (p00 + "x").c_str());
    if (check(files[0].first, files[0].second) || !strstr(host::hostimpl::packedProblem(), "could not be read")) bad += fail("a lost file went unnoticed");
    rename((p00 + "x").c_str(), p00.c_str());
    if (!check(files[0].first, files[0].second) || *host::hostimpl::packedProblem()) bad += fail("the card is back, the file is not");
    printf("sleep: %zu files, %d reads during 100 sleeps, %d wrong\n", files.size(), (int)reads, bad);
    return bad;
}

int main(int argc, char **argv) {
    host::hostimpl::setGameRoot(argv[1]);
    const std::string what = argv[2];
    int bad = 0, n = 0;
    if (what == "ordinary") {   // without a container nothing of this is used, not even for a packed picture
        host::FileData *f = host::readFile("img/pictures/k565.png");
        int w = 0, h = 0;
        uint8_t *pixels = nullptr;
        return !f || host::packedGame() || *host::hostimpl::packedProblem() ||
               host::readPackedPart("data/Map001.json", 0, 1, &w) != -1 ||
               host::decodeImage(f->data, f->size, &w, &h, &pixels) != 0;
    } else if (what == "problem") {
        const std::string problem = host::hostimpl::packedProblem();
        printf("%s\n", problem.c_str());
        if (problem.empty()) return 1;
        host::hostimpl::setGameRoot(argv[1]);   // asked again: still known
        return problem != host::hostimpl::packedProblem() || host::readFile("data/Map001.json") ||
               host::fileExists("img/pictures/plain.png") || !host::listDir("img").empty() || !host::readFile("js/rpg_core.js");
    } else if (what == "sleep") {
        return sleepTest(argv[1], argv[3]);
    } else if (what == "sounds") {
        for (const char *f : {"a.ogg", "a.rpgmvo", "wav.ogg", "wav.rpgmvo"}) {
            ++n;
            const std::string path = std::string("audio/bgm/") + f;
            const auto a = sound(argv[1], path), b = sound(argv[3], path);
            if (a.empty() || a != b) bad += fail(path + " sound");
        }
    } else if (what == "saves") {   // on the card before the start, they win over the packed ones: MV, then MZ
        n = 3;
        const std::string root = argv[1];
        std::filesystem::create_directories(root + "/save");
        const std::string names[] = {"save/file1.rpgsave", "save/global.rpgsave", "save/file1.rmmzsave"};
        for (const char *mine : {"mine", "saved again"}) {
            for (const std::string &s : names) {
                if (mine[0] == 'm') std::ofstream(root + "/" + s, std::ios::binary) << mine;
                else if (!host::writeFile(s, (const uint8_t *)mine, strlen(mine))) bad += fail(s + " write");
            }
            host::hostimpl::setGameRoot("");
            host::hostimpl::setGameRoot(argv[1]);
            if (!host::packedGame()) bad += fail("no container");
            const auto list = host::listDir("save");
            for (const std::string &s : names) {
                host::FileData *f = host::readFile(s);
                if (!f || std::string((const char *)f->data, f->size) != mine) bad += fail(s + ": the packed save won");
                host::freeFile(f);
                if (host::statPath(s).size != (long long)strlen(mine)) bad += fail(s + " size");
                if (std::count(list.begin(), list.end(), s.substr(5)) != 1) bad += fail(s + " listing");
            }
        }
    } else if (what == "itself") {   // a game that looks at the sizes of its files, and deletes itself
        n = 9;
        host::hostimpl::setGameRoot("");
        host::hostimpl::setGameRoot(argv[1]);
        auto size = [](const std::string &p) { return host::statPath(p).exists ? host::statPath(p).size : -1; };
        auto length = [](const std::string &p) { host::FileData *f = host::readFile(p); const long long s = f ? (long long)f->size : -1; host::freeFile(f); return s; };
        std::string picture;
        for (const std::string &s : host::listDir("img/pictures")) if (size("img/pictures/" + s) == 12558) picture = "img/pictures/" + s;
        if (picture.empty() || length(picture) == 12558 || length(picture) < 0) bad += fail("picture size");
        if (size("data/CommonEvents.json") != 11501 || size("img/late/last.json") != 5) bad += fail("data size");
        if (size("data/System.json") != 777 || length("data/System.json") == 777) bad += fail("loose size");
        const Buf index = slurp(std::string(argv[1]) + "/hardrpg.pak");
        for (const std::string &s : host::listDir("data")) if (s != "System.json" && !host::removeFile("data/" + s)) bad += fail(s + " cannot be deleted");
        if (size("data/CommonEvents.json") != -1 || length("data/CommonEvents.json") != -1 || host::fileExists("data/CommonEvents.json")) bad += fail("deleted, but there");
        if (host::listDir("data").size() != 1 || host::removeFile("data/CommonEvents.json")) bad += fail("deleted, but listed");
        for (const char *own : {"hardrpg.pak", "./HARDRPG.p00", "hardrpg.p01"}) {
            uint8_t x = 0;
            if (host::writeFile(own, &x, 1) || host::appendFile(own, &x, 1) || !host::removeFile(own) || host::renameFreshFile(own, "x")) bad += fail(std::string(own) + " can be changed");
        }
        if (slurp(std::string(argv[1]) + "/hardrpg.pak") != index) bad += fail("the container changed");
        for (const char *own : {"img", "data/", "Audio", ".", "./img", "js"}) if (!host::removeFolder(own, true)) bad += fail(std::string(own) + " stopped the game");
        if (host::removeFolder("img", false) || host::listDir("img/pictures").empty() || !host::fileExists("data/System.json")) bad += fail("a folder of the game is gone");
        if (host::removeFolder("img/pictures", false) || !host::removeFolder("img/pictures", true) || host::fileExists(picture) || host::statPath("img/pictures").exists) bad += fail("packed folder");
        const std::string text = "new";
        if (!host::writeFile("mine/deep/a.txt", (const uint8_t *)text.data(), 3) || host::removeFolder("mine", false) || !host::removeFolder("mine", true) || host::statPath("mine").exists || host::removeFolder("mine", true)) bad += fail("a folder the game made");
        if (!host::writeFile("data/CommonEvents.json", (const uint8_t *)text.data(), 3) || size("data/CommonEvents.json") != 3 || length("data/CommonEvents.json") != 3) bad += fail("written again");
        if (!host::removeFile("data/CommonEvents.json") || size("data/CommonEvents.json") != -1) bad += fail("deleted again");
        // The next start has everything again.
        exit(bad ? 1 : 0);
    } else if (what != "misc") {
        std::ifstream list(argv[3]);
        std::string path, expected;
        while (std::getline(list, path, '\t') && std::getline(list, expected)) {
            ++n;
            host::FileData *f = host::readFile(path);
            if (!f) { bad += fail(path + " unreadable"); continue; }
            Buf data(f->data, f->data + f->size), want = slurp(expected);
            host::freeFile(f);
            if (!host::fileExists(path) || host::statPath(path).isDir ||
                host::statPath(path).size != (long long)data.size()) bad += fail(path + " stat");
            if (what == "files") {
                if (data != want) bad += fail(path + " differs");
                for (size_t k = 0; k < 60 && !want.empty(); ++k) {   // any part of it, as the event lists are read
                    const size_t at = k * 7919 * 4093 % want.size(), len = std::min(want.size() - at, k * k * 97 + 1);
                    Buf part(len);
                    const int rc = host::readPackedPart(path, at, len, part.data());
                    if (rc < 0) break;
                    if (rc != 1 || memcmp(part.data(), &want[at], len)) { bad += fail(path + " part"); break; }
                }
                uint8_t one;
                if (host::readPackedPart(path, want.size(), 1, &one) == 1) bad += fail(path + " past its end");
                continue;
            }
            Buf px;
            int w = 0, h = 0;
            auto alloc = [](void *c, int w, int h) { ((Buf *)c)->resize((size_t)w * h * 4); return ((Buf *)c)->data(); };
            if (host::decodeImageInto(data.data(), data.size(), &w, &h, alloc, &px) != 1) { bad += fail(path + " decode"); continue; }
            uint8_t *own = nullptr;
            int w2, h2;
            if (host::decodeImage(data.data(), data.size(), &w2, &h2, &own) != 1 || w2 != w || h2 != h ||
                memcmp(own, px.data(), px.size())) bad += fail(path + " decodeImage differs");
            host::freeImage(own);
            // The strip decoder must give the same rows.
            Rows r;
            const int rc = host::decodePngStrips(data.data(), data.size(), 64,
                [](void *c, int w, int h) { ((Rows *)c)->w = w; ((Rows *)c)->h = h; return 1; },
                [](void *c, int y, int n, uint8_t *p) { Rows *r = (Rows *)c; if (y != r->next || n > 64) return 0;
                    r->next += n; r->px.insert(r->px.end(), p, p + (size_t)n * r->w * 4); return 1; }, &r);
            if (rc != -1 && (rc != 1 || r.px != px)) bad += fail(path + " strips differ");
            if (px.size() != want.size()) { bad += fail(path + " wrong size"); continue; }
            double sum = 0;
            for (size_t i = 0; i < px.size(); i += 4) for (int k = 0; k < 4; ++k) {   // as drawn: premultiplied
                const double a = k < 3 ? px[i + k] * px[i + 3] / 255. : px[i + 3];
                const double b = k < 3 ? want[i + k] * want[i + 3] / 255. : want[i + 3];
                sum += (a - b) * (a - b);
            }
            const double psnr = sum == 0 ? 99 : 10 * log10(65025. / (sum / px.size()));
            HpicInfo info;
            const bool webp = data.size() > 4 && !memcmp(data.data(), "RIFF", 4);
            const bool packed = hpic_info(data.data(), data.size(), &info);
            printf("%s format=%d %dx%d stored=%dx%d psnr=%.1f\n", path.c_str(), packed ? info.format : 0, w, h,
                   packed ? info.storedWidth : w, packed ? info.storedHeight : h, psnr);
            if (packed ? psnr < 28 : webp ? psnr < 99 : px != want) bad += fail(path + " quality");
            // Damaged files must be refused, not crash.
            if (packed) for (size_t cut : {(size_t)10, (size_t)HPIC_HEADER, data.size() / 2, data.size() - 1}) {
                Buf part(data.begin(), data.begin() + cut), out;
                host::decodeImageInto(part.data(), part.size(), &w, &h, alloc, &out);
            }
            if (packed) for (int k = 0; k < 40; ++k) {
                Buf broken = data, out;
                broken[(size_t)k * 7919 % broken.size()] ^= 0x55;
                if (hpic_info(broken.data(), broken.size(), &info) && (int64_t)info.width * info.height < 1 << 24)
                    host::decodeImageInto(broken.data(), broken.size(), &w, &h, alloc, &out);
            }
        }
    } else {
        n = 1;
        auto names = host::listDir("img/pictures");
        if (std::count(names.begin(), names.end(), "plain.png") != 1) bad += fail("listing");
        if (!host::statPath("img/pictures").isDir || !host::fileExists("img/pictures/")) bad += fail("folder");
        if (!host::fileExists("IMG/Pictures/PLAIN.png") || !host::fileExists("./img//pictures/plain.png")) bad += fail("case");
        if (host::fileExists("img/pictures/none.png") || host::readFile("img/pictures/none.png")) bad += fail("missing file found");
        // A file written or dropped in afterwards wins over the packed one, and is listed once.
        const uint8_t text[] = "mod";
        if (!host::writeFile("img/pictures/plain.png", text, 3)) bad += fail("write");
        host::FileData *f = host::readFile("img/pictures/plain.png");
        if (!f || f->size != 3) bad += fail("loose file ignored");
        host::freeFile(f);
        names = host::listDir("img/pictures");
        if (std::count(names.begin(), names.end(), "plain.png") != 1) bad += fail("listed twice");
        host::hostimpl::setGameRoot("");
        host::hostimpl::setGameRoot(argv[1]);   // the next start sees it too
        if (host::statPath("img/pictures/plain.png").size != 3) bad += fail("loose file ignored after a restart");
        if (!host::fileExists("img/pictures/bc1.png")) bad += fail("other packed files gone");
        host::removeFile("img/pictures/plain.png");
        if (host::fileExists("img/pictures/plain.png")) bad += fail("deleted, but there");
        host::hostimpl::setGameRoot("");
        host::hostimpl::setGameRoot(argv[1]);
        if (host::statPath("img/pictures/plain.png").size <= 3) bad += fail("packed file not back");
    }
    if (what == "files") {   // the second call of a start comes while other threads read
        std::atomic<int> wrong{0};
        std::vector<std::thread> readers;
        for (int t = 0; t < 3; ++t) readers.emplace_back([&] {
            for (int i = 0; i < 300; ++i) {
                host::FileData *f = host::readFile("data/Map001.json");
                if (!f) ++wrong;
                host::freeFile(f);
            }
        });
        for (int i = 0; i < 300; ++i) host::hostimpl::setGameRoot(argv[1]);
        for (auto &t : readers) t.join();
        if (wrong) bad += fail("read during a second setGameRoot");
    }
    if (bad && *host::hostimpl::packedProblem()) printf("%s", host::packedAdvice().c_str());
    printf("%s: %d checked, %d wrong\n", what.c_str(), n, bad);
    return bad || !n;
}
