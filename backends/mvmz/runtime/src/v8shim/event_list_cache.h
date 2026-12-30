#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>
#include <zlib.h>

namespace lazy_json {
// An optional copy of the original list bytes, independent of the V8 heap.
// Each list is an independent stream; a getter never inflates unrelated pages.
// Limit both the index and the payload. Oversize databases stay file-backed.
class EventListCache {
    struct Entry {
        uint32_t offset, length;
        std::vector<uint8_t> packed;
    };
    std::vector<Entry> entries;
    std::string path;
    size_t bytes = 0;
public:
    size_t size() const { return bytes; }
    size_t count() const { return entries.size(); }
    void clear() {
        std::vector<Entry>().swap(entries);
        path.clear();
        bytes = 0;
    }

    bool populate(const std::string &name, const uint8_t *data, size_t n,
                  const std::vector<double> &ranges, size_t budget) {
        clear();
        if (!data || n > (32u << 20) || ranges.empty() || ranges.size() % 2 ||
            ranges.size() > 16384 || (ranges.size()/2) * sizeof(Entry) >= budget) return false;
        z_stream z{};
        if (deflateInit(&z, Z_BEST_SPEED) != Z_OK) return false;
        struct End { z_stream *z; ~End() { deflateEnd(z); } } end{&z};
        try {
            std::vector<uint8_t> scratch;
            entries.reserve(ranges.size()/2);
            bytes = entries.capacity() * sizeof(Entry);
            for (size_t i = 0; i < ranges.size(); i += 2) {
                const auto off = static_cast<uint32_t>(ranges[i]);
                const auto len = static_cast<uint32_t>(ranges[i+1]);
                if (off >= n || !len || len > n - off || len > (1u << 20) ||
                    (!entries.empty() && off <= entries.back().offset)) break;
                if (deflateReset(&z) != Z_OK) break;
                const size_t cap = deflateBound(&z, len);
                if (scratch.size() < cap) scratch.resize(cap);
                z.next_in = const_cast<Bytef *>(data + off);
                z.avail_in = len;
                z.next_out = scratch.data();
                z.avail_out = static_cast<uInt>(cap);
                if (deflate(&z, Z_FINISH) != Z_STREAM_END || bytes + z.total_out > budget) break;
                entries.push_back({off, len, std::vector<uint8_t>(scratch.begin(),
                                                               scratch.begin()+z.total_out)});
                bytes += entries.back().packed.capacity();
            }
            if (entries.size() == ranges.size()/2 && bytes <= budget) {
                path = name;
                return true;
            }
        } catch (...) {
            // The file is still available if there is no room for a copy.
        }
        clear();
        return false;
    }
    bool read(const char *name, size_t off, size_t len, std::string &out) const {
        if (entries.empty() || path != name) return false;
        auto it = std::lower_bound(entries.begin(), entries.end(), off,
            [](const Entry &e, size_t value){ return e.offset < value; });
        if (it == entries.end() || it->offset != off || it->length != len) return false;
        out.resize(len);
        uLongf got = len;
        return uncompress(reinterpret_cast<Bytef *>(&out[0]), &got,
                          it->packed.data(), it->packed.size()) == Z_OK && got == len;
    }
};

// The event lists of the last few maps as they are in the files, for the reads
// that otherwise go to the card one by one, on the game's thread, while the
// loading threads read the new map's pictures.
class MapLists {
public:
    struct Map {
        struct Part { uint32_t offset, length; size_t at; };
        std::string path, bytes;
        std::vector<Part> parts;      // in file order
    };
    // Any thread. False: nothing worth keeping, or no room.
    static bool copy(Map &map, const std::string &path, const uint8_t *data, size_t n,
                     const std::vector<double> &ranges, size_t budget) {
        size_t all = 0;
        for (size_t i = 1; i < ranges.size(); i += 2) all += (size_t)ranges[i];
        if (!data || !all || all > budget || ranges.size() % 2) return false;
        try {
            map.parts.reserve(ranges.size() / 2);
            map.bytes.reserve(all);
            for (size_t i = 0; i < ranges.size(); i += 2) {
                const size_t off = (size_t)ranges[i], len = (size_t)ranges[i + 1];
                if (off > n || len > n - off || (i && off <= map.parts.back().offset)) return false;
                map.parts.push_back({(uint32_t)off, (uint32_t)len, map.bytes.size()});
                map.bytes.append((const char *)data + off, len);
            }
            map.path = path;
            return true;
        } catch (...) {
            return false;             // the file is still there
        }
    }
    // Takes the map in; the ones not loaded for longest go when all are over `budget`.
    void add(Map &&map, size_t budget) {
        forget(map.path);
        size_t sum = map.bytes.size();
        for (const Map &m : maps) sum += m.bytes.size();
        while (!maps.empty() && sum > budget) {
            sum -= maps.front().bytes.size();
            maps.erase(maps.begin());
        }
        maps.push_back(std::move(map));
    }
    void forget(const std::string &path) {
        for (size_t i = 0; i < maps.size(); ++i)
            if (maps[i].path == path) { maps.erase(maps.begin() + i); return; }
    }
    void clear() { std::vector<Map>().swap(maps); }
    size_t count() const { return maps.size(); }
    bool read(const char *path, size_t off, size_t len, std::string &out) const {
        for (const Map &m : maps) {
            if (m.path != path) continue;
            auto it = std::lower_bound(m.parts.begin(), m.parts.end(), off,
                [](const Map::Part &p, size_t value) { return p.offset < value; });
            if (it == m.parts.end() || it->offset != off || it->length != len) return false;
            out.assign(m.bytes, it->at, len);
            return true;
        }
        return false;
    }

private:
    std::vector<Map> maps;
};
} // namespace lazy_json
