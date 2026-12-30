#include "game_sizes.h"
#include "model.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <mutex>
#include <set>
#include <sstream>
#include <sys/stat.h>
#ifdef __vita__
#include <psp2/io/devctl.h>
#include <psp2/io/dirent.h>
#include <psp2/io/stat.h>
#include <psp2/kernel/threadmgr.h>
#else
#include <chrono>
#include <dirent.h>
#include <sys/statvfs.h>
#include <thread>
#endif

namespace hardrpg {
namespace {
void nap(int ms) {
#ifdef __vita__
  sceKernelDelayThread(ms * 1000);
#else
  std::this_thread::sleep_for(std::chrono::milliseconds(ms));
#endif
}
struct Item {
  std::string name;
  bool folder;
  int64_t size, changed;
};
// Calls each(item) for everything in a folder until it returns false. The
// Vita gives an entry's size and time with its name, so a folder costs one
// read per entry and no stat. False when the folder could not be read.
bool list(const std::string &path, const std::function<bool(const Item &)> &each) {
#ifdef __vita__
  // A device on its own needs its slash.
  SceUID d = sceIoDopen(path.back() == ':' ? (path + "/").c_str() : path.c_str());
  if (d < 0)
    return false;
  SceIoDirent e;
  std::memset(&e, 0, sizeof e);
  while (sceIoDread(d, &e) > 0) {
    const auto &t = e.d_stat.st_mtime;
    Item item{e.d_name, SCE_S_ISDIR(e.d_stat.st_mode) != 0, int64_t(e.d_stat.st_size),
              ((((int64_t(t.year) * 13 + t.month) * 32 + t.day) * 24 + t.hour) * 60 + t.minute) * 60 + t.second};
    if (item.name != "." && item.name != ".." && !each(item))
      break;
    std::memset(&e, 0, sizeof e);
  }
  sceIoDclose(d);
  return true;
#else
  DIR *d = opendir(path.c_str());
  if (!d)
    return false;
  while (auto *e = readdir(d)) {
    std::string name = e->d_name;
    struct stat s;
    // Links are left out: they take no room and can lead in circles.
    if (name == "." || name == ".." || lstat((path + "/" + name).c_str(), &s) != 0 ||
        !(S_ISREG(s.st_mode) || S_ISDIR(s.st_mode)))
      continue;
    if (!each({name, bool(S_ISDIR(s.st_mode)), int64_t(s.st_size), int64_t(s.st_mtime)}))
      break;
  }
  closedir(d);
  return true;
#endif
}
// Free and total room, and the cluster size files are rounded up to (0:
// unknown, or a value no card uses).
CardSpace spaceOf(const std::string &storage, int64_t &cluster) {
  CardSpace s;
  cluster = 0;
#ifdef __vita__
  SceIoDevInfo info;
  std::memset(&info, 0, sizeof info);
  auto device = storage.substr(0, storage.find(':') + 1);
  if (sceIoDevctl(device.c_str(), 0x3001, nullptr, 0, &info, sizeof info) >= 0) {
    s.free = int64_t(info.free_size);
    s.total = int64_t(info.max_size);
    cluster = int64_t(info.cluster_size);
  }
#else
  struct statvfs v;
  if (statvfs(storage.c_str(), &v) == 0) {
    s.free = int64_t(v.f_bavail) * int64_t(v.f_frsize);
    s.total = int64_t(v.f_blocks) * int64_t(v.f_frsize);
    cluster = int64_t(v.f_frsize);
  }
#endif
  if (cluster < 512 || cluster > 1024 * 1024 || (cluster & (cluster - 1)))
    cluster = 0;
  return s;
}
bool endsWith(const std::string &s, const char *end) {
  const size_t n = std::strlen(end);
  return s.size() >= n && s.compare(s.size() - n, n, end) == 0;
}
// Folders games keep saves in: playing changes them, and that must not cost
// a new count of the whole game.
bool saveFolder(const std::string &name) {
  auto n = lower(name);
  return endsWith(n, "save") || endsWith(n, "saves") || endsWith(n, "savedata");
}
// A save made by the stock scripts of XP, VX and VX Ace, or by 2000/2003.
bool rgssSave(const std::string &n) {
  return n.compare(0, 4, "save") == 0 && (endsWith(n, ".rxdata") || endsWith(n, ".rvdata") || endsWith(n, ".rvdata2"));
}
bool lcfSave(const std::string &n) { return n.compare(0, 4, "save") == 0 && endsWith(n, ".lsd"); }
// A save slot of MV or MZ: file1.rpgsave, file0.rmmzsave (the autosave).
// Beside them are config and global, which are not saves.
bool webSave(const std::string &n) {
  return (endsWith(n, ".rpgsave") || endsWith(n, ".rmmzsave")) && n.compare(0, 4, "file") == 0 && n.size() > 4 &&
         n[4] >= '0' && n[4] <= '9';
}
// OpenDT's: SAVE1.DAT (Dante 98 II) and SAVEDATA.1 (Dante 98).
bool danteSave(const std::string &n) {
  return (n.size() == 9 && n.compare(0, 4, "save") == 0 && endsWith(n, ".dat")) ||
         (n.size() == 10 && n.compare(0, 9, "savedata.") == 0);
}
constexpr const char *cacheVersion = "hardrpg-sizes-3";
constexpr size_t cacheLines = 1000;
} // namespace

GameSizes::FileKind GameSizes::kindOf(const std::string &name, bool inSaveFolder, const std::string &folder) {
  static const std::map<std::string, FileKind> kinds = [] {
    std::map<std::string, FileKind> m;
    auto add = [&](FileKind k, std::initializer_list<const char *> list) {
      for (auto e : list)
        m[e] = k;
    };
    // rpgmvp, png_ and so on: MV's and MZ's encrypted files.
    add(Pictures, {"png", "jpg", "jpeg", "bmp", "gif", "webp", "tga", "ico", "xyz", "rpgmvp", "png_", "psd"});
    add(Sounds, {"ogg", "oga", "mp3", "wav", "mid", "midi", "wma", "m4a", "aac", "flac", "opus", "mod", "it", "xm", "s3m",
                 "rpgmvo", "rpgmvm", "ogg_", "m4a_"});
    add(Videos, {"mp4", "m4v", "webm", "avi", "mpg", "mpeg", "wmv", "ogv", "mkv", "mov", "flv"});
    add(Data, {"json", "rxdata", "rvdata", "rvdata2", "rb", "js", "html", "htm", "css", "txt", "csv", "xml", "yaml", "yml",
               "ini", "lmu", "lmt", "ldb", "dat", "rxproj", "rvproj", "rvproj2", "r3proj", "rpgproject", "rmmzproject"});
    add(Packed, {"rgssad", "rgss2a", "rgss3a", "zip", "7z", "rar", "hdi", "hdm", "hdf", "nhd", "fdi", "fdd", "d88", "d98",
                 "dim", "xdf", "nfd", "img", "vhd"});
    add(SaveFiles, {"lsd", "rpgsave", "rmmzsave"});
    return m;
  }();
  auto n = lower(name);
  auto dot = n.rfind('.');
  auto found = dot == std::string::npos ? kinds.end() : kinds.find(n.substr(dot + 1));
  auto kind = found == kinds.end() ? Other : found->second;
  if (rgssSave(n) || (inSaveFolder && (kind == Data || kind == Other)))
    return SaveFiles;
  if (n.compare(0, 9, "hardrpg.p") == 0) // the game packer's container
    return Packed;
  if (kind == Other && !folder.empty()) {
    static const std::map<std::string, FileKind> places = {
        {"img", Pictures},  {"graphics", Pictures}, {"audio", Sounds}, {"movies", Videos},
        {"movie", Videos}, {"videos", Videos},     {"data", Data},    {"js", Data}};
    const auto where = lower(folder);
    for (size_t at = 0; at <= where.size();) {
      const auto end = std::min(where.find('/', at), where.size());
      auto place = places.find(where.substr(at, end - at));
      if (place != places.end())
        return place->second;
      at = end + 1;
    }
  }
  return kind;
}
std::string sizeText(int64_t bytes) {
  char text[32];
  double mb = bytes / 1048576.0;
  if (mb >= 1000)
    std::snprintf(text, sizeof text, "%.1f GB", mb / 1024);
  else if (mb >= 10)
    std::snprintf(text, sizeof text, "%.0f MB", mb);
  else
    std::snprintf(text, sizeof text, "%.1f MB", mb);
  return text;
}

std::string countText(int64_t n) {
  std::string d = std::to_string(n), out;
  for (size_t i = 0; i < d.size(); ++i) {
    if (i > 0 && (d.size() - i) % 3 == 0)
      out += ',';
    out += d[i];
  }
  return out;
}

struct GameSizes::State {
  struct Record {
    std::string stamp;
    Tally inside; // all but the files directly in the folder and its saves
    Tally held;   // what the packer's container holds, by kind
    Size size;
  };
  std::string root, file;
  std::mutex lock;
  std::deque<std::string> queue;
  std::deque<Game> games;
  std::set<std::string> recount;
  std::vector<std::string> storage;
  bool spaceWanted = false, ownWanted = false;
  std::string app;
  std::set<std::string> except;
  Results found;
  int pending = 0;
  std::atomic<bool> stop{false}, allowed{false};
  std::atomic<int> walked{0};
  // The thread's own.
  std::map<std::string, Record> records;
  std::map<std::string, Saves> saved;
  std::map<std::string, int64_t> clusters;
  bool canSave = true, dirty = false;
  int listed = 0;

  // Waits while the launcher is busy; false when the thread should end.
  bool go() {
    while (!stop && !allowed)
      nap(15);
    return !stop;
  }
  static std::vector<std::string> fields(const std::string &line) {
    std::vector<std::string> out;
    for (size_t at = 0;;) {
      auto end = line.find('\t', at);
      out.push_back(line.substr(at, end == std::string::npos ? end : end - at));
      if (end == std::string::npos)
        return out;
      at = end + 1;
    }
  }
  static std::string text(const Tally &t) {
    std::string out;
    for (auto b : t.bytes)
      out += std::to_string(b) + ",";
    return out + std::to_string(t.files) + "," + std::to_string(t.folders) + "," + (t.partial ? "1" : "0") + "," + (t.packed ? "1" : "0");
  }
  static bool parse(const std::string &text, Tally &t) {
    int64_t v[KindCount + 4];
    const char *at = text.c_str();
    for (int i = 0; i < KindCount + 4; ++i) {
      char *end = nullptr;
      v[i] = std::strtoll(at, &end, 10);
      if (end == at || v[i] < 0 || *end != (i + 1 < KindCount + 4 ? ',' : 0))
        return false;
      at = end + 1;
    }
    std::copy(v, v + KindCount, t.bytes);
    t.files = v[KindCount], t.folders = v[KindCount + 1], t.partial = v[KindCount + 2] != 0, t.packed = v[KindCount + 3] != 0;
    return true;
  }
  void load() {
    try {
      std::istringstream in(readFile(file, 2 * 1024 * 1024));
      std::string line;
      if (!std::getline(in, line) || line != cacheVersion)
        return;
      Results kept;
      while (std::getline(in, line)) {
        auto f = fields(line);
        // S, game, saves, newest, on a disk, files outside, folder
        if (f.size() == 7 && f[0] == "S") {
          Saves s;
          if (!parse(f[5], s.outside))
            continue;
          s.count = std::atoi(f[2].c_str());
          s.newest = std::strtoll(f[3].c_str(), nullptr, 10);
          s.onDisk = f[4] == "1";
          s.folder = f[6];
          kept.saves[f[1]] = saved[f[1]] = s;
        }
        // P, path, stamp, inside, all, held
        if (f.size() == 6 && f[0] == "P") {
          Record r;
          r.stamp = f[2];
          if (!parse(f[3], r.inside) || !parse(f[4], r.size.tally) || !parse(f[5], r.held))
            continue;
          kept.paths[f[1]] = r.size;
          records[f[1]] = std::move(r);
        }
      }
      std::lock_guard<std::mutex> hold(lock);
      found.paths.insert(kept.paths.begin(), kept.paths.end());
      found.saves.insert(kept.saves.begin(), kept.saves.end());
    } catch (const std::exception &) {
      // No counts yet, or a damaged file: they are made again.
    }
  }
  void save() {
    dirty = false;
    if (!canSave)
      return;
    std::string out = std::string(cacheVersion) + "\n";
    size_t lines = 0;
    for (auto &r : records) {
      if (++lines > cacheLines)
        break;
      out += "P\t" + r.first + "\t" + r.second.stamp + "\t" + text(r.second.inside) + "\t" + text(r.second.size.tally) + "\t" + text(r.second.held) + "\n";
    }
    lines = 0;
    for (auto &s : saved) {
      if (++lines > cacheLines)
        break;
      out += "S\t" + s.first + "\t" + std::to_string(s.second.count) + "\t" + std::to_string(s.second.newest) + "\t" +
             (s.second.onDisk ? "1" : "0") + "\t" + text(s.second.outside) + "\t" + s.second.folder + "\n";
    }
    try {
      atomicWrite(file, out);
    } catch (const std::exception &) {
      // A full card: the counts are only kept until HardRPG closes.
      std::remove((file + ".tmp").c_str());
      canSave = false;
    }
  }
  int64_t clusterFor(const std::string &path) const {
    int64_t cluster = 0;
    size_t best = 0;
    for (auto &c : clusters)
      if (c.first.size() > best && path.compare(0, c.first.size(), c.first) == 0) {
        best = c.first.size();
        cluster = c.second;
      }
    // The app itself is always on the main card.
    if (!best && path.compare(0, 5, "app0:") == 0 && clusters.count("ux0:/"))
      cluster = clusters.at("ux0:/");
    return cluster;
  }
  void count(Tally &t, const Item &i, int64_t cluster, bool inSaves, const std::string &folder = {}) {
    t.bytes[kindOf(i.name, inSaves, folder)] += onCard(i.size, cluster);
    ++t.files;
  }
  // What the packer's container in this folder holds, by kind: its index
  // (hpak.h) has the names by folder and the sizes by the hash of the path.
  static uint64_t pathHash(const std::string &path) {
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : path)
      h = (h ^ (c >= 'A' && c <= 'Z' ? c + 32 : c)) * 1099511628211ull;
    return h;
  }
  void lookInside(const std::string &pak, Tally &held) {
    std::string d;
    try {
      d = readFile(pak, 16 * 1024 * 1024);
    } catch (const std::exception &) {
      return;
    }
    uint32_t n[3];
    if (d.size() < 24 || d.compare(0, 8, "HPAK0001") != 0)
      return;
    std::memcpy(n, d.data() + 8, sizeof n);
    const uint64_t folderAt = 24 + uint64_t(n[0]) * 20, nameAt = folderAt + uint64_t(n[1]) * 16;
    if (nameAt + n[2] > d.size())
      return;
    // The entry with this hash in a table sorted by it, or null.
    auto find = [&](uint64_t at, uint32_t rows, size_t step, uint64_t hash) -> const char * {
      uint32_t lo = 0, hi = rows;
      while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        uint64_t h;
        std::memcpy(&h, d.data() + at + uint64_t(mid) * step, 8);
        if (h == hash)
          return d.data() + at + uint64_t(mid) * step;
        h < hash ? lo = mid + 1 : hi = mid;
      }
      return nullptr;
    };
    std::vector<std::pair<std::string, int>> todo{{"", 0}};
    std::set<uint32_t> seen; // files with the same contents share one copy
    while (!todo.empty() && go()) {
      const auto folder = std::move(todo.back());
      todo.pop_back();
      const char *row = find(folderAt, n[1], 16, pathHash(folder.first));
      if (!row || folder.second > 24)
        continue;
      uint32_t span[2];
      std::memcpy(span, row + 8, sizeof span);
      if (uint64_t(span[0]) + span[1] > n[2])
        continue;
      for (uint32_t at = 0; at < span[1];) {
        const char *name = d.data() + nameAt + span[0] + at;
        const std::string entry(name, strnlen(name, span[1] - at));
        at += uint32_t(entry.size()) + 1;
        if (entry.empty())
          continue;
        auto path = folder.first.empty() ? entry : folder.first + "/" + entry;
        if (const char *file = find(24, n[0], 20, pathHash(path))) {
          uint32_t v[2]; // where, size
          std::memcpy(v, file + 8, sizeof v);
          ++held.files;
          if (seen.insert(v[0]).second)
            held.bytes[kindOf(entry, false, folder.first)] += v[1];
        } else
          todo.push_back({std::move(path), folder.second + 1});
      }
      nap(1);
    }
  }
  // The container's bytes, told apart by what is in it. What is left (the
  // index, the space between files) goes with the biggest kind.
  static void unpackKinds(Tally &t, const Tally &held) {
    t.packed = held.packed;
    const int64_t room = t.bytes[Packed], inside = held.total();
    if (inside <= 0 || inside > room)
      return;
    int most = 0;
    for (int k = 0; k < KindCount; ++k) {
      t.bytes[k] += held.bytes[k];
      if (held.bytes[k] > held.bytes[most])
        most = k;
    }
    t.bytes[Packed] -= inside;
    const int64_t rest = std::min(t.bytes[Packed], inside / 20 + (int64_t(1) << 20));
    t.bytes[Packed] -= rest;
    t.bytes[most] += rest;
  }
  // Everything in a folder, the folder itself included. False when stopped.
  // game: the game's folder, so that the names of the folders in it count.
  bool walk(const std::string &top, Tally &t, bool inSaves, const std::set<std::string> *skip = nullptr, size_t game = std::string::npos) {
    const int64_t cluster = clusterFor(top);
    std::vector<std::pair<std::string, int>> todo{{top, 1}};
    while (!todo.empty()) {
      auto next = std::move(todo.back());
      todo.pop_back();
      ++t.folders;
      if (!list(next.first, [&](const Item &i) {
            if (i.folder) {
              auto path = next.first + "/" + i.name;
              if (skip && skip->count(path))
                return go();
              if (next.second < 24)
                todo.push_back({std::move(path), next.second + 1});
              else
                t.partial = true;
            } else
              count(t, i, cluster, inSaves, game < next.first.size() ? next.first.substr(game) : std::string());
            // A folder can hold thousands of files: let pictures and sounds
            // read the card in between.
            if (++listed % 512 == 0)
              nap(1);
            return go();
          }))
        t.partial = true;
      if (!go())
        return false;
      nap(1);
    }
    return true;
  }
  // The size of one game folder or file. False when stopped.
  bool measure(const std::string &path, bool again) {
    const int64_t cluster = clusterFor(path);
    auto gone = [&] {
      if (records.erase(path))
        dirty = true;
      Size s;
      s.readable = false;
      report(path, s);
      return true;
    };
    struct stat top;
    if (stat(path.c_str(), &top) != 0)
      return gone();
    auto old = records.find(path);
    auto keep = [&](Record r) {
      if (old == records.end() || old->second.stamp != r.stamp || !(old->second.size == r.size))
        dirty = true;
      report(path, r.size);
      records[path] = std::move(r);
      return true;
    };
    if (!S_ISDIR(top.st_mode)) {
      Record r;
      r.stamp = "file";
      count(r.size.tally, {path.substr(path.rfind('/') + 1), false, int64_t(top.st_size), 0}, cluster, false);
      return keep(std::move(r));
    }
    // The first two levels: enough to see that a game was updated, patched
    // or replaced. Saves are written beside the game's files or in a save
    // folder; those are counted every time.
    Tally live;
    std::string seen = std::to_string(cluster) + "|";
    std::vector<std::string> folders, saveFolders;
    if (!list(path, [&](const Item &i) {
          if (!i.folder)
            count(live, i, cluster, false);
          else if (saveFolder(i.name))
            saveFolders.push_back(path + "/" + i.name);
          else {
            folders.push_back(i.name);
            seen += i.name + "/" + std::to_string(i.changed) + "|";
          }
          return go();
        }))
      return stop ? false : gone();
    if (!go())
      return false;
    for (auto &f : folders) {
      int entries = 0;
      uint64_t sum = 0;
      list(path + "/" + f, [&](const Item &i) {
        if (i.folder && saveFolder(i.name)) {
          saveFolders.push_back(path + "/" + f + "/" + i.name);
          return go();
        }
        // Added up, so the order the card lists them in does not matter.
        auto text = i.name + "|" + std::to_string(i.folder ? i.changed : i.size);
        sum += std::hash<std::string>()(text);
        ++entries;
        return go();
      });
      if (!go())
        return false;
      seen += f + ":" + std::to_string(entries) + ":" + std::to_string(sum) + "|";
    }
    for (auto &f : saveFolders)
      if (!walk(f, live, true))
        return false;
    // Packed by the game packer: beside index.html (MV's is in www).
    std::string pak;
    bool packed = false;
    for (auto where : {"", "/www"}) {
      struct stat s;
      for (auto name : {"/hardrpg-packed.json", "/hardrpg.pak"})
        if (stat((path + where + name).c_str(), &s) == 0) {
          packed = true;
          seen += std::to_string(int64_t(s.st_size)) + "/" + std::to_string(int64_t(s.st_mtime)) + "|";
          if (std::strcmp(name, "/hardrpg.pak") == 0)
            pak = path + where + name;
        }
    }
    Record r;
    r.stamp = key(seen);
    if (!again && old != records.end() && old->second.stamp == r.stamp && !old->second.inside.partial)
      r.inside = old->second.inside, r.held = old->second.held; // the same game
    else {
      ++walked;
      const std::set<std::string> skip(saveFolders.begin(), saveFolders.end());
      for (auto &f : folders)
        if (!walk(path + "/" + f, r.inside, false, &skip, path.size() + 1))
          return false;
      r.held.packed = packed;
      if (!pak.empty())
        lookInside(pak, r.held);
      if (!go())
        return false;
    }
    r.size.tally = r.inside;
    r.size.tally.add(live);
    unpackKinds(r.size.tally, r.held);
    return keep(std::move(r));
  }
  void report(const std::string &path, const Size &size) {
    std::lock_guard<std::mutex> hold(lock);
    found.paths[path] = size;
  }

  // A game's saves. The places come from the engines: see "Where saves are"
  // in docs/NATIVE-LAUNCHER.md. False when stopped.
  bool findSaves(const Game &g) {
    Saves out;
    std::set<std::string> files;
    std::vector<std::string> into;
    // The saves directly in a folder; its save folders go in `into`.
    auto look = [&](const std::string &folder, bool (*isSave)(const std::string &), bool open) {
      struct stat s;
      if (stat(folder.c_str(), &s) != 0)
        return; // not made yet
      if (!list(folder, [&](const Item &i) {
            if (i.folder) {
              if (open && saveFolder(i.name))
                into.push_back(folder + "/" + i.name);
            } else if (isSave(lower(i.name)))
              files.insert(folder + "/" + i.name);
            return go();
          }))
        out.readable = false;
    };
    // The folder HardRPG keeps for the game, and what it takes.
    auto own = [&](const char *engine) {
      auto folder = root + "/saves/" + engine + "/" + g.id;
      return directory(folder) ? folder : std::string();
    };
    if (g.engine >= 1 && g.engine <= 3) {
      look(g.folder, rgssSave, true);
      for (auto &f : into)
        look(f, [](const std::string &n) { return endsWith(n, ".rxdata") || endsWith(n, ".rvdata") || endsWith(n, ".rvdata2"); },
             false);
      // Saves with names or places of their own (Pokemon Essentials keeps
      // them in HardRPG's saves folder): the ones the game was seen writing.
      const auto backups = root + "/save-backups/" + g.id;
      std::vector<std::string> slots;
      if (directory(backups))
        list(backups, [&](const Item &i) {
          if (i.folder)
            slots.push_back(i.name);
          return go();
        });
      for (auto &slot : slots) {
        std::string at;
        try {
          at = readFile(backups + "/" + slot + "/path.txt", 4096);
        } catch (const std::exception &) {
          continue;
        }
        if (at.empty())
          continue;
        const bool absolute = at[0] == '/' || at.find(':') != std::string::npos;
        if (!absolute)
          at = g.folder + "/" + at;
        struct stat s;
        if (stat(at.c_str(), &s) != 0 || !S_ISREG(s.st_mode))
          continue;
        files.insert(at);
        if (at.compare(0, g.folder.size() + 1, g.folder + "/") != 0) {
          out.outside.bytes[SaveFiles] += onCard(s.st_size, clusterFor(at));
          ++out.outside.files;
        }
      }
    } else if (g.engine == 4) {
      auto folder = own("easyrpg");
      if (!folder.empty()) {
        look(folder, lcfSave, false);
        if (!walk(folder, out.outside, true))
          return false;
      }
      // Copied to HardRPG's folder when the game first starts.
      if (files.empty())
        look(g.folder, lcfSave, false);
      out.folder = root + "/saves/easyrpg/" + g.id;
    } else if (g.engine == formatMV || g.engine == formatMZ) {
      // save, next to index.html; MV before 1.3 kept it beside www.
      look(g.folder, webSave, true);
      const bool www = directory(g.folder + "/www");
      if (www)
        look(g.folder + "/www", webSave, true);
      // Where the first one will go; a ZIP not unpacked yet cannot tell.
      if (www || directory(g.folder))
        out.folder = g.folder + (www ? "/www/save" : "/save");
      for (auto &f : into)
        look(f, webSave, false);
    } else if (g.engine == formatPC98) {
      auto folder = own("opendt");
      if (!folder.empty()) {
        look(folder, danteSave, false);
        Tally t;
        if (!walk(folder, t, false))
          return false;
        out.outside.add(t);
      }
      folder = own("np2kai");
      if (!folder.empty()) {
        if (!walk(folder, out.outside, false))
          return false;
        if (files.empty()) {
          out.onDisk = true;
          out.folder = folder;
        }
      }
    }
    if (!go())
      return false;
    out.count = int(files.size());
    bool first = true;
    for (auto &f : files) {
      struct stat s;
      if (stat(f.c_str(), &s) == 0 && (first || int64_t(s.st_mtime) > out.newest)) {
        first = false;
        out.newest = s.st_mtime;
        out.folder = f.substr(0, f.rfind('/'));
      }
    }
    auto old = saved.find(g.id);
    if (out.readable && (old == saved.end() || !(old->second == out))) {
      saved[g.id] = out;
      dirty = true;
    }
    std::lock_guard<std::mutex> hold(lock);
    found.saves[g.id] = out;
    return true;
  }
  // HardRPG's data folder without the games in it, and the app.
  bool measureOwn(const std::string &appFolder, std::set<std::string> skip) {
    Own own;
    own.known = true;
    Tally data, program;
    skip.insert(root + "/games");
    if (!walk(root, data, false, &skip))
      return false;
    if (!appFolder.empty() && !walk(appFolder, program, false))
      return false;
    own.readable = !data.partial && !program.partial;
    own.data = data.total();
    own.app = program.total();
    std::lock_guard<std::mutex> hold(lock);
    found.own = own;
    return true;
  }
  void run() {
    load();
    while (!stop) {
      std::string path, program;
      Game game;
      std::set<std::string> skip;
      std::vector<std::string> cards;
      enum { None, Saved, Path, Ours } job = None;
      bool again = false;
      {
        std::lock_guard<std::mutex> hold(lock);
        if (spaceWanted) {
          spaceWanted = false;
          cards = storage;
        }
      }
      // Quick, and the sizes need the cluster size: not held back.
      for (auto &c : cards) {
        int64_t cluster = 0;
        auto s = spaceOf(c, cluster);
        clusters[c] = cluster;
        std::lock_guard<std::mutex> hold(lock);
        found.space[c] = s;
      }
      if (allowed) {
        std::lock_guard<std::mutex> hold(lock);
        // Saves take a few reads each, so all of them come first.
        if (spaceWanted) {
        } else if (!games.empty()) {
          game = std::move(games.front());
          games.pop_front();
          job = Saved;
        } else if (!queue.empty()) {
          path = queue.front();
          queue.pop_front();
          again = recount.erase(path) > 0;
          job = Path;
        } else if (ownWanted) {
          ownWanted = false;
          program = app;
          skip = except;
          job = Ours;
        }
        pending = job != None;
      }
      if (job == None) {
        if (dirty && allowed)
          save();
        nap(30);
        continue;
      }
      if (!(job == Saved  ? findSaves(game)
            : job == Path ? measure(path, again)
                          : measureOwn(program, std::move(skip))))
        return;
      // A long count is kept at once.
      if (dirty && job == Path)
        save();
      std::lock_guard<std::mutex> hold(lock);
      pending = 0;
    }
  }
};

#ifdef __vita__
namespace {
int sizesEntry(SceSize, void *argument) {
  auto *run = *static_cast<std::function<void()> **>(argument);
  try {
    (*run)();
  } catch (const std::exception &) {
  }
  delete run;
  sceKernelExitDeleteThread(0);
  return 0;
}
} // namespace
#else
struct GameSizes::Thread {
  std::thread t;
};
#endif

GameSizes::GameSizes(const std::string &root) : state(std::make_shared<State>()) {
  state->root = root;
  state->file = root + "/cache/game-sizes.txt";
  auto s = state;
#ifdef __vita__
  // Below every other launcher thread, off the core that draws.
  auto *run = new std::function<void()>([s] { s->run(); });
  SceUID id = sceKernelCreateThread("hardrpg_game_sizes", sizesEntry, 0x10000100 + 30, 128 * 1024, 0,
                                    SCE_KERNEL_CPU_MASK_USER_1, nullptr);
  if (id < 0 || sceKernelStartThread(id, sizeof run, &run) < 0) {
    if (id >= 0)
      sceKernelDeleteThread(id);
    delete run;
  }
#else
  thread.reset(new Thread{std::thread([s] { s->run(); })});
#endif
}
GameSizes::~GameSizes() {
  state->stop = true;
#ifndef __vita__
  thread->t.join();
#endif
}
void GameSizes::want(const std::vector<std::string> &paths, const std::vector<Game> &games,
                     const std::vector<std::string> &storage, bool recount) {
  std::lock_guard<std::mutex> hold(state->lock);
  state->queue.assign(paths.begin(), paths.end());
  state->games.assign(games.begin(), games.end());
  state->storage = storage;
  state->spaceWanted = true;
  if (recount)
    state->recount.insert(paths.begin(), paths.end());
}
void GameSizes::wantOwn(const std::string &app, const std::vector<std::string> &except) {
  std::lock_guard<std::mutex> hold(state->lock);
  state->app = app;
  state->except.clear();
  state->except.insert(except.begin(), except.end());
  state->ownWanted = true;
}
void GameSizes::first(const std::string &path, const std::string &id) {
  std::lock_guard<std::mutex> hold(state->lock);
  auto &q = state->queue;
  auto at = std::find(q.begin(), q.end(), path);
  if (at != q.end() && at != q.begin()) {
    q.erase(at);
    q.push_front(path);
  }
  auto &g = state->games;
  auto game = std::find_if(g.begin(), g.end(), [&](const Game &x) { return x.id == id; });
  if (game != g.end() && game != g.begin()) {
    auto one = *game;
    g.erase(game);
    g.push_front(one);
  }
}
void GameSizes::allow(bool on) { state->allowed = on; }
bool GameSizes::poll(Results &all) {
  std::lock_guard<std::mutex> hold(state->lock);
  auto &found = state->found;
  bool changed = false;
  auto take = [&](auto &from, auto &to) {
    for (auto &f : from) {
      auto at = to.find(f.first);
      if (at != to.end() && at->second == f.second)
        continue;
      to[f.first] = f.second;
      changed = true;
    }
    from.clear();
  };
  take(found.paths, all.paths);
  take(found.saves, all.saves);
  take(found.space, all.space);
  if (found.own.known) {
    all.own = found.own;
    found.own = Own();
    changed = true;
  }
  return changed;
}
int GameSizes::left() const {
  std::lock_guard<std::mutex> hold(state->lock);
  return int(state->queue.size() + state->games.size()) + state->ownWanted + state->pending;
}
int GameSizes::walks() const { return state->walked; }
} // namespace hardrpg
