// Picture bytes that move to the memory card and come back (shared_bytes.h).
#include "shared_bytes.h"
#include <cassert>
#include <cstdlib>
#include <thread>

static unsigned filesIn(const char *folder) {
    unsigned n = 0;
    if (DIR *d = opendir(folder)) {
        while (dirent *e = readdir(d)) n += e->d_name[0] != '.';
        closedir(d);
    }
    return n;
}

int main() {
    char dir[] = "/tmp/shared_bytes_XXXXXX";
    assert(mkdtemp(dir));
    std::vector<uint8_t> want(300000);
    for (size_t i = 0; i < want.size(); ++i) want[i] = (uint8_t)(i * 31 >> 3);
    const auto same = [&](const SharedBytes &b) {
        return b.size() == want.size() && !memcmp(b.data(), want.data(), want.size());
    };

    SharedBytes off{std::vector<uint8_t>(want)};
    assert(!off.spill() && off.inMemory() && same(off));   // no folder: stays

    picture_spill::start(dir);
    {
        SharedBytes a{std::vector<uint8_t>(want)}, b = a;
        const void *id = a.id();
        assert(a.holders() == 2 && b.id() == id);
        assert(a.spill() == want.size() && !b.inMemory() && !b.empty() && b.size() == want.size());
        assert(!b.spill());
        assert(same(b) && a.inMemory() && a.id() == id);    // both see it again
        assert(a.spill() == want.size() && filesIn(dir) == 1);   // written once
        std::thread t1([&] { assert(same(a)); }), t2([&] { assert(same(b)); });
        t1.join();
        t2.join();
    }
    assert(filesIn(dir) == 0 && picture_spill::totals().onCard == 0);

    int released = 0;
    uint8_t *raw = new uint8_t[want.size()];
    memcpy(raw, want.data(), want.size());
    SharedBytes c = SharedBytes::adopt(raw, want.size(), [&released, raw] { ++released; delete[] raw; });
    assert(c.spill() && released == 1 && same(c));
    c.spill();
    for (unsigned i = 0; i < 9; ++i) unlink(picture_spill::Path(i).s);
    assert(c.size() == want.size() && c.data()[1234] == 0);  // a lost file: zeros, no crash

    SharedBytes d{std::vector<uint8_t>(want)};
    assert(d.spill() && filesIn(dir) == 1);
    picture_spill::start(dir);                               // the next start clears the folder
    assert(filesIn(dir) == 0);
    SharedBytes none = SharedBytes::adopt(nullptr, 0, [&released] { ++released; });
    assert(none.empty() && released == 2 && !none.data());
    rmdir(dir);
    return 0;
}
