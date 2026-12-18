// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/watchdog.h"
#include "core/history/history.h"

#include <Arduino.h>
#include <FS.h>

#include <new>

#include "core/bus.h"
#include "core/history/hist_export.h"
#include "core/history/hist_rec.h"
#include "core/log.h"
#include "core/recon/ble_scanner.h"
#include "core/recon/demo.h"
#include "core/recon/devices.h"
#include "core/recon/monitor.h"
#include "core/wallclock.h"
#include "hal/board.h"
#include "hal/storage.h"

namespace history {
namespace {

constexpr const char* kDir = "/d/h";
constexpr size_t kMaxSessions = 32;  // oldest deleted beyond this, too
constexpr size_t kPage = 16;
// One session may use at most 3/4 of the history space, so the sessions
// before it aren't all pushed out by one long day.
constexpr uint16_t kMaxRecordsHere =
    (board::kHistoryBytes * 3 / 4) / sizeof(hist::Rec) < hist::kMaxRecords
        ? static_cast<uint16_t>((board::kHistoryBytes * 3 / 4) / sizeof(hist::Rec))
        : hist::kMaxRecords;

bool on = false;
uint32_t sessionId = 1;
uint8_t gen = 1;
bool fileMade = false;      // the current session's file exists
uint16_t records = 0;       // records in the current session file
bool headerHasClock = false;
uint32_t savedFrom = 0;     // millis() when the last save started
uint32_t lastSaveMs = 0;    // 0 = not saved yet this session
uint32_t nextSaveMs = kSaveEveryMs;
uint32_t saves = 0;
bool full = false;          // session or flash full: new things aren't saved

void pathOf(uint32_t id, char* out, size_t n) {
  snprintf(out, n, "%s/%05lu.dph", kDir, static_cast<unsigned long>(id));
}

// "/d/h/00012.dph" or "00012.dph" -> 12; 0 if it isn't one of ours.
uint32_t idOf(const char* name) {
  const char* slash = strrchr(name, '/');
  const char* base = slash ? slash + 1 : name;
  const size_t n = strlen(base);
  if (n < 5 || strcmp(base + n - 4, ".dph") != 0) return 0;
  return static_cast<uint32_t>(strtoul(base, nullptr, 10));
}

// Lists our session files: ids (any order) and total bytes.
size_t listSessions(uint32_t* ids, size_t max, size_t& bytes) {
  bytes = 0;
  size_t n = 0;
  File dir = storage::dataFs().open(kDir);
  if (!dir || !dir.isDirectory()) return 0;
  for (File f = dir.openNextFile(); f; f = dir.openNextFile()) {
    watchdog::feed();  // flash work can be slow; see core/watchdog.h
    const uint32_t id = idOf(f.name());
    if (id && !f.isDirectory()) {
      bytes += f.size();
      if (n < max) ids[n++] = id;
    }
    f.close();
  }
  return n;
}

void sortNewestFirst(uint32_t* ids, size_t n) {
  for (size_t i = 1; i < n; ++i) {  // insertion sort: n <= ~33
    const uint32_t v = ids[i];
    size_t j = i;
    while (j > 0 && ids[j - 1] < v) { ids[j] = ids[j - 1]; --j; }
    ids[j] = v;
  }
}

// Deletes the oldest sessions (never the current one) until the history fits
// its space and session count.
void trim() {
  for (int guard = 0; guard < 40; ++guard) {
    uint32_t ids[kMaxSessions + 8];
    size_t bytes = 0;
    const size_t n = listSessions(ids, sizeof(ids) / sizeof(ids[0]), bytes);
    if (bytes <= board::kHistoryBytes && n <= kMaxSessions) return;
    uint32_t oldest = 0;
    for (size_t i = 0; i < n; ++i)
      if (ids[i] != sessionId && (!oldest || ids[i] < oldest)) oldest = ids[i];
    if (!oldest) return;  // only the current session is left
    char path[24];
    pathOf(oldest, path, sizeof(path));
    storage::dataFs().remove(path);
    watchdog::feed();
    LOGI("hist", "history space full: deleted the oldest session (%lu)", static_cast<unsigned long>(oldest));
  }
}

void fillHeader(hist::Header& h) {
  hist::initHeader(h);
  h.epochMsAtBoot = wallclock::epochMsAtBoot();
  h.tzMin = wallclock::tzMinutes();
}

bool makeFile() {
  if (!storage::canWrite(4096)) return false;
  char path[24];
  pathOf(sessionId, path, sizeof(path));
  File f = storage::dataFs().open(path, FILE_WRITE);
  if (!f) return false;
  hist::Header h;
  fillHeader(h);
  const bool ok = f.write(reinterpret_cast<const uint8_t*>(&h), sizeof(h)) == sizeof(h);
  f.close();
  if (!ok) return false;
  fileMade = true;
  records = 0;
  headerHasClock = h.epochMsAtBoot != 0;
  return true;
}

void collectAll(const std::function<void(hist::Rec&, uint16_t&)>& fn) {
  devices::histCollect(fn);
  ble::histCollect(fn);
  monitor::histCollect(fn);
}

void save() {
  const uint32_t now = millis();
  nextSaveMs = now + kSaveEveryMs;
  if (!on || demo::enabled()) return;

  // Anything to save? (Avoids an empty file per power-up.)
  bool any = false;
  collectAll([&](hist::Rec& r, uint16_t& slot) {
    if (hist::slotIndex(slot, gen) < 0 || static_cast<int32_t>(r.last - savedFrom) >= 0) any = true;
  });
  if (!any && (!fileMade || headerHasClock || !wallclock::synced())) return;

  if (!fileMade && !makeFile()) {
    if (!full) LOGW("hist", "not enough free space to start a history file");
    full = true;
    return;
  }
  trim();

  char path[24];
  pathOf(sessionId, path, sizeof(path));
  File f = storage::dataFs().open(path, "r+");
  if (!f) {
    LOGW("hist", "couldn't open %s; starting a new session file", path);
    fileMade = false;
    gen = hist::nextGen(gen);
    ++sessionId;
    return;
  }

  if (!headerHasClock && wallclock::synced()) {
    hist::Header h;
    fillHeader(h);
    f.seek(0, SeekSet);
    f.write(reinterpret_cast<const uint8_t*>(&h), sizeof(h));
    headerHasClock = true;
  }

  // Free space is measured once: LittleFS works it out by walking the whole
  // file system, which took ~80 ms a time (measured: 27 records, 2.5 s).
  const size_t freeNow = storage::freeBytes();
  size_t room = freeNow > board::kFsReserveBytes ? freeNow - board::kFsReserveBytes : 0;
  uint16_t written = 0, added = 0;
  bool hitLimit = false;
  collectAll([&](hist::Rec& r, uint16_t& slot) {
    int idx = hist::slotIndex(slot, gen);
    if (idx < 0) {
      if (records >= kMaxRecordsHere || room < sizeof(r)) {
        hitLimit = true;
        return;
      }
      room -= sizeof(r);
      idx = records++;
      slot = hist::makeSlot(gen, static_cast<uint16_t>(idx));
      ++added;
    } else if (static_cast<int32_t>(r.last - savedFrom) < 0) {
      return;  // nothing new since the last save
    }
    watchdog::feed();  // hundreds of records on a busy day
    f.seek(sizeof(hist::Header) + static_cast<size_t>(idx) * sizeof(r), SeekSet);
    if (f.write(reinterpret_cast<const uint8_t*>(&r), sizeof(r)) == sizeof(r)) ++written;
  });
  f.close();

  if (hitLimit && !full) LOGW("hist", "history full: new things aren't saved until you clear it or restart");
  full = hitLimit;
  savedFrom = now;
  lastSaveMs = millis();
  ++saves;
  LOGI("hist", "saved %u records (%u new) in %lu ms", written, added,
       static_cast<unsigned long>(lastSaveMs - now));
}

void fillRecord(JsonObject o, const hist::Rec& r, int64_t bootMs) {
  static const char* const kKinds[] = {"", "ap", "client", "ble", "alert"};
  o["kind"] = r.kind <= 4 ? kKinds[r.kind] : "";
  char mac[18];
  snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X", r.mac[0], r.mac[1], r.mac[2], r.mac[3], r.mac[4], r.mac[5]);
  o["mac"] = mac;
  o["first_ms"] = r.first;
  o["last_ms"] = r.last;
  if (bootMs) {
    o["first"] = static_cast<uint32_t>((bootMs + r.first) / 1000);
    o["last"] = static_cast<uint32_t>((bootMs + r.last) / 1000);
  }
  o["rssi"] = r.rssi;
  o["ch"] = r.channel;
  o["flags"] = r.flags;
  o["sec"] = r.sec;
  o["count"] = r.count;
  char name[hist::kNameLen];
  memcpy(name, r.name, sizeof(name));
  name[sizeof(name) - 1] = 0;
  o["name"] = name;  // copied: ArduinoJson keeps a copy of a char array
  if (r.kind == hist::kAlert) o["alert"] = monitor::kindNameOf(r.extra);
  if (r.kind == hist::kClient && (r.flags & hist::kFlagLinked)) {
    snprintf(mac, sizeof(mac), "%02X:%02X:%02X:%02X:%02X:%02X", r.link[0], r.link[1], r.link[2], r.link[3], r.link[4], r.link[5]);
    o["ap"] = mac;
  }
}

void registerCommands() {
  bus::registerCommand("hist.status", "Session history: on, records, next save",
                       [](JsonVariantConst, JsonObject out) -> const char* {
                         uint32_t ids[kMaxSessions + 8];
                         size_t bytes = 0;
                         const size_t n = on ? listSessions(ids, sizeof(ids) / sizeof(ids[0]), bytes) : 0;
                         out["on"] = on;
                         out["demo"] = demo::enabled();
                         out["session"] = sessionId;
                         out["records"] = records;
                         out["sessions"] = n;
                         out["kb"] = (bytes + 1023) / 1024;
                         out["cap_kb"] = board::kHistoryBytes / 1024;
                         const int32_t left = static_cast<int32_t>(nextSaveMs - millis());
                         out["next_save_s"] = left > 0 ? left / 1000 : 0;
                         out["saves"] = saves;
                         out["last_save_ms"] = lastSaveMs;
                         out["full"] = full;
                         return nullptr;
                       });

  bus::registerCommand(
      "hist.sessions", "Saved sessions, newest first {from}",
      [](JsonVariantConst params, JsonObject out) -> const char* {
        if (!on) return "history is off (no file system)";
        uint32_t ids[kMaxSessions + 8];
        size_t bytes = 0;
        const size_t n = listSessions(ids, sizeof(ids) / sizeof(ids[0]), bytes);
        sortNewestFirst(ids, n);
        const size_t from = params["from"] | 0;
        JsonArray arr = out["sessions"].to<JsonArray>();
        size_t i = from;
        for (; i < n && i < from + kPage; ++i) {
          char path[24];
          pathOf(ids[i], path, sizeof(path));
          File f = storage::dataFs().open(path, FILE_READ);
          if (!f) continue;
          hist::Header h;
          const bool ok = f.read(reinterpret_cast<uint8_t*>(&h), sizeof(h)) == sizeof(h) && hist::headerOk(h);
          const size_t size = f.size();
          f.close();
          JsonObject s = arr.add<JsonObject>();
          s["id"] = ids[i];
          s["ok"] = ok;
          s["start"] = ok && h.epochMsAtBoot ? static_cast<uint32_t>(h.epochMsAtBoot / 1000) : 0;
          s["tz_min"] = ok ? h.tzMin : 0;
          s["records"] = size > sizeof(h) ? (size - sizeof(h)) / sizeof(hist::Rec) : 0;
          s["kb"] = (size + 1023) / 1024;
          s["current"] = ids[i] == sessionId;
        }
        out["next"] = i < n ? static_cast<int>(i) : -1;
        return nullptr;
      });

  bus::registerCommand(
      "hist.read", "Records of one session {session, from}",
      [](JsonVariantConst params, JsonObject out) -> const char* {
        if (!on) return "history is off (no file system)";
        const uint32_t id = params["session"] | sessionId;
        char path[24];
        pathOf(id, path, sizeof(path));
        File f = storage::dataFs().open(path, FILE_READ);
        if (!f) return "no such session";
        hist::Header h;
        if (f.read(reinterpret_cast<uint8_t*>(&h), sizeof(h)) != sizeof(h) || !hist::headerOk(h)) {
          f.close();
          return "not a history file";
        }
        const size_t total = (f.size() - sizeof(h)) / sizeof(hist::Rec);
        const size_t from = params["from"] | 0;
        out["session"] = id;
        out["total"] = total;
        JsonArray arr = out["records"].to<JsonArray>();
        size_t i = from;
        if (i < total) f.seek(sizeof(h) + i * sizeof(hist::Rec), SeekSet);
        for (; i < total && i < from + kPage; ++i) {
          hist::Rec r;
          if (f.read(reinterpret_cast<uint8_t*>(&r), sizeof(r)) != sizeof(r)) break;
          fillRecord(arr.add<JsonObject>(), r, h.epochMsAtBoot);
        }
        f.close();
        out["next"] = i < total ? static_cast<int>(i) : -1;
        return nullptr;
      });

  // Runs a whole export like a download would and returns its size plus the
  // first ~1.2 KB (or the 1.2 KB from `skip`), so exports can be checked over serial (tools/blackbox.py)
  // without a phone.
  bus::registerCommand(
      "hist.peek", "Test an export {format: json|csv, kinds, since, new, session, skip}",
      [](JsonVariantConst params, JsonObject out) -> const char* {
        if (!on) return "history is off (no file system)";
        const bool csv = strcmp(params["format"] | "json", "csv") == 0;
        hist::Filter f;
        f.kinds = params["kinds"].is<const char*>() ? hist::parseKinds(params["kinds"])
                                                    : (csv ? (hist::kWantAp | hist::kWantBle) : hist::kWantAll);
        if (csv) f.kinds &= hist::kWantAp | hist::kWantBle;
        f.lastAfter = params["since"] | 0UL;
        f.firstAfter = params["new"] | 0UL;
        f.session = params["session"] | 0UL;
        auto* exp = new (std::nothrow) hist::Exporter(csv ? hist::Format::Wigle : hist::Format::Json, f,
                                                      wallclock::epochAt(millis()));
        if (!exp) return "low on memory";
        char head[1201];
        const size_t skip = params["skip"] | 0;
        size_t total = 0, kept = 0;
        uint8_t buf[256];
        const uint32_t t0 = millis();
        for (size_t n; (n = exp->fill(buf, sizeof(buf))) > 0;) {
          watchdog::feed();  // a whole export, in one go
          // Keep bytes [skip, skip + 1200) of the whole export.
          for (size_t i = 0; i < n && kept < sizeof(head) - 1; ++i)
            if (total + i >= skip) head[kept++] = static_cast<char>(buf[i]);
          total += n;
        }
        head[kept] = 0;
        delete exp;
        out["bytes"] = total;
        out["ms"] = millis() - t0;
        out["head"] = head;
        return nullptr;
      });

  bus::registerCommand("hist.save", "Save session history now",
                       [](JsonVariantConst, JsonObject out) -> const char* {
                         if (!on) return "history is off (no file system)";
                         if (demo::enabled()) return "demo mode: nothing is saved";
                         save();
                         out["records"] = records;
                         out["full"] = full;
                         return nullptr;
                       });

  bus::registerCommand(
      "hist.clear", "Delete all saved history",
      [](JsonVariantConst, JsonObject out) -> const char* {
        if (!on) return "history is off (no file system)";
        uint32_t ids[kMaxSessions + 8];
        size_t bytes = 0;
        const size_t n = listSessions(ids, sizeof(ids) / sizeof(ids[0]), bytes);
        size_t gone = 0;
        for (size_t i = 0; i < n; ++i) {
          char path[24];
          pathOf(ids[i], path, sizeof(path));
          if (storage::dataFs().remove(path)) ++gone;
          watchdog::feed();
        }
        // A fresh session: every slot in the tables now reads "not written".
        gen = hist::nextGen(gen);
        ++sessionId;
        fileMade = false;
        records = 0;
        full = false;
        savedFrom = 0;
        LOGI("hist", "history cleared (%u sessions deleted)", static_cast<unsigned>(gone));
        out["deleted"] = gone;
        return nullptr;
      });
}

}  // namespace

void begin() {
  registerCommands();
  if (!storage::dataReady()) {
    LOGW("hist", "no file system: session history is off");
    return;
  }
  fs::FS& fs = storage::dataFs();
  if (!fs.exists(kDir) && !fs.mkdir(kDir)) {
    LOGW("hist", "couldn't create %s: session history is off", kDir);
    return;
  }
  uint32_t ids[kMaxSessions + 8];
  size_t bytes = 0;
  const size_t n = listSessions(ids, sizeof(ids) / sizeof(ids[0]), bytes);
  uint32_t newest = 0;
  for (size_t i = 0; i < n; ++i) if (ids[i] > newest) newest = ids[i];
  // Also look past the listed ones (only the first kMaxSessions+8 fit).
  sessionId = newest + 1;
  if (sessionId > 99999) sessionId = 1;  // five digits in the name
  on = true;
  LOGI("hist", "session %lu; %u saved sessions, %u KB", static_cast<unsigned long>(sessionId),
       static_cast<unsigned>(n), static_cast<unsigned>((bytes + 1023) / 1024));
}

void update() {
  if (static_cast<int32_t>(millis() - nextSaveMs) >= 0) save();
}

void saveNow() { save(); }

bool enabled() { return on; }

size_t sessionIds(uint32_t* ids, size_t max) {
  if (!on) return 0;
  size_t bytes = 0;
  const size_t n = listSessions(ids, max, bytes);
  sortNewestFirst(ids, n);
  for (size_t i = 0; i < n / 2; ++i) {  // -> oldest first
    const uint32_t t = ids[i];
    ids[i] = ids[n - 1 - i];
    ids[n - 1 - i] = t;
  }
  return n;
}

void sessionPath(uint32_t id, char* out, size_t n) { pathOf(id, out, n); }

}  // namespace history
