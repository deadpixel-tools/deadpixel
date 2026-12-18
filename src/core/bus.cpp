// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/bus.h"

#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>

#include <vector>

#include "core/log.h"

namespace bus {
namespace {

constexpr size_t kMaxRequestBytes = 1024;
constexpr size_t kQueueDepth = 8;

struct Entry {
  const char* name;
  const char* summary;
  Handler handler;
};

struct Request {
  uint32_t clientId;
  char* json;  // heap copy, freed after processing
};

std::vector<Entry> commands;
std::vector<Sink> sinks;
Gate gate;
QueueHandle_t queue = nullptr;

// ---------------------------------------------------------------------------
// Out of scope by design. DeadPixel is passive-only (README "Passive by
// design", CLAUDE.md "Guardrails"). These command names are reserved so a
// client asking for them gets a clear refusal instead of "unknown command".
//
// This list is the documented point where such handlers would attach. It is
// intentionally empty of implementation and must stay that way in this
// codebase: do not register handlers for these names.
// ---------------------------------------------------------------------------
constexpr const char* kOutOfScope[] = {
    "wifi.deauth",          // deauth / disassociation transmission
    "wifi.disassoc",
    "rf.jam",               // any RF jamming
    "wifi.evil_twin",       // rogue AP / evil twin
    "wifi.captive_portal",  // credential-capturing portal
    "wifi.handshake",       // WPA handshake capture
    "wifi.pmkid",           // PMKID capture
    // Network Check-up (docs/network-checkup.md, "Hard rules"): it looks,
    // it never breaks in or listens in.
    "net.bruteforce",       // password guessing, incl. default passwords
    "net.exploit",          // exploits / vulnerability triggering
    "net.mitm",             // ARP spoofing, DNS tricks, interception
};

bool isOutOfScope(const char* name) {
  for (const char* n : kOutOfScope) {
    if (strcmp(n, name) == 0) return true;
  }
  return false;
}

const Entry* find(const char* name) {
  for (const Entry& e : commands) {
    if (strcmp(e.name, name) == 0) return &e;
  }
  return nullptr;
}

// Memory to leave free for everyone else (the WiFi and Bluetooth stacks
// allocate as they go, and on this platform a failed allocation reboots the
// board). See docs/architecture-review.md.
constexpr size_t kHeapFloor = 12 * 1024;
uint32_t tooLarge = 0;  // replies/events refused for lack of memory

// Would this many bytes of JSON fit? The text needs one contiguous block,
// and the WebSocket makes one more copy to send it.
bool fits(size_t len) {
  return len + 1 <= ESP.getMaxAllocHeap() && 2 * len + kHeapFloor <= ESP.getFreeHeap();
}

void sendText(uint32_t clientId, const String& text) {
  for (const Sink& s : sinks) s(clientId, text);
}

void send(uint32_t clientId, const JsonDocument& doc) {
  // A reply that is cut short is invalid JSON and the phone silently drops
  // it, so refuse clearly instead: too big to build (overflowed), or too
  // big to turn into text with the memory that is free right now.
  const size_t len = measureJson(doc);
  String text;
  if (!doc.overflowed() && fits(len) && text.reserve(len)) {
    serializeJson(doc, text);
    if (text.length() == len) {
      sendText(clientId, text);
      return;
    }
  }
  tooLarge++;
  text = String();  // hand the memory back before logging
  JsonVariantConst id = doc["id"];
  if (doc["type"] == "res") {
    char buf[160];
    char idText[24] = "null";
    if (id.is<long>()) snprintf(idText, sizeof(idText), "%ld", id.as<long>());
    snprintf(buf, sizeof(buf),
             R"({"type":"res","id":%s,"ok":false,"error":"reply too large for free memory, try again"})",
             idText);
    sendText(clientId, String(buf));
    LOGW("bus", "reply of %u bytes refused: %u KB free, largest block %u KB", static_cast<unsigned>(len),
         static_cast<unsigned>(ESP.getFreeHeap() / 1024), static_cast<unsigned>(ESP.getMaxAllocHeap() / 1024));
  }
  // Events are dropped quietly (logging every one could flood the log);
  // the count shows in sys.info as "too_large".
}

void handle(const Request& req) {
  JsonDocument in;
  JsonDocument out;
  out["type"] = "res";

  const DeserializationError err = deserializeJson(in, req.json);
  if (err) {
    out["id"] = nullptr;
    out["ok"] = false;
    out["error"] = "bad JSON";
    send(req.clientId, out);
    return;
  }

  out["id"] = in["id"];
  const char* name = in["command"] | "";

  const char* error = nullptr;
  const Entry* entry = find(name);
  const char* refused = gate ? gate(req.clientId, name) : nullptr;
  if (refused) {
    error = refused;
  } else if (entry) {
    JsonObject data = out["data"].to<JsonObject>();
    error = entry->handler(in["params"], data);
    if (error) out.remove("data");
  } else if (isOutOfScope(name)) {
    error = "not supported: DeadPixel is passive-only";
    LOGW("bus", "refused out-of-scope command '%s'", name);
  } else {
    error = "unknown command";
  }

  out["ok"] = (error == nullptr);
  if (error) out["error"] = error;
  send(req.clientId, out);
}

}  // namespace

void begin() {
  if (!queue) queue = xQueueCreate(kQueueDepth, sizeof(Request));
}

void registerCommand(const char* name, const char* summary, Handler handler) {
  commands.push_back({name, summary, std::move(handler)});
}

void listCommands(JsonArray out) {
  for (const Entry& e : commands) {
    JsonObject o = out.add<JsonObject>();
    o["name"] = e.name;
    o["summary"] = e.summary;
  }
}

size_t commandCount() { return commands.size(); }

void setGate(Gate g) { gate = std::move(g); }

void addSink(Sink sink) { sinks.push_back(std::move(sink)); }

uint32_t refused() { return tooLarge; }

bool submit(uint32_t clientId, const char* json, size_t len) {
  if (!queue || len == 0 || len > kMaxRequestBytes) return false;
  char* copy = static_cast<char*>(malloc(len + 1));
  if (!copy) return false;
  memcpy(copy, json, len);
  copy[len] = '\0';
  Request req{clientId, copy};
  if (xQueueSend(queue, &req, 0) != pdTRUE) {
    free(copy);
    return false;
  }
  // Not a leak: the queue owns `copy` now; process() frees it.
  // cppcheck-suppress memleak
  return true;
}

void process() {
  if (!queue) return;
  Request req;
  while (xQueueReceive(queue, &req, 0) == pdTRUE) {
    handle(req);
    free(req.json);
  }
}

void emit(const char* event, const std::function<void(JsonObject)>& fill) {
  if (sinks.empty()) return;
  JsonDocument doc;
  doc["type"] = "evt";
  doc["event"] = event;
  fill(doc["data"].to<JsonObject>());
  send(0, doc);
}

}  // namespace bus
