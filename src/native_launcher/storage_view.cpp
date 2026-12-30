// The drawing of the storage numbers: the Files tab in a game's details, and
// Settings' storage dashboard. What they add up is in storage.cpp.
#include "home_layout.h"
#include "i18n.h"
#include "save_backups.h"
#include "view.h"
#include <algorithm>

namespace hardrpg {
using namespace homeLayout;
namespace {
using Color = std::array<int, 3>;
const Color white{255, 255, 255}, muted{169, 169, 173}, faint{111, 111, 117}, ruby{224, 35, 63}, soft{208, 208, 212};
// Told apart by any eye on the launcher's dark background, in this order;
// each kind keeps its colour everywhere.
const Color blue{57, 135, 229}, amber{201, 133, 0}, green{25, 158, 112}, violet{144, 133, 233}, pale{205, 205, 212},
    grey{122, 122, 128}, unused{46, 46, 50}, uncounted{74, 74, 80};
struct Kind {
  const char *name;
  Color color;
} const kinds[GameSizes::KindCount] = {{"Pictures", ruby},          {"Music and sounds", blue}, {"Videos", amber},
                                       {"Data and scripts", green}, {"Packed files", pale},     {"Saves", violet},
                                       {"Other files", grey}};
const char *engineShort(int version) {
  static const char *names[] = {"Unknown engine", "XP", "VX", "VX Ace", "2000 / 2003", "MV", "MZ", "Dante 98"};
  return version < 0 ? "Collections" : version <= formatLast ? names[version] : names[0];
}
std::string tallyKey(const GameSizes::Tally &t) {
  std::string key;
  for (auto b : t.bytes)
    key += sizeText(b) + ",";
  return key + std::to_string(t.files) + "," + std::to_string(t.folders) + (t.partial ? "p" : "") + (t.packed ? "k" : "");
}
// "38%", and "<1%" for what is there but small.
std::string shareText(int64_t part, int64_t whole) {
  const double p = whole > 0 ? 100.0 * double(part) / double(whole) : 0;
  return p > 0 && p < 1 ? "<1%" : std::to_string(int(p + 0.5)) + "%";
}
std::string plural(int64_t n, const char *one, const char *many) { return n == 1 ? tr(one) : trf(many, {countText(n)}); }
} // namespace

// Parts of a whole, 2 px apart. A part too thin to see is widened a little:
// the numbers beside the bar are exact.
void View::shareBar(int x, int y, int w, int h, const std::vector<std::pair<int64_t, Color>> &parts) {
  double sum = 0, wide = 0;
  int shown = 0, thin = 0;
  for (auto &p : parts)
    if (p.first > 0) {
      sum += double(p.first);
      ++shown;
    }
  if (!shown) {
    rect(x, y, w, h, white, 22, 3);
    return;
  }
  const int room = w - 2 * (shown - 1), least = 5;
  auto small = [&](int64_t v) { return double(v) / sum * room < least; };
  for (auto &p : parts)
    if (p.first > 0) {
      if (small(p.first))
        ++thin;
      else
        wide += double(p.first);
    }
  double at = x;
  int left = shown;
  for (auto &p : parts) {
    if (p.first <= 0)
      continue;
    const double part = small(p.first) ? least : double(p.first) / wide * (room - thin * least);
    const int from = int(at + 0.5), to = --left ? int(at + part + 0.5) : x + w;
    rect(from, y, std::max(1, to - from), h, p.second, 255, to - from < 8 ? 1 : 3);
    at += part + 2;
  }
}

// A path over as many lines as it needs, cut after a slash or a space when
// one is near the end of the line.
std::vector<std::string> View::wrapPath(const std::string &path, int size, int maxWidth) {
  std::vector<std::string> lines;
  std::string line;
  size_t cut = 0; // where the line can be cut nicely
  int lineW = 0;
  for (size_t i = 0; i < path.size();) {
    const unsigned char b = path[i];
    const size_t n = std::min(path.size() - i, size_t(b < 0x80 ? 1 : b >= 0xf0 ? 4 : b >= 0xe0 ? 3 : 2));
    const auto ch = path.substr(i, n);
    i += n;
    const int w = measure(ch, size);
    if (lineW + w > maxWidth && !line.empty()) {
      if (cut < line.size() * 2 / 3)
        cut = line.size();
      lines.push_back(line.substr(0, cut));
      line.erase(0, cut);
      lineW = measure(line, size);
      cut = 0;
    }
    line += ch;
    lineW += w;
    if (ch == "/" || ch == " ")
      cut = line.size();
  }
  if (!line.empty())
    lines.push_back(line);
  return lines;
}

// What the Files tab shows, for its layer's key.
std::string View::gameFilesKey(const UI &u, const Entry &e) const {
  GameSizes::Tally t;
  auto state = u.gameTally(e, t);
  std::string key = std::to_string(int(state)) + tallyKey(t);
  if (auto *s = u.gameSaves(e))
    key += "|" + std::to_string(s->count) + "|" + backupTime(s->newest) + "|" + s->folder + "|" + std::to_string(s->readable) +
           std::to_string(s->onDisk);
  return key;
}
void View::gameFiles(const UI &u, const Entry &e, int y, int w, int bottom) {
  GameSizes::Tally t;
  const auto state = u.gameTally(e, t);
  const bool known = state == UI::Counted::Yes;
  const auto total = known ? sizeText(t.total()) : std::string();
  std::string about;
  if (known) {
    about = plural(t.files, "1 file", "{} files");
    if (t.folders > 0)
      about = t.folders == 1 ? trf("{} in 1 folder", {about}) : trf("{} in {} folders", {about, countText(t.folders)});
    if (t.partial)
      about += std::string("  \xc2\xb7  ") + tr("some folders could not be read");
    label(0, y, total, 27, white, 255, true);
    // Whether the game packer made it, at the right end. Only for the
    // engines it can pack.
    int tagW = 0;
    if ((e.version >= 1 && e.version <= 3) || e.version == formatMV || e.version == formatMZ) {
      const auto tag = tr(t.packed ? "Packed" : "Not packed");
      tagW = measure(tag, 13, true) + 20;
      rect(w - tagW, y + 7, tagW, 22, t.packed ? green : white, t.packed ? 255 : 26, 11);
      label(w - tagW / 2, y + 10, tag, 13, t.packed ? white : soft, 255, true, 0);
      tagW += 12;
    }
    label(measure(total, 27, true) + 14, y + 11, about, 14, muted, 255, false, -1, w - measure(total, 27, true) - 14 - tagW);
  } else
    label(0, y + 5, tr(state == UI::Counted::NotYet ? "Counting this game's files..." : "This game's files could not be read."), 20,
          soft, 255, false, -1, w);
  y += 40;
  std::vector<std::pair<int64_t, Color>> parts;
  int shown = 0;
  for (int k = 0; k < GameSizes::KindCount; ++k) {
    parts.push_back({known ? t.bytes[k] : 0, kinds[k].color});
    shown += parts.back().first > 0;
  }
  shareBar(0, y, w, 22, parts);
  y += 34;
  // The legend: each kind the game has, with its size.
  const int columns = shown > 6 ? 4 : 3, step = (w + 12) / columns;
  int at = 0;
  for (int k = 0; k < GameSizes::KindCount; ++k) {
    if (parts[k].first <= 0)
      continue;
    const int x = at % columns * step, ly = y + at / columns * 38;
    rect(x, ly + 3, 10, 10, kinds[k].color, 255, 3);
    label(x + 17, ly, tr(kinds[k].name), 13, muted, 255, false, -1, step - 24);
    const auto size = sizeText(parts[k].first);
    label(x + 17, ly + 16, size, 14, white);
    label(x + 17 + measure(size, 14) + 7, ly + 17, shareText(parts[k].first, t.total()), 13, muted);
    ++at;
  }
  y += 80;
  // The saves: how many, their size, when the last one was written.
  const auto *s = u.gameSaves(e);
  std::string head, rest;
  if (!s)
    head = tr("Looking for saves...");
  else if (!s->readable)
    head = tr("The saves could not be read.");
  else if (s->onDisk)
    head = tr("Saved on the game's own disk");
  else if (!s->count)
    head = tr("No saves found");
  else {
    head = plural(s->count, "1 save", "{} saves");
    if (known)
      rest = sizeText(t.bytes[GameSizes::SaveFiles]) + "  \xc2\xb7  ";
    rest += trf("newest: {}", {backupTime(s->newest)});
  }
  rect(0, y, w, 1, white, 24);
  label(0, y + 7, head, 19, white, 255, true, -1, w);
  if (!rest.empty())
    label(measure(head, 19, true) + 14, y + 13, rest, 14, muted, 255, false, -1, w - measure(head, 19, true) - 14);
  y += 36;
  rect(0, y, w, 1, white, 24);
  y += 6;
  // Where both are, in full.
  struct Place {
    std::string name, path;
  } places[2] = {{tr(e.node.archive ? "Game ZIP" : "Game folder"), e.node.path()}, {tr("Saves"), ""}};
  if (s && (s->count || s->onDisk))
    places[1].path = s->folder;
  else if (s && !s->folder.empty()) {
    places[1].name = tr("Saves will go to");
    places[1].path = s->folder;
  } else if (s)
    places[1].path = tr("Shown after the first save");
  int size = 14, lineH = 17, used;
  std::vector<std::string> lines[2];
  for (;; size -= 1, lineH -= 1) {
    used = 0;
    for (int i = 0; i < 2; ++i) {
      lines[i] = wrapPath(places[i].path, size, w);
      used += places[i].path.empty() ? 0 : 15 + int(lines[i].size()) * lineH;
    }
    if (y + used <= bottom || size <= 11)
      break;
  }
  const int gap = std::max(0, std::min(8, bottom - y - used));
  for (int i = 0; i < 2; ++i) {
    if (places[i].path.empty())
      continue;
    label(0, y, places[i].name, 12, faint);
    y += 15;
    for (auto &line : lines[i]) {
      label(0, y, line, size, soft);
      y += lineH;
    }
    y += gap;
  }
}

// What the dashboard says beside its title while numbers are missing.
std::string View::storageStatus(const UI &u) const {
  if (u.sizesCounting)
    return trf("Counting... {} to go", {std::to_string(u.sizesLeft)});
  if (u.storageSums.unreadable)
    return plural(u.storageSums.unreadable, "1 game could not be read", "{} games could not be read");
  return {};
}
void View::storageDashboard(const UI &u) {
  const auto &sums = u.storageSums;
  const auto &cards = u.storageCards;
  const auto &own = u.counted.own;
  const int w = wideSheetW, top = wideSheetTitleY, bottom = storagePanelsBottom - top;
  std::string key = std::string("dashboard|") + languageCode(language()) + "|" + std::to_string(u.sizesCounting) + "|" + tallyKey(sums.all) + "|" +
                    std::to_string(sums.games) + "," + std::to_string(sums.collections) + "," + std::to_string(sums.saves) + "," +
                    std::to_string(sums.notCounted) + "," + std::to_string(sums.savesMissing) + "|" + sizeText(sums.own) +
                    std::to_string(own.known) + std::to_string(own.readable);
  for (auto &c : cards)
    key += "|" + c.root + sizeText(c.games) + sizeText(c.space.free) + sizeText(c.space.total);
  for (auto &e : sums.engines)
    key += "|" + std::to_string(e.first) + sizeText(e.second);
  for (size_t i = 0; i < u.storageRows.size() && i < 8; ++i)
    key += "|" + u.storageRows[i].entry.name + sizeText(u.storageRows[i].bytes);
  if (beginLayer(bodyLayer, key, w, bottom)) {
    // Totals, right to left. Still counting: dimmed, for they grow.
    struct Total {
      std::string value, name;
      bool whole;
    } totals[] = {{countText(sums.saves), tr("saves"), !sums.savesMissing},
                  {countText(sums.all.files), tr("files"), !sums.notCounted},
                  {countText(sums.games), tr("games"), true},
                  {sizeText(u.storageTotal), tr("used by games"), !sums.notCounted}};
    int x = w;
    for (auto &t : totals) {
      auto name = t.whole ? t.name : trf("{} so far", {t.name});
      const int tw = std::max(measure(t.value, 28, true), measure(name, 12));
      x -= tw;
      label(x, 2, t.value, 28, t.whole ? white : muted, 255, true);
      label(x, 35, name, 12, muted);
      x -= 30;
    }
    // A bar for each card.
    int y = storageTop - top;
    const int step = storageCardH(int(cards.size()));
    const bool tight = step < 80;
    for (auto &c : cards) {
      const bool known = c.space.total > 0 && c.space.free >= 0;
      std::string name = c.root.compare(0, 4, "ux0:") == 0   ? tr("Memory card")
                         : c.root.compare(0, 5, "uma0:") == 0 ? tr("USB or SD card")
                         : c.root.compare(0, 5, "imc0:") == 0 ? tr("Internal storage")
                                                              : tr("Storage");
      std::string room = known ? trf("{} free of {}", {sizeText(c.space.free), sizeText(c.space.total)})
                               : tr("Free space could not be read");
      label(0, y, name, tight ? 15 : 17, white, 255, true);
      const int nameW = measure(name, tight ? 15 : 17, true) + 8, roomW = measure(room, 15);
      label(w, y + 1, room, tight ? 14 : 15, soft, 255, false, 1);
      label(nameW, y + (tight ? 3 : 4), c.root.substr(0, c.root.find(':') + 1), 13, faint, 255, false, -1, w - nameW - roomW - 20);
      // Never past the bar's end, whatever the system reports.
      const int64_t used = known ? std::max<int64_t>(0, c.space.total - c.space.free) : c.games;
      const int64_t games = std::min(c.games, used);
      const bool ownShown = c.ours && own.known && own.readable;
      const int64_t mine = ownShown ? std::min(sums.own, used - games) : 0;
      // Until everything is counted, nobody can tell what the rest is.
      const bool whole = !sums.notCounted && !sums.unreadable && (!c.ours || ownShown);
      struct Part {
        std::string name;
        int64_t bytes;
        Color color;
      };
      std::vector<Part> parts;
      if (games > 0 || whole)
        parts.push_back({tr("Games"), games, ruby});
      if (ownShown)
        parts.push_back({tr("HardRPG itself"), mine, blue});
      if (known) {
        parts.push_back({tr(whole ? "Everything else" : u.sizesCounting ? "Not counted yet" : "Not known"), used - games - mine,
                         whole ? grey : uncounted});
        parts.push_back({tr("Free"), c.space.free, unused});
      }
      std::vector<std::pair<int64_t, Color>> bar;
      for (auto &p : parts)
        bar.push_back({p.bytes, p.color});
      shareBar(0, y + (tight ? 21 : 25), w, tight ? 16 : 26, bar);
      int lx = 0;
      const int ly = y + (tight ? 41 : 57);
      for (auto &p : parts) {
        rect(lx, ly + 3, 10, 10, p.color, 255, 3);
        label(lx + 16, ly, p.name, 13, muted);
        lx += 16 + measure(p.name, 13) + 7;
        label(lx, ly, sizeText(p.bytes), 13, white);
        lx += measure(sizeText(p.bytes), 13) + 24;
      }
      if (c.ours && own.known && !own.readable)
        label(lx, ly, tr("HardRPG's own files could not be read"), 13, muted, 255, false, -1, w - lx);
      y += step;
    }
    // Three panels: the biggest games, the engines, the kinds of files.
    y = storagePanelsTop(int(cards.size())) - top;
    const int h = bottom - y;
    const int px[] = {0, 432, 644}, pw[] = {420, 200, 284};
    const char *heads[] = {"Biggest games", "By engine", "What takes the space"};
    if (u.storageRows.empty())
      label(0, y + 8, tr("No games in the library yet."), 16, muted);
    else
      for (int i = 0; i < 3; ++i) {
        rect(px[i], y, pw[i], h, white, 15, 9);
        label(px[i] + 16, y + 8, tr(heads[i]), 16, white, 255, true, -1, pw[i] - 32);
      }
    const int rowsTop = y + 38, roomH = h - 38 - 8;
    auto still = [&](int i) { label(px[i] + 16, rowsTop, tr(u.sizesCounting ? "Counting..." : "Nothing counted"), 13, muted); };
    // The biggest games: one colour, for length says it all.
    const int most = std::max(1, (roomH - 24) / 31 + 1), x0 = px[0] + 16;
    int64_t largest = 0;
    int line = 0;
    for (auto &r : u.storageRows) {
      if (r.bytes < 0 || line == most)
        break;
      largest = std::max(largest, r.bytes);
      const int ry = rowsTop + line++ * 31;
      const int bw = largest > 0 ? std::max(4, int(150.0 * double(r.bytes) / double(largest))) : 4;
      label(x0, ry, r.entry.name, 13, soft, 255, false, -1, 150);
      rect(x0 + 160, ry + 1, bw, 15, ruby, 255, bw < 8 ? 1 : 3);
      label(x0 + 168 + bw, ry, sizeText(r.bytes), 13, white);
    }
    if (!line && !u.storageRows.empty())
      still(0);
    // By engine; those that do not fit are added together.
    auto engines = sums.engines;
    int64_t others = 0;
    while (int(engines.size()) > most) {
      others = 0;
      for (size_t i = size_t(most) - 1; i < engines.size(); ++i)
        others += engines[i].second;
      engines.resize(size_t(most) - 1);
      break;
    }
    line = 0;
    auto engineRow = [&](const std::string &name, int64_t bytes) {
      const int ex = px[1] + 16, ew = pw[1] - 32, ry = rowsTop - 2 + line++ * 31;
      const double most = double(std::max<int64_t>(1, std::max(others, engines.empty() ? 0 : engines[0].second)));
      const auto size = sizeText(bytes);
      label(ex, ry, name, 13, soft, 255, false, -1, ew - measure(size, 13) - 8);
      label(ex + ew, ry, size, 13, white, 255, false, 1);
      rect(ex, ry + 19, ew, 5, white, 16, 2);
      rect(ex, ry + 19, std::max(4, int(ew * double(bytes) / most)), 5, ruby, 255, 2);
    };
    for (auto &e : engines)
      engineRow(tr(engineShort(e.first)), e.second);
    if (others)
      engineRow(tr("Other engines"), others);
    if (!line && !u.storageRows.empty())
      still(1);
    // The kinds of files over all games.
    int64_t top = 0;
    int shown = 0;
    for (auto b : sums.all.bytes) {
      top = std::max(top, b);
      shown += b > 0;
    }
    if (!shown && !u.storageRows.empty())
      still(2);
    const int kindH = std::min(25, roomH / std::max(1, shown));
    line = 0;
    for (int k = 0; k < GameSizes::KindCount; ++k) {
      const int64_t bytes = sums.all.bytes[k];
      if (bytes <= 0)
        continue;
      const int kx = px[2] + 16, ry = rowsTop + line++ * kindH;
      rect(kx, ry + 3, 10, 10, kinds[k].color, 255, 3);
      label(kx + 18, ry, tr(kinds[k].name), 13, soft, 255, false, -1, 124);
      const int bw = std::max(3, int(46.0 * double(bytes) / double(top)));
      rect(kx + 146, ry + 4, bw, 9, kinds[k].color, 255, bw < 8 ? 1 : 3);
      label(kx + pw[2] - 32, ry, sizeText(bytes), 13, white, 255, false, 1);
    }
    endLayer();
  }
  Quad q;
  q.image = &bodyLayer.image;
  q.x = float(wideSheetX), q.y = float(top);
  q.w = float(bodyLayer.image.width), q.h = float(bodyLayer.image.height);
  scene.push_back(q);
}
} // namespace hardrpg
