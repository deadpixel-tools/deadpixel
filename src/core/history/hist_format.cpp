// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/history/hist_format.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

namespace hist {
namespace {

// Appends with snprintf and keeps track; once anything doesn't fit, the
// whole result is 0.
struct Out {
  char* buf;
  size_t cap;
  size_t len = 0;
  bool ok = true;
  Out(char* b, size_t c) : buf(b), cap(c) { if (cap) buf[0] = 0; }
  void add(const char* fmt, ...) __attribute__((format(printf, 2, 3)));
  void raw(const char* s, size_t n) {
    if (!ok || len + n >= cap) { ok = false; return; }
    memcpy(buf + len, s, n);
    len += n;
    buf[len] = 0;
  }
  size_t done() {
    if (!ok) { if (cap) buf[0] = 0; return 0; }
    return len;
  }
};

void Out::add(const char* fmt, ...) {
  if (!ok) return;
  va_list ap;
  va_start(ap, fmt);
  const int n = vsnprintf(buf + len, cap - len, fmt, ap);
  va_end(ap);
  if (n < 0 || static_cast<size_t>(n) >= cap - len) { ok = false; return; }
  len += static_cast<size_t>(n);
}

void macText(const uint8_t* m, char* out) {
  snprintf(out, 18, "%02X:%02X:%02X:%02X:%02X:%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
}

// The record's name as a C string (the field is NUL-ended, but be safe).
void nameOf(const Rec& r, char* out) {
  memcpy(out, r.name, kNameLen);
  out[kNameLen - 1] = 0;
}

const char* kindWord(uint8_t k) {
  switch (k) {
    case kAp: return "ap";
    case kClient: return "client";
    case kBle: return "ble";
    case kAlert: return "alert";
    default: return "";
  }
}

uint8_t wantBit(uint8_t kind) {
  switch (kind) {
    case kAp: return kWantAp;
    case kClient: return kWantClient;
    case kBle: return kWantBle;
    case kAlert: return kWantAlert;
    default: return 0;
  }
}

}  // namespace

uint8_t parseKinds(const char* list) {
  if (!list) return kWantAll;
  uint8_t k = 0;
  const char* p = list;
  while (*p) {
    const char* e = strchr(p, ',');
    const size_t n = e ? static_cast<size_t>(e - p) : strlen(p);
    if (n == 2 && strncmp(p, "ap", 2) == 0) k |= kWantAp;
    else if (n == 6 && strncmp(p, "client", 6) == 0) k |= kWantClient;
    else if (n == 3 && strncmp(p, "ble", 3) == 0) k |= kWantBle;
    else if (n == 5 && strncmp(p, "alert", 5) == 0) k |= kWantAlert;
    p += n;
    if (*p == ',') ++p;
  }
  return k ? k : kWantAll;
}

uint32_t epochOf(uint32_t ms, int64_t bootMs) {
  if (!bootMs) return 0;
  return static_cast<uint32_t>((bootMs + ms) / 1000);
}

bool passes(const Rec& r, int64_t bootMs, const Filter& f) {
  if (!(wantBit(r.kind) & f.kinds)) return false;
  if (!f.timed()) return true;
  if (!bootMs) return false;
  if (f.lastAfter && epochOf(r.last, bootMs) < f.lastAfter) return false;
  if (f.firstAfter && epochOf(r.first, bootMs) < f.firstAfter) return false;
  return true;
}

void utcText(uint32_t epoch, char* out) {
  // Days since 1970 -> civil date (Howard Hinnant's algorithm).
  const uint32_t secs = epoch % 86400;
  int64_t z = epoch / 86400 + 719468;
  const int64_t era = z / 146097;
  const uint32_t doe = static_cast<uint32_t>(z - era * 146097);
  const uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  int64_t y = static_cast<int64_t>(yoe) + era * 400;
  const uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const uint32_t mp = (5 * doy + 2) / 153;
  const uint32_t d = doy - (153 * mp + 2) / 5 + 1;
  const uint32_t m = mp < 10 ? mp + 3 : mp - 9;
  if (m <= 2) ++y;
  snprintf(out, 20, "%04d-%02u-%02u %02u:%02u:%02u", static_cast<int>(y), m, d,
           secs / 3600, (secs / 60) % 60, secs % 60);
}

size_t jsonString(const char* in, char* out, size_t cap) {
  Out o(out, cap);
  o.raw("\"", 1);
  for (const char* p = in; p && *p; ++p) {
    const unsigned char c = static_cast<unsigned char>(*p);
    if (c == '"' || c == '\\') {
      const char esc[2] = {'\\', static_cast<char>(c)};
      o.raw(esc, 2);
    } else if (c < 0x20) {
      o.add("\\u%04x", c);
    } else {
      o.raw(p, 1);
    }
  }
  o.raw("\"", 1);
  return o.done();
}

size_t csvField(const char* in, char* out, size_t cap) {
  bool quote = false;
  for (const char* p = in; p && *p; ++p)
    if (*p == ',' || *p == '"' || *p == '\n' || *p == '\r') quote = true;
  // Formula trick (review REVIEW001 #11): a network named =HYPERLINK(...)
  // would run as a formula when the CSV is opened in Excel or Sheets. A
  // name whose first kept character is = + - @ or tab gets a ' in front,
  // which spreadsheets show as plain text. (Line breaks are dropped below,
  // so "\r=..." counts too.)
  const char* first = in;
  while (first && (*first == '\n' || *first == '\r')) ++first;
  const bool formula = first && (*first == '=' || *first == '+' || *first == '-' || *first == '@' || *first == '\t');
  Out o(out, cap);
  if (quote) o.raw("\"", 1);
  if (formula) o.raw("'", 1);
  for (const char* p = in; p && *p; ++p) {
    if (*p == '\n' || *p == '\r') continue;
    if (*p == '"') o.raw("\"\"", 2);
    else o.raw(p, 1);
  }
  if (quote) o.raw("\"", 1);
  return o.done();
}

void wigleAuth(uint8_t sec, char* out, size_t cap) {
  // Bit values as in devices::Sec (WEP 1, WPA 2, WPA2 4, WPA3 8, Enterprise
  // 16, OWE 32). Kept as numbers so this file doesn't need the device table.
  Out o(out, cap);
  const char* key = (sec & 16) ? "EAP" : "PSK";
  if (sec & 1) o.add("[WEP]");
  if (sec & 2) o.add("[WPA-%s-TKIP]", key);
  if (sec & 4) o.add("[WPA2-%s-CCMP]", key);
  if (sec & 8) o.add("[WPA3-%s-CCMP]", (sec & 16) ? "EAP" : "SAE");
  if (sec & 32) o.add("[OWE]");
  o.add("[ESS]");
  o.done();
}

size_t recordJson(const Rec& r, int64_t bootMs, uint32_t session,
                  const char* (*alertName)(uint8_t), char* out, size_t cap) {
  Out o(out, cap);
  char mac[18];
  macText(r.mac, mac);
  o.add("{\"kind\":\"%s\",\"session\":%lu,\"mac\":\"%s\"", kindWord(r.kind),
        static_cast<unsigned long>(session), mac);
  if (bootMs) {
    o.add(",\"first\":%lu,\"last\":%lu", static_cast<unsigned long>(epochOf(r.first, bootMs)),
          static_cast<unsigned long>(epochOf(r.last, bootMs)));
  }
  o.add(",\"first_ms\":%lu,\"last_ms\":%lu,\"rssi\":%d,\"ch\":%u,\"count\":%u",
        static_cast<unsigned long>(r.first), static_cast<unsigned long>(r.last),
        r.rssi, r.channel, r.count);
  char name[kNameLen];
  nameOf(r, name);
  char esc[kNameLen * 6 + 3];
  if (!jsonString(name, esc, sizeof(esc))) esc[0] = 0;
  switch (r.kind) {
    case kAp: {
      char auth[64];
      wigleAuth(r.sec, auth, sizeof(auth));
      o.add(",\"ssid\":%s,\"sec\":%u,\"auth\":\"%s\",\"hidden\":%s,\"wps\":%s", esc, r.sec, auth,
            (r.flags & kFlagHidden) ? "true" : "false", (r.flags & kFlagWps) ? "true" : "false");
      break;
    }
    case kClient: {
      o.add(",\"probed\":%s,\"private\":%s", esc, (r.flags & kFlagRandom) ? "true" : "false");
      if (r.flags & kFlagLinked) {
        char ap[18];
        macText(r.link, ap);
        o.add(",\"ap\":\"%s\"", ap);
      }
      break;
    }
    case kBle:
      o.add(",\"name\":%s,\"random\":%s,\"type\":%u,\"tracker\":%u", esc,
            (r.flags & kFlagRandom) ? "true" : "false", r.sec, r.extra);
      break;
    case kAlert: {
      const char* a = alertName ? alertName(r.extra) : "";
      o.add(",\"alert\":\"%s\",\"sev\":%u,\"ssid\":%s,\"read\":%s", a ? a : "", r.sec, esc,
            (r.flags & kFlagRead) ? "true" : "false");
      break;
    }
    default:
      break;
  }
  o.raw("}", 1);
  return o.done();
}

size_t wigleHeader(const char* version, char* out, size_t cap) {
  Out o(out, cap);
  o.add("WigleWifi-1.4,appRelease=%s,model=DeadPixel,release=%s,device=DeadPixel,display=,board=ESP32,brand=DeadPixel\r\n",
        version, version);
  o.add("MAC,SSID,AuthMode,FirstSeen,Channel,RSSI,CurrentLatitude,CurrentLongitude,AltitudeMeters,AccuracyMeters,Type\r\n");
  return o.done();
}

size_t recordWigle(const Rec& r, int64_t bootMs, char* out, size_t cap) {
  if (r.kind != kAp && r.kind != kBle) return 0;
  Out o(out, cap);
  char mac[18];
  macText(r.mac, mac);
  char name[kNameLen];
  nameOf(r, name);
  char field[kNameLen * 2 + 3];
  if (!csvField(name, field, sizeof(field))) field[0] = 0;
  char when[20] = "";
  if (bootMs) utcText(epochOf(r.first, bootMs), when);
  if (r.kind == kAp) {
    char auth[64];
    wigleAuth(r.sec, auth, sizeof(auth));
    o.add("%s,%s,%s,%s,%u,%d,,,,,WIFI\r\n", mac, field, auth, when, r.channel, r.rssi);
  } else {
    o.add("%s,%s,Misc [LE],%s,0,%d,,,,,BLE\r\n", mac, field, when, r.rssi);
  }
  return o.done();
}

}  // namespace hist
