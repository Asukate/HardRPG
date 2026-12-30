// Reads a packed MV/MZ game through the runtime's own file layer.
//   reader GAME pictures LIST    LIST: path + expected raw RGBA file per line
//   reader GAME files LIST       LIST: path + expected contents file per line
//   reader GAME misc
#include "host_fs.h"
#include "host_iface.h"
#include "hpic.h"
#include "tex16.h"
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <algorithm>
#include <vector>
typedef std::vector<uint8_t> Buf;
static Buf slurp(const std::string &p) {
    std::ifstream f(p, std::ios::binary);
    return Buf(std::istreambuf_iterator<char>(f), {});
}
static int fail(const std::string &what) { fprintf(stderr, "FAIL %s\n", what.c_str()); return 1; }
struct Rows { Buf px; int w = 0, h = 0, next = 0; };

int main(int argc, char **argv) {
    host::hostimpl::setGameRoot(argv[1]);
    const std::string what = argv[2];
    int bad = 0, n = 0;
    if (what != "misc") {
        std::ifstream list(argv[3]);
        std::string path, expected;
        // The size a path reports is the one its file had before it was packed (plugins compare sizes).
        long long before = -1;
        while (std::getline(list, path, '\t') && std::getline(list, expected)) {
            if (const size_t tab = expected.find('\t'); tab != std::string::npos) {
                before = std::stoll(expected.substr(tab + 1));
                expected.resize(tab);
            }
            ++n;
            host::FileData *f = host::readFile(path);
            if (!f) { bad += fail(path + " unreadable"); continue; }
            Buf data(f->data, f->data + f->size), want = slurp(expected);
            host::freeFile(f);
            if (!host::fileExists(path) || host::statPath(path).isDir ||
                host::statPath(path).size != (before >= 0 ? before : (long long)want.size())) bad += fail(path + " stat");
            if (what == "files") {
                if (data != want) bad += fail(path + " differs");
                for (size_t k = 0; k < 60; ++k) {   // any part of it, as the event lists are read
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
            const bool packed = hpic_info(data.data(), data.size(), &info);
            printf("%s format=%d %dx%d stored=%dx%d psnr=%.1f\n", path.c_str(), packed ? info.format : 0, w, h,
                   packed ? info.storedWidth : w, packed ? info.storedHeight : h, psnr);
            if (packed ? psnr < 28 : px != want) bad += fail(path + " quality");
            if (packed && info.format <= HPIC_4444 && info.storedWidth == w) {
                // Dithering what comes out again must give the stored pixels back.
                Buf pm = want, again((size_t)w * h * 2), first(again.size());
                tex16::premultiplyAndClassify(pm.data(), (size_t)w * h);
                tex16::pack(pm.data(), first.data(), w, h, 0, info.format);
                tex16::premultiplyAndClassify(px.data(), (size_t)w * h);
                tex16::pack(px.data(), again.data(), w, h, 0, info.format);
                if (first != again) bad += fail(path + " dithered twice");
            }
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
        if (std::count(names.begin(), names.end(), "Wide.png") != 1) bad += fail("listing");
        if (!host::statPath("img/pictures").isDir || !host::fileExists("img/pictures/")) bad += fail("folder");
        if (!host::fileExists("IMG/Pictures/wide.PNG") || !host::fileExists("./img//pictures/Wide.png")) bad += fail("case");
        if (host::fileExists("img/pictures/none.png") || host::readFile("img/pictures/none.png")) bad += fail("missing file found");
        // A file written or dropped in afterwards wins over the packed one, and is listed once.
        const uint8_t text[] = "mod";
        if (!host::writeFile("img/pictures/Wide.png", text, 3)) bad += fail("write");
        host::FileData *f = host::readFile("img/pictures/Wide.png");
        if (!f || f->size != 3) bad += fail("loose file ignored");
        host::freeFile(f);
        names = host::listDir("img/pictures");
        if (std::count(names.begin(), names.end(), "Wide.png") != 1) bad += fail("listed twice");
        host::hostimpl::setGameRoot(argv[1]);   // the next start sees it too
        if (host::statPath("img/pictures/Wide.png").size != 3) bad += fail("loose file ignored after a restart");
        if (!host::fileExists("img/pictures/soft.png")) bad += fail("other packed files gone");
        host::removeFile("img/pictures/Wide.png");
        if (host::fileExists("img/pictures/Wide.png") || host::statPath("img/pictures/Wide.png").exists) bad += fail("deleted, but still there");
    }
    printf("%s: %d checked, %d wrong\n", what.c_str(), n, bad);
    return bad || !n;
}
