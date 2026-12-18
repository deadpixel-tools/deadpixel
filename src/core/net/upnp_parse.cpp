// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/net/upnp_parse.h"

#include <ctype.h>
#include <string.h>

namespace upnp {
namespace {

// Case-insensitive search for `needle` in hay[0..len).
const char* findNoCase(const char* hay, size_t len, const char* needle) {
  const size_t n = strlen(needle);
  if (n == 0 || len < n) return nullptr;
  for (size_t i = 0; i + n <= len; ++i) {
    size_t k = 0;
    while (k < n && tolower(static_cast<unsigned char>(hay[i + k])) == tolower(static_cast<unsigned char>(needle[k]))) ++k;
    if (k == n) return hay + i;
  }
  return nullptr;
}

// Case-sensitive search bounded by len (the buffers aren't NUL-terminated).
const char* findIn(const char* hay, size_t len, const char* needle) {
  const size_t n = strlen(needle);
  if (n == 0 || len < n) return nullptr;
  for (size_t i = 0; i + n <= len; ++i) {
    if (memcmp(hay + i, needle, n) == 0) return hay + i;
  }
  return nullptr;
}

void copyCut(char* out, size_t outLen, const char* s, size_t n) {
  if (outLen == 0) return;
  if (n >= outLen) n = outLen - 1;
  memcpy(out, s, n);
  out[n] = '\0';
}

bool parseUint(const char* s, size_t n, uint32_t max, uint32_t& out) {
  if (n == 0 || n > 10) return false;
  uint32_t v = 0;
  for (size_t i = 0; i < n; ++i) {
    if (s[i] < '0' || s[i] > '9') return false;
    v = v * 10 + static_cast<uint32_t>(s[i] - '0');
    if (v > max) return false;
  }
  out = v;
  return true;
}

// "a.b.c.d" (exactly) -> host-order address.
bool parseIp(const char* s, size_t n, uint32_t& out) {
  uint32_t ip = 0;
  size_t start = 0;
  int parts = 0;
  for (size_t i = 0; i <= n; ++i) {
    if (i == n || s[i] == '.') {
      uint32_t part;
      if (!parseUint(s + start, i - start, 255, part)) return false;
      ip = (ip << 8) | part;
      ++parts;
      start = i + 1;
    }
  }
  if (parts != 4) return false;
  out = ip;
  return true;
}

void trim(const char*& s, size_t& n) {
  while (n && isspace(static_cast<unsigned char>(*s))) { ++s; --n; }
  while (n && isspace(static_cast<unsigned char>(s[n - 1]))) --n;
}

}  // namespace

bool parseUrl(const char* s, size_t len, Url& out) {
  trim(s, len);
  const char* p = findNoCase(s, len, "http://");
  if (p != s) return false;  // https or anything else: not for us
  s += 7;
  len -= 7;
  size_t hostEnd = 0;
  while (hostEnd < len && s[hostEnd] != ':' && s[hostEnd] != '/') ++hostEnd;
  Url u;
  if (!parseIp(s, hostEnd, u.ip)) return false;
  size_t i = hostEnd;
  if (i < len && s[i] == ':') {
    size_t j = i + 1;
    while (j < len && s[j] != '/') ++j;
    uint32_t port;
    if (!parseUint(s + i + 1, j - i - 1, 65535, port) || port == 0) return false;
    u.port = static_cast<uint16_t>(port);
    i = j;
  }
  if (i < len) {
    if (len - i >= sizeof(u.path)) return false;  // too long to keep whole
    copyCut(u.path, sizeof(u.path), s + i, len - i);
  }
  // Only plain printable characters go into a request line.
  for (const char* c = u.path; *c; ++c) {
    if (*c <= ' ' || *c == 0x7f) return false;
  }
  out = u;
  return true;
}

bool ssdpLocation(const char* msg, size_t len, Url& out) {
  const char* end = msg + len;
  const char* line = msg;
  while (line < end) {
    const char* nl = static_cast<const char*>(memchr(line, '\n', static_cast<size_t>(end - line)));
    const size_t n = static_cast<size_t>((nl ? nl : end) - line);
    if (n > 9 && findNoCase(line, 9, "location:") == line) {
      return parseUrl(line + 9, n - 9, out);
    }
    line = nl ? nl + 1 : end;
  }
  return false;
}

// --- Description scanner ---------------------------------------------------------

void DescScanner::element(const char* name, const char* text) {
  // Element names may carry a prefix; compare the local part.
  const char* colon = strchr(name, ':');
  const char* local = colon ? colon + 1 : name;
  if (strcmp(local, "service") == 0) {  // a new <service> starts
    curType_[0] = '\0';
    curControl_[0] = '\0';
    return;
  }
  if (!text) return;
  if (strcmp(local, "serviceType") == 0) copyCut(curType_, sizeof(curType_), text, strlen(text));
  else if (strcmp(local, "controlURL") == 0) copyCut(curControl_, sizeof(curControl_), text, strlen(text));
  if (!found_ && curType_[0] && curControl_[0] &&
      (strstr(curType_, "WANIPConnection") || strstr(curType_, "WANPPPConnection"))) {
    strcpy(type_, curType_);  // same sizes
    strcpy(control_, curControl_);
    found_ = true;
  }
}

void DescScanner::feed(const char* data, size_t len) {
  if (found_) return;
  // Work on carry + new data, one tag (or tag + text) at a time. Text
  // between tags is only kept for the two elements we want, so the carry
  // never needs more than one short value.
  size_t i = 0;
  while (i < len && !found_) {
    // Append as much as fits.
    size_t room = sizeof(carry_) - 1 - carryLen_;
    if (room == 0) {
      // Nothing useful is this long: drop it and resync on the next '<'.
      carryLen_ = 0;
      room = sizeof(carry_) - 1;
    }
    const size_t take = (len - i) < room ? (len - i) : room;
    memcpy(carry_ + carryLen_, data + i, take);
    carryLen_ += take;
    carry_[carryLen_] = '\0';
    i += take;

    // Consume complete pieces: "<name ...>text" up to the next '<'.
    size_t pos = 0;
    for (;;) {
      char* lt = static_cast<char*>(memchr(carry_ + pos, '<', carryLen_ - pos));
      if (!lt) {
        pos = carryLen_;  // text outside anything we track
        break;
      }
      char* gt = static_cast<char*>(memchr(lt, '>', carryLen_ - static_cast<size_t>(lt - carry_)));
      if (!gt) {
        pos = static_cast<size_t>(lt - carry_);  // tag cut in two: keep it
        break;
      }
      // Next '<' ends this element's text.
      char* next = static_cast<char*>(memchr(gt + 1, '<', carryLen_ - static_cast<size_t>(gt + 1 - carry_)));
      const bool closing = lt[1] == '/';
      const bool special = lt[1] == '?' || lt[1] == '!';
      if (!closing && !special) {
        // Element name: up to space, '/' or '>'.
        char name[40];
        size_t nl = 0;
        for (char* c = lt + 1; c < gt && *c != ' ' && *c != '/' && *c != '\t' && *c != '\r' && *c != '\n' && nl + 1 < sizeof(name); ++c) name[nl++] = *c;
        name[nl] = '\0';
        if (!next) {
          // Its text may still be arriving: keep from the tag on.
          pos = static_cast<size_t>(lt - carry_);
          break;
        }
        char text[96];
        const char* t = gt + 1;
        size_t tn = static_cast<size_t>(next - t);
        trim(t, tn);
        copyCut(text, sizeof(text), t, tn);
        element(name, text);
        if (found_) break;
      }
      pos = static_cast<size_t>((next ? next : gt + 1) - carry_);
      if (!next) break;
    }
    // Keep the unfinished part for the next piece.
    if (pos > carryLen_) pos = carryLen_;
    memmove(carry_, carry_ + pos, carryLen_ - pos);
    carryLen_ -= pos;
    carry_[carryLen_] = '\0';
  }
}

bool controlUrl(const char* control, const Url& base, Url& out) {
  const size_t n = strlen(control);
  if (findNoCase(control, n < 7 ? n : 7, "http://") == control) {
    Url u;
    if (!parseUrl(control, n, u)) return false;
    out = u;
    return true;
  }
  Url u = base;
  char path[sizeof(u.path)];
  if (control[0] == '/') {
    if (n >= sizeof(path)) return false;
    copyCut(path, sizeof(path), control, n);
  } else {
    if (n + 1 >= sizeof(path)) return false;
    path[0] = '/';
    copyCut(path + 1, sizeof(path) - 1, control, n);
  }
  for (const char* c = path; *c; ++c) {
    if (*c <= ' ' || *c == 0x7f) return false;
  }
  memcpy(u.path, path, sizeof(path));
  out = u;
  return true;
}

// --- SOAP answers --------------------------------------------------------------

bool tagValue(const char* xml, size_t len, const char* tag, char* out, size_t outLen) {
  // Find "<tag>" or "<prefix:tag>" then the next "</".
  const size_t tl = strlen(tag);
  for (size_t i = 0; i + tl + 2 <= len; ++i) {
    if (xml[i] != '<' || xml[i + 1] == '/') continue;
    // Name runs to '>' or space.
    size_t j = i + 1;
    while (j < len && xml[j] != '>' && xml[j] != ' ' && xml[j] != '/') ++j;
    if (j >= len) return false;
    const char* name = xml + i + 1;
    size_t nn = j - i - 1;
    const char* colon = static_cast<const char*>(memchr(name, ':', nn));
    if (colon) {
      nn -= static_cast<size_t>(colon + 1 - name);
      name = colon + 1;
    }
    if (nn != tl || memcmp(name, tag, tl) != 0) continue;
    if (xml[j] == '/') {  // <tag/>: empty
      if (outLen) out[0] = '\0';
      return true;
    }
    const char* gt = static_cast<const char*>(memchr(xml + j, '>', len - j));
    if (!gt) return false;
    const char* start = gt + 1;
    const char* end = findIn(start, len - static_cast<size_t>(start - xml), "</");
    if (!end) return false;
    size_t n = static_cast<size_t>(end - start);
    trim(start, n);
    copyCut(out, outLen, start, n);
    return true;
  }
  return false;
}

Answer parseEntry(const char* body, size_t len, Mapping& out) {
  if (len < 12 || findNoCase(body, 5, "HTTP/") != body) return Answer::Garbled;
  // Status code after the first space.
  const char* sp = static_cast<const char*>(memchr(body, ' ', len < 16 ? len : 16));
  uint32_t status = 0;
  if (!sp || static_cast<size_t>(sp - body) + 4 > len || !parseUint(sp + 1, 3, 999, status)) return Answer::Garbled;
  char v[40];
  if (status != 200) {
    // UPnP errors come as HTTP 500 with a SOAP fault. 713/714 =
    // SpecifiedArrayIndexInvalid / NoSuchEntryInArray: the list ended.
    if (tagValue(body, len, "errorCode", v, sizeof(v))) {
      if (strcmp(v, "713") == 0 || strcmp(v, "714") == 0 || strcmp(v, "402") == 0) return Answer::End;
    }
    return Answer::Refused;
  }
  Mapping m;
  uint32_t n;
  if (!tagValue(body, len, "NewExternalPort", v, sizeof(v)) || !parseUint(v, strlen(v), 65535, n)) return Answer::Garbled;
  m.extPort = static_cast<uint16_t>(n);
  if (tagValue(body, len, "NewProtocol", v, sizeof(v))) m.tcp = !(v[0] == 'U' || v[0] == 'u');
  if (tagValue(body, len, "NewInternalPort", v, sizeof(v)) && parseUint(v, strlen(v), 65535, n)) m.intPort = static_cast<uint16_t>(n);
  if (tagValue(body, len, "NewInternalClient", v, sizeof(v))) {
    uint32_t ip;
    if (parseIp(v, strlen(v), ip)) m.client = ip;
  }
  if (tagValue(body, len, "NewEnabled", v, sizeof(v))) m.enabled = !(v[0] == '0' || v[0] == 'f' || v[0] == 'F');
  if (tagValue(body, len, "NewRemoteHost", v, sizeof(v))) m.anyRemote = v[0] == '\0' || strcmp(v, "*") == 0;
  char d[sizeof(m.desc)];
  if (tagValue(body, len, "NewPortMappingDescription", d, sizeof(d))) memcpy(m.desc, d, sizeof(d));
  out = m;
  return Answer::Entry;
}

}  // namespace upnp
