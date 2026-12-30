#pragma once
#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace hardrpg {
// A card's room, as the system reports it. -1: unknown.
struct CardSpace {
  int64_t free = -1, total = -1;
  bool operator==(const CardSpace &o) const { return free == o.free && total == o.total; }
};
// The space each game takes on the memory card, counted on a thread of its
// own. A game folder can hold 30,000 files, so a count is kept in a small
// file and shown at once on the next start; the thread then only checks
// whether the game changed (its first two folder levels, a handful of reads)
// and counts again when it did. It works only while allowed (nobody is
// moving around the library) and stops at once when asked.
//
// It also finds each game's saves: every engine keeps them somewhere else.
class GameSizes {
public:
  // What kind of file, told by its name. Packed: files that hold others and
  // are not opened to look inside (RGSS archives, ZIPs, disk images).
  enum FileKind { Pictures, Sounds, Videos, Data, Packed, SaveFiles, Other, KindCount };
  struct Tally {
    int64_t bytes[KindCount] = {};
    int64_t files = 0, folders = 0;
    bool partial = false; // a folder in it could not be read
    bool packed = false;  // made by the HardRPG game packer
    int64_t total() const {
      int64_t sum = 0;
      for (auto b : bytes)
        sum += b;
      return sum;
    }
    void add(const Tally &o) {
      for (int i = 0; i < KindCount; ++i)
        bytes[i] += o.bytes[i];
      files += o.files;
      folders += o.folders;
      partial = partial || o.partial;
      packed = packed || o.packed;
    }
    bool operator==(const Tally &o) const {
      for (int i = 0; i < KindCount; ++i)
        if (bytes[i] != o.bytes[i])
          return false;
      return files == o.files && folders == o.folders && partial == o.partial && packed == o.packed;
    }
  };
  // One game folder or file. Not readable: gone, or the card refused.
  struct Size {
    Tally tally;
    bool readable = true;
    bool operator==(const Size &o) const { return readable == o.readable && tally == o.tally; }
  };
  // A game's saves.
  struct Saves {
    int count = 0;
    int64_t newest = 0; // when the last one was written
    std::string folder; // where that one is, or where the first will go
    bool readable = true;
    bool onDisk = false; // on the game's own disk image (PC-98): not countable
    Tally outside;       // files kept for the game outside its folder
    bool operator==(const Saves &o) const {
      return count == o.count && newest == o.newest && folder == o.folder && readable == o.readable &&
             onDisk == o.onDisk && outside == o.outside;
    }
  };
  // Where to look for them.
  struct Game {
    std::string id;     // its settings key
    std::string folder; // the game as the engine runs it
    int engine = 0;     // Entry::version
  };
  // HardRPG's own files: its data without the games, and the app.
  struct Own {
    bool known = false, readable = true;
    int64_t data = 0, app = 0;
  };
  struct Results {
    std::map<std::string, Size> paths;  // by folder or file
    std::map<std::string, Saves> saves; // by game id
    std::map<std::string, CardSpace> space; // by storage root
    Own own;
  };
  // root: HardRPG's data folder; the counts are kept in its cache folder.
  explicit GameSizes(const std::string &root);
  ~GameSizes();
  GameSizes(const GameSizes &) = delete;
  GameSizes &operator=(const GameSizes &) = delete;
  // The game folders and files to know the size of, in order, the games to
  // find saves for, and the storage roots ("ux0:/") to ask for free space.
  // Replaces the last list. recount: count them all, changed or not.
  void want(const std::vector<std::string> &paths, const std::vector<Game> &games,
            const std::vector<std::string> &storage, bool recount = false);
  // HardRPG's own files too, once everything else is counted. app: the app's
  // folder, or empty. except: games kept inside the data folder.
  void wantOwn(const std::string &app, const std::vector<std::string> &except);
  // This one next (the game whose details are open).
  void first(const std::string &path, const std::string &id);
  // Whether the thread may read the card now.
  void allow(bool);
  // What was found since the last call is put in the results. True when it
  // changed them.
  bool poll(Results &);
  // Things still to check, and whether any is left.
  int left() const;
  bool busy() const { return left() > 0; }
  // Folders walked in full since the start (for tests).
  int walks() const;

  // folder: the file's folder. It tells what a file without a known ending is
  // (some MV games hide their pictures and music that way).
  static FileKind kindOf(const std::string &name, bool inSaveFolder, const std::string &folder = {});
  // The bytes a file of this size takes on a card with this cluster size.
  static int64_t onCard(int64_t size, int64_t cluster) {
    return cluster > 1 ? (size + cluster - 1) / cluster * cluster : size;
  }

private:
  struct State;
  std::shared_ptr<State> state;
#ifndef __vita__
  struct Thread;
  std::unique_ptr<Thread> thread;
#endif
};
// "812 MB", "1.4 GB".
std::string sizeText(int64_t bytes);
// "38,412".
std::string countText(int64_t n);
} // namespace hardrpg
