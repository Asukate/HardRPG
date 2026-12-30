// How much room games take: each game's size, sorting by it, and Settings'
// Storage pages. The counting is in game_sizes.cpp, the drawing in the views.
#include "home_layout.h"
#include "i18n.h"
#include "ui.h"
#include <algorithm>
#include <set>

namespace hardrpg {
std::vector<std::string> UI::sizePaths(const Entry &e) const {
  std::vector<std::string> out{e.node.path()};
  // A ZIP game: the ZIP and its unpacked copy, when there is one. A ZIP
  // listed as a whole can hold its game in a folder of its own.
  if (e.node.archive) {
    auto id = e.node.identity(model.paths);
    for (auto i = unpacked.lower_bound(id); i != unpacked.end() && i->first.compare(0, id.size(), id) == 0; ++i)
      if (e.node.inner.empty() || i->first == id)
        out.push_back(i->second);
  }
  return out;
}
UI::Counted UI::gameTally(const Entry &e, GameSizes::Tally &sum) const {
  bool readable = true;
  for (auto &p : sizePaths(e)) {
    auto found = counted.paths.find(p);
    if (found == counted.paths.end())
      return Counted::NotYet;
    readable = readable && found->second.readable;
    sum.add(found->second.tally);
  }
  if (auto *saves = gameSaves(e))
    sum.add(saves->outside);
  return readable ? Counted::Yes : Counted::Unreadable;
}
const GameSizes::Saves *UI::gameSaves(const Entry &e) const {
  auto found = counted.saves.find(entryKey(e));
  return found == counted.saves.end() ? nullptr : &found->second;
}
int64_t UI::gameBytes(const Entry &e) const {
  GameSizes::Tally sum;
  auto state = gameTally(e, sum);
  return state == Counted::Yes ? sum.total() : state == Counted::NotYet ? -1 : -2;
}
void UI::startSizes() {
  if (!sizes)
    sizes.reset(new GameSizes(model.paths.root));
  sizesStamp.gen = ~0u;
  if (page == Page::Storage || page == Page::StorageGames)
    countOwn();
}
void UI::stopSizes() { sizes.reset(); }

// Asks for the sizes of the games listed, again when the library changed.
void UI::queueSizes(bool recount) {
  HomeListStamp now;
  now.gen = model.generation;
  now.listSize = model.list.size();
  now.listData = model.list.empty() ? nullptr : model.list.data();
  if (!recount && now == sizesStamp)
    return;
  sizesStamp = now;
  // The whole library, for the Storage page: inside a collection the list
  // holds only that collection's games.
  if (model.stack.size() == 1)
    storageGames = model.list;
  auto zip = [](const Entry &e) { return e.node.archive; };
  unpacked.clear();
  if (std::any_of(model.list.begin(), model.list.end(), zip) || std::any_of(storageGames.begin(), storageGames.end(), zip))
    unpacked = model.unpackedCopies();
  std::vector<std::string> paths;
  std::vector<GameSizes::Game> games;
  std::set<std::string> known, ids;
  auto add = [&](const std::vector<Entry> &list) {
    for (auto &e : list) {
      for (auto &p : sizePaths(e))
        if (known.insert(p).second)
          paths.push_back(p);
      if (e.kind != Kind::Folder && ids.insert(entryKey(e)).second)
        games.push_back({entryKey(e), gameFolderOf(e), e.version});
    }
  };
  add(model.list);
  if (model.stack.size() != 1)
    add(storageGames);
  sizes->want(paths, games, model.paths.storage, recount);
}

bool UI::pollSizes() {
  if (!sizes)
    return false;
  queueSizes(false);
  if (homeActive() && home.details)
    if (auto *e = homeEntry())
      sizes->first(e->node.path(), entryKey(*e));
  const int left = sizes->left();
  const bool none = counted.paths.empty(), onStorage = page == Page::Storage || page == Page::StorageGames;
  std::string keep;
  if (home.sort == Home::Size && !(none && home.target == 0))
    if (auto *current = homeEntry())
      keep = entryKey(*current);
  bool changed = sizes->poll(counted);
  if (changed && home.sort == Home::Size) {
    // The order changes with the sizes; the same game stays focused, but the
    // library still opens on its first game.
    ++homeCacheRev;
    if (!keep.empty())
      focusGame(keep);
  }
  if (changed && onStorage)
    refreshStorage();
  // The last count changes nothing but "Counting...".
  changed = changed || left != sizesLeft;
  sizesLeft = left;
  sizesCounting = left > 0;
  // Drawn again only where sizes show.
  return changed && (onStorage || (homeActive() && (home.list() || home.details || home.sort == Home::Size)) ||
                     (focus == Focus::Settings && page == Page::Home));
}

bool UI::focusGame(const std::string &id) {
  auto list = homeList();
  for (size_t i = 0; i < list.size(); ++i)
    if (entryKey(model.list[list[i]]) == id) {
      if (home.target != int(i)) {
        home.target = int(i);
        home.position = home.target;
        followList();
        followGrid();
      }
      return true;
    }
  return false;
}

// Adds everything up for the dashboard, and lists every game, largest first
// (those not counted yet last).
void UI::refreshStorage() {
  std::string keep = setting < int(storageRows.size()) ? storageRows[setting].id : "";
  bool same = page == Page::StorageGames && !storageRows.empty();
  storageRows.clear();
  storageCards.clear();
  storageTotal = 0;
  storageSums = {};
  auto &sums = storageSums;
  for (auto &e : storageGames)
    storageRows.push_back({e, entryKey(e), gameBytes(e)});
  std::stable_sort(storageRows.begin(), storageRows.end(),
                   [](const StorageRow &a, const StorageRow &b) { return a.bytes > b.bytes; });
  // A path counts once in the totals: two games can share a ZIP, and a game
  // can sit inside a collection's folder that is listed too.
  std::set<std::string> paths, done;
  for (auto &r : storageRows)
    for (auto &p : sizePaths(r.entry))
      paths.insert(p);
  auto nested = [&](const std::string &p) {
    for (auto cut = p.rfind('/'); cut != std::string::npos && cut > 0; cut = p.rfind('/', cut - 1))
      if (paths.count(p.substr(0, cut)))
        return true;
    return false;
  };
  auto cardOf = [&](const std::string &p) {
    std::string card;
    for (auto &s : model.paths.storage)
      if (s.size() > card.size() && p.compare(0, s.size(), s) == 0)
        card = s;
    return card;
  };
  const auto home = cardOf(model.paths.root);
  std::map<std::string, int64_t> used;
  std::map<int, int64_t> engines;
  int64_t keptByUs = 0;
  for (auto &r : storageRows) {
    const bool collection = r.entry.kind == Kind::Folder;
    ++(collection ? sums.collections : sums.games);
    sums.notCounted += r.bytes == -1;
    sums.unreadable += r.bytes == -2;
    auto add = [&](const std::string &card, const GameSizes::Tally &t) {
      sums.all.add(t);
      used[card] += t.total();
      storageTotal += t.total();
      engines[collection ? -1 : r.entry.version] += t.total();
    };
    for (auto &p : sizePaths(r.entry)) {
      used[cardOf(p)];
      auto size = counted.paths.find(p);
      if (size != counted.paths.end() && done.insert(p).second && !nested(p))
        add(cardOf(p), size->second.tally);
    }
    if (collection || !done.insert("saves " + r.id).second)
      continue;
    if (auto *saves = gameSaves(r.entry)) {
      sums.saves += saves->count;
      sums.savesMissing += !saves->readable || saves->onDisk;
      add(home, saves->outside);
      keptByUs += saves->outside.total();
    } else
      ++sums.savesMissing;
  }
  for (auto &e : engines)
    if (e.second > 0)
      sums.engines.push_back(e);
  std::stable_sort(sums.engines.begin(), sums.engines.end(),
                   [](const std::pair<int, int64_t> &a, const std::pair<int, int64_t> &b) { return a.second > b.second; });
  // The saves HardRPG keeps for games are the games', not its own.
  sums.own = std::max<int64_t>(0, counted.own.data - keptByUs) + counted.own.app;
  // The cards with games or HardRPG on them; one that is not there has
  // neither, and one with neither has nothing to tell.
  for (auto &s : model.paths.storage) {
    const bool ours = s == home;
    auto space = counted.space.find(s);
    CardSpace room = space == counted.space.end() ? CardSpace{} : space->second;
    if (used.count(s) || (ours && room.total > 0))
      storageCards.push_back({s, used[s], room, ours});
  }
  if (page != Page::StorageGames)
    return;
  if (same)
    for (size_t i = 0; i < storageRows.size(); ++i)
      if (storageRows[i].id == keep && int(i) != setting) {
        // Counts still coming in move rows: the focus follows its game, and
        // stays at the top when it was there.
        if (setting != 0)
          setting = int(i);
        break;
      }
  setting = std::max(0, std::min(setting, int(storageRows.size()) - 1));
  using homeLayout::storageRowsShown;
  settingFirst = std::max(0, std::min(settingFirst, std::max(0, int(storageRows.size()) - storageRowsShown)));
  if (setting < settingFirst)
    settingFirst = setting;
  if (setting >= settingFirst + storageRowsShown)
    settingFirst = setting - storageRowsShown + 1;
}
void UI::countOwn() {
  std::vector<std::string> except;
  for (auto &e : storageGames)
    for (auto &p : sizePaths(e))
      except.push_back(p);
  sizes->wantOwn(appFolder, except);
}
void UI::openStorage() {
  setting = settingFirst = 0;
  message.clear();
  page = Page::Storage;
  focus = Focus::Settings;
  if (sizes) {
    sizesStamp.gen = ~0u; // free space is read again too
    queueSizes(false);
    countOwn();
    sizesLeft = sizes->left();
    sizesCounting = sizesLeft > 0;
  }
  refreshStorage();
}
void UI::openStorageGames() {
  setting = settingFirst = 0;
  message.clear();
  page = Page::StorageGames;
  refreshStorage();
}
void UI::storageAction(Button b) {
  if (b == Button::Triangle) {
    if (sizes) {
      queueSizes(true);
      countOwn();
      sizesLeft = sizes->left();
      sizesCounting = sizesLeft > 0;
      message = tr("Counting every game again...");
    }
    return;
  }
  if (b != Button::Cross || storageRows.empty())
    return;
  if (page == Page::Storage) {
    openStorageGames();
    return;
  }
  if (setting >= int(storageRows.size()))
    return;
  // Show the game in the library, whatever the library was showing.
  auto row = storageRows[setting];
  while (model.stack.size() > 1 && model.back()) {
  }
  query.clear();
  engineFilter = 0;
  home.favouritesOnly = home.unplayedOnly = false;
  home.hiddenEngines = 0;
  ++homeCacheRev;
  page = Page::Home;
  focus = Focus::Home;
  home.panel = Home::NoPanel;
  home.zone = Home::Shelf;
  home.achievementFocus = false;
  home.shotFocus = home.viewing = -1;
  message.clear();
  home.details = focusGame(row.id) && !home.list() && row.entry.kind != Kind::Folder;
  home.files = home.details; // it was picked for its size
}
} // namespace hardrpg
