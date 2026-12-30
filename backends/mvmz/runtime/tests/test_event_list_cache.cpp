// c++ -std=c++17 -O2 tests/test_event_list_cache.cpp -lz -o test
// ./test [path/to/data/Troops.json path/to/data/CommonEvents.json ...]
#include "../src/v8shim/event_list_cache.h"
#undef NDEBUG
#include <cassert>
#include <chrono>
#include <fstream>
#include <iostream>
#include <iterator>

using lazy_json::EventListCache;
static void verify(const std::string &name, const std::string &source,
                   const std::vector<double> &ranges, size_t budget) {
    EventListCache cache;
    auto data = reinterpret_cast<const uint8_t *>(source.data());
    auto then = std::chrono::steady_clock::now();
    assert(cache.populate(name, data, source.size(), ranges, budget));
    auto elapsed = std::chrono::steady_clock::now()-then;
    assert(cache.size() <= budget && cache.count() == ranges.size()/2);
    std::string out;
    // Reverse traversal, exact comparison, invalid name and range, and eviction.
    for (size_t i = ranges.size(); i; i -= 2) {
        size_t off = ranges[i-2], n = ranges[i-1];
        assert(cache.read(name.c_str(), off, n, out));
        assert(source.compare(off,n,out)==0);
        assert(!cache.read("different", off, n, out));
        assert(!cache.read(name.c_str(), off, n+1, out));
    }
    std::cout << name << " " << cache.count() << " slices passed, " << cache.size()
              << " bytes, " << std::chrono::duration<double,std::milli>(elapsed).count() << "ms\n";
    assert(!cache.populate(name, data, source.size(), ranges, cache.size()-1));
    assert(!cache.count() && !cache.size());
    assert(!cache.read(name.c_str(), ranges[0], ranges[1], out));
}

static void mapLists() {
    using lazy_json::MapLists;
    MapLists lists;
    const auto one = [&](const std::string &name, char fill, size_t budget) {
        std::string file(1000, fill);
        file[100] = '[', file[599] = ']', file[700] = '<', file[799] = '>';
        MapLists::Map m;
        if (!MapLists::copy(m, name, (const uint8_t *)file.data(), file.size(), {100,500,700,100}, budget)) return false;
        lists.add(std::move(m), budget);
        return true;
    };
    std::string out;
    assert(one("a", 'a', 1300) && one("b", 'b', 1300) && lists.count() == 2);
    assert(lists.read("a", 100, 500, out) && out.size() == 500 && out[0] == '[' && out[1] == 'a' && out[499] == ']');
    assert(lists.read("b", 700, 100, out) && out.size() == 100 && out[0] == '<' && out[99] == '>');
    assert(!lists.read("a", 101, 500, out) && !lists.read("a", 100, 499, out) && !lists.read("a", 900, 1, out));
    assert(!lists.read("c", 100, 500, out));
    assert(one("c", 'c', 1300) && lists.count() == 2 && !lists.read("a", 100, 500, out));   // the oldest went
    assert(one("b", 'x', 1300) && lists.count() == 2 && lists.read("b", 100, 500, out) && out[1] == 'x');
    assert(!one("d", 'd', 500));                       // bigger than all there is for them
    MapLists::Map m;
    const uint8_t few[10] = {};
    assert(!MapLists::copy(m, "e", few, 10, {5, 20}, 1300));
    lists.forget("b");
    assert(lists.count() == 1);
}

int main(int argc, char **argv) {
    mapLists();
    verify("fixture", std::string(6000,'A') + std::string(100,'b'), {0,4096,5000,1100}, 1000);
    for (int i=1; i<argc; ++i) {
        std::string name = argv[i];
        std::ifstream f(name, std::ios::binary);
        assert(f);
        std::string s(std::istreambuf_iterator<char>{f}, {});
        std::vector<double> ranges;
        // Optional compact MV fixture. Match full arrays with quoted brackets.
        for (size_t pos=0; (pos=s.find("\"list\":[{\"code\"",pos))!=std::string::npos;) {
            auto off=pos+7;
            bool quoted=false;
            unsigned depth=0;
            pos=off;
            do {
                auto c=s.at(pos++);
                if (c=='\\' && quoted) ++pos;
                else if (c=='"') quoted=!quoted;
                else if (!quoted && c=='[') ++depth;
                else if (!quoted && c==']') --depth;
            } while(depth);
            if (pos-off>=1024) {
                ranges.push_back(off);
                ranges.push_back(pos-off);
            }
        }
        assert(!ranges.empty());
        verify(name,s,ranges,(name.find("Troops.json")!=std::string::npos ? 1536u : 1024u) << 10);
    }
}
