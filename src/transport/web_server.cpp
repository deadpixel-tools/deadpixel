// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "transport/web_server.h"

#include <ESPAsyncWebServer.h>
#include <WiFi.h>

#include <deque>
#include <new>

#include "core/lockout.h"
#include "core/web_guard.h"
#include "core/bus.h"
#include "core/config.h"
#include "core/history/hist_export.h"
#include "core/history/history.h"
#include "core/wallclock.h"
#include "core/log.h"
#include "core/radio.h"
#include "hal/storage.h"

namespace web_server {
namespace {

uint32_t discarded = 0;  // see discards()
volatile uint32_t refusedConns = 0;  // see turnedAway()
volatile uint32_t onJoinedNet = 0;   // connections from the joined network, closed
uint32_t notOurPage = 0;             // refused by core/web_guard.h (wrong Host/Origin/token, raw /d/ file)
// The page token (core/web_guard.h): 32 hex digits from the hardware
// random generator, made once per power-up. The page fetches it from GET /t.
char pageToken[33] = "";

void makeToken() {
  for (size_t i = 0; i < 4; ++i) snprintf(pageToken + 8 * i, 9, "%08lx", static_cast<unsigned long>(esp_random()));
}

const char* headerOf(AsyncWebServerRequest* req, const char* name) {
  const AsyncWebHeader* h = req->getHeader(name);
  return h ? h->value().c_str() : nullptr;
}

bool hasToken(AsyncWebServerRequest* req) {
  const AsyncWebParameter* p = req->getParam("t");
  return p && web_guard::tokenMatches(p->value().c_str(), pageToken);
}

// Refuses a request that doesn't come from DeadPixel's own page (see
// core/web_guard.h). true = refused (and answered).
bool refuseForeign(AsyncWebServerRequest* req) {
  const String ap = WiFi.softAPIP().toString();
  const char* why = nullptr;
  if (!web_guard::hostAllowed(headerOf(req, "Host"), ap.c_str())) {
    why = "host";
  } else if (req->url() == "/ws" && !web_guard::originAllowed(headerOf(req, "Origin"), ap.c_str())) {
    why = "origin";
  } else if ((req->url() == "/ws" || req->url().startsWith("/x/")) && !hasToken(req)) {
    why = "token";
  }
  if (!why) return false;
  notOurPage++;
  // Worth seeing (a phone page with a stale token shows up here too). No
  // URL or header values: those come from whoever sent the request.
  LOGW("web", "refused a request that isn't from DeadPixel's page (wrong %s)", why);
  req->send(403, "text/plain", "Not from DeadPixel's own page. Reload it.");
  return true;
}

// Below this much free memory a new connection is turned away. Reading one
// request (its headers) and sending a file needs a few KB, taken from the
// network task where running out can't be caught: on 2026-12-04 a crash
// dump showed operator new failing in the library's header parser with
// WiFi sniffing + Bluetooth + a page load, and the board rebooted. Turning
// the connection away costs nothing; the page retries.
constexpr size_t kAcceptFloor = 24 * 1024;
constexpr size_t kAcceptBlock = 8 * 1024;

// A plain answer sent straight onto the connection (no request parsing,
// no allocation beyond the packet). The page itself reloads after 2 s;
// index.html reloads the page if app.js was refused.
const char kBusyReply[] =
    "HTTP/1.1 503 Service Unavailable\r\n"
    "Retry-After: 2\r\n"
    "Content-Type: text/html\r\n"
    "Cache-Control: no-store\r\n"
    "Connection: close\r\n"
    "Content-Length: 112\r\n\r\n"
    "<meta http-equiv=refresh content=2><body style=\"background:#0d0221;color:#ece6ff\">"
    "DeadPixel is busy, retrying...";

// AsyncWebServer with one change: it checks free memory before taking a new
// connection. Same accept code as the library's own constructor otherwise.
class GuardedServer : public AsyncWebServer {
 public:
  explicit GuardedServer(uint16_t port) : AsyncWebServer(port) {
    _server.onClient(
        [](void* s, AsyncClient* c) {
          if (c == nullptr) return;
          // Only phones on DeadPixel's own hotspot may use the web UI. Once
          // the board has joined a network (Stage 7) it also has an address
          // there, and without this anyone on that network could open the
          // page and drive the board, with no hotspot password in the way.
          if (c->localIP() != WiFi.softAPIP()) {
            onJoinedNet = onJoinedNet + 1;
            c->onDisconnect([](void*, AsyncClient* cl) { delete cl; });
            c->close();
            return;
          }
          if (ESP.getFreeHeap() < kAcceptFloor || ESP.getMaxAllocHeap() < kAcceptBlock) {
            refusedConns = refusedConns + 1;
            c->onDisconnect([](void*, AsyncClient* cl) { delete cl; });
            c->write(kBusyReply, sizeof(kBusyReply) - 1);
            c->close();
            return;
          }
          c->setRxTimeout(3);
          std::shared_ptr<AsyncWebServerRequest> r =
              AsyncWebServerRequest::create(static_cast<AsyncWebServer*>(s), c);
          if (!r) {
            c->abort();
            delete c;
          }
        },
        this);
  }
};

GuardedServer server(80);
AsyncWebSocket ws("/ws");

constexpr size_t kMaxClients = 4;
constexpr size_t kHeapFloor = 12 * 1024;  // same floor as the bus (bus.cpp)
// How long each page-file request keeps the radio on the hotspot's channel
// (radio::holdHome). A page is ~10 files fetched within a second or two, so
// the hold covers the whole load and lapses ~3 s after the last file.
constexpr uint32_t kPageHoldMs = 3000;
// AsyncTCP closes a connection when the other side hasn't acknowledged
// sent data for CONFIG_ASYNC_TCP_MAX_ACK_TIME (5 s). With the sniffer
// sweeping and Bluetooth sharing the antenna, the hotspot gets so little
// air time that acks can take longer, and the phone's live link dropped
// every 2-3 minutes (RECONNECTING badge). The WebSocket gets 10 s instead
// (not more: until it gives up, a stalled phone's unsent messages stay in RAM);
// page downloads keep the default, so a vanished phone still frees its
// HTTP connections quickly. The phone's own 7 s watchdog still reconnects
// if the board really goes quiet.
constexpr uint32_t kWsAckTimeoutMs = 10000;
uint32_t lastCleanupMs = 0;

// Shown if the firmware is flashed but the UI files are not.
const char kMissingUiPage[] PROGMEM = R"html(<!doctype html>
<meta name=viewport content="width=device-width,initial-scale=1">
<title>DeadPixel</title>
<body style="background:#0d0221;color:#ece6ff;font-family:monospace;padding:24px">
<h1 style="color:#ff2e97">DeadPixel</h1>
<p>The firmware is running, but the phone UI files are missing.</p>
<p>Upload them from PlatformIO: <b>Upload Filesystem Image</b>
(or <code>pio run -t uploadfs</code>), then reload this page.</p>
</body>)html";

// Every WebSocket send goes through here. The library copies each message
// into a new buffer with std::make_shared, which throws std::bad_alloc when
// memory runs out, and an uncaught throw aborts (reboots) the board. The
// heap check in the sink below makes that rare, but WiFi and Bluetooth take
// memory from their own tasks between that check and the copy (a crash
// dump from 2026-12-04 shows exactly this with sniffer + Bluetooth + page
// loads). So a failed copy is caught here: the message is dropped and
// counted, and the phone asks again.
enum class Sent : uint8_t { Queued, Refused, OutOfMemory };  // Refused: e.g. that phone's queue is full

template <typename Send>
Sent trySend(Send&& send) {
  try {
    if (send()) return Sent::Queued;
    discarded++;
    return Sent::Refused;
  } catch (const std::bad_alloc&) {
    discarded++;
    return Sent::OutOfMemory;
  }
}

// A short "low on memory" error for the request a reply belonged to. The
// id is copied from the reply (it starts {"type":"res","id":N,...}) so the
// phone matches the error to its request.
void sendLowMemoryError(uint32_t clientId, const String& reply) {
  char id[16] = "null";
  const int at = reply.indexOf("\"id\":");
  if (at >= 0) {
    int i = at + 5, n = 0;
    while (i < static_cast<int>(reply.length()) && n < 15 && reply[i] != ',' && reply[i] != '}') id[n++] = reply[i++];
    id[n] = '\0';
  }
  char buf[128];
  snprintf(buf, sizeof(buf), R"({"type":"res","id":%s,"ok":false,"error":"low on memory, try again"})", id);
  trySend([&] { return ws.text(clientId, buf); });
}

// Page files are sent one at a time. A phone browser asks for several at
// once, and each file being sent holds ~20 KB of the board's RAM plus a
// share of the hotspot's air time. With Bluetooth scanning, a few at once
// left the hotspot unable to let devices rejoin until the board restarted
// (2026-12-04). Requests that arrive while a file is being sent are paused
// (the library's request continuation) and answered in order when the
// connection before them closes (every response says Connection: close).
// All of this runs on the web server's network task, so no lock is needed.
constexpr size_t kServeAtOnce = 1;
constexpr size_t kMaxWaiting = 12;  // more than a page ever asks for at once
size_t serving = 0;
struct Waiting {
  AsyncWebServerRequestPtr req;
  String path;
};
std::deque<Waiting> waiting;

void serveNext();

// --- Exports (Stage 8) --------------------------------------------------------
// GET /x/history.json and /x/wigle.csv stream saved history from flash a few
// KB at a time (hist::Exporter). Query: kinds=ap,client,ble,alert,
// since=<epoch> (last seen at or after), new=<epoch> (first seen at or
// after), session=<id>. They go through the same one-at-a-time queue as
// page files.
bool isExport(const String& path) { return path.startsWith("/x/"); }

uint32_t paramU32(AsyncWebServerRequest* req, const char* name) {
  if (!req->hasParam(name)) return 0;
  return static_cast<uint32_t>(strtoul(req->getParam(name)->value().c_str(), nullptr, 10));
}

void sendExport(AsyncWebServerRequest* req, const String& path) {
  const bool csv = path == "/x/wigle.csv";
  if (!csv && path != "/x/history.json") {
    req->send(404, "text/plain", "Not found");
    return;
  }
  if (!history::enabled()) {
    req->send(503, "text/plain", "history is off (no file system)");
    return;
  }
  hist::Filter f;
  f.kinds = req->hasParam("kinds") ? hist::parseKinds(req->getParam("kinds")->value().c_str())
                                   : (csv ? (hist::kWantAp | hist::kWantBle) : hist::kWantAll);
  if (csv) f.kinds &= hist::kWantAp | hist::kWantBle;  // Wigle takes networks + Bluetooth only
  f.lastAfter = paramU32(req, "since");
  f.firstAfter = paramU32(req, "new");
  f.session = paramU32(req, "session");
  const uint32_t now = wallclock::epochAt(millis());
  auto* exp = new (std::nothrow) hist::Exporter(csv ? hist::Format::Wigle : hist::Format::Json, f, now);
  if (!exp) {
    req->send(503, "text/plain", "low on memory, try again");
    return;
  }
  // inline=1: show the file in the page instead of downloading it. iPhone
  // home-screen apps open exports in a Safari sheet, and that sheet showed a
  // blank page for a download (2026-12-13); shown inline, its Share button
  // saves it to Files.
  const bool show = req->hasParam("inline");
  std::shared_ptr<hist::Exporter> owner(exp);
  const uint32_t t0 = millis();
  auto sent = std::make_shared<size_t>(0);
  AsyncWebServerResponse* res = req->beginChunkedResponse(
      show ? "text/plain; charset=utf-8" : (csv ? "text/csv" : "application/json"),
      [owner, sent, t0, csv](uint8_t* buf, size_t max, size_t) -> size_t {
        const size_t n = owner->fill(buf, max);
        *sent += n;
        if (!n) LOGI("web", "export %s sent: %u bytes in %lu ms", csv ? "csv" : "json",
                     static_cast<unsigned>(*sent), static_cast<unsigned long>(millis() - t0));
        return n;
      });
  char name[64];
  char stamp[20] = "";
  if (now) {
    hist::utcText(now, stamp);  // "2026-12-13 16:05:09" -> "20261213-1605"
    snprintf(name, sizeof(name), "%s; filename=\"deadpixel-%.4s%.2s%.2s-%.2s%.2s.%s\"", show ? "inline" : "attachment",
             stamp, stamp + 5, stamp + 8, stamp + 11, stamp + 14, csv ? "csv" : "json");
  } else {
    snprintf(name, sizeof(name), "%s; filename=\"deadpixel-history.%s\"", show ? "inline" : "attachment",
             csv ? "csv" : "json");
  }
  LOGI("web", "export %s requested%s", csv ? "csv" : "json", show ? " (shown in page)" : "");
  res->addHeader("Content-Disposition", name);
  res->addHeader("Cache-Control", "no-store");
  req->send(res);
}

void startServing(AsyncWebServerRequest* req) {
  serving++;
  req->onDisconnect([] {
    if (serving) serving--;
    serveNext();
  });
}

void serveNext() {
  while (serving < kServeAtOnce && !waiting.empty()) {
    Waiting w = std::move(waiting.front());
    waiting.pop_front();
    std::shared_ptr<AsyncWebServerRequest> req = w.req.lock();
    if (!req) continue;  // the phone gave up on it meanwhile
    startServing(req.get());
    if (isExport(w.path)) {
      sendExport(req.get(), w.path);
      continue;
    }
    AsyncWebServerResponse* res = req->beginResponse(storage::webFs(), w.path, static_cast<const char*>(""));  // "" = type from the name
    req->send(res);  // a missing file comes back as 404 from the library
  }
}

void serveOneAtATime(AsyncWebServerRequest* req, ArMiddlewareNext& next) {
  if (!storage::mounted() || req->method() != HTTP_GET) {
    next();
    return;
  }
  if (serving < kServeAtOnce) {
    startServing(req);
    next();
    return;
  }
  if (waiting.size() >= kMaxWaiting) {
    req->send(503, "text/plain", "busy, try again");
    return;
  }
  String path = req->url();
  if (path.endsWith("/")) path += "index.html";
  waiting.push_back({req->pause(), path});
}

void onWsEvent(AsyncWebSocket*, AsyncWebSocketClient* client,
               AwsEventType type, void* arg, uint8_t* data, size_t len) {
  switch (type) {
    case WS_EVT_CONNECT:
      LOGI("web", "phone #%lu connected from %s",
           static_cast<unsigned long>(client->id()),
           client->remoteIP().toString().c_str());
      // Give the live link longer than the default 5 s to confirm what we
      // sent (kWsAckTimeoutMs).
      if (AsyncClient* tcp = client->client()) tcp->setAckTimeout(kWsAckTimeoutMs);
      break;
    case WS_EVT_DISCONNECT:
      LOGI("web", "phone #%lu disconnected",
           static_cast<unsigned long>(client->id()));
      break;
    case WS_EVT_DATA: {
      auto* info = static_cast<AwsFrameInfo*>(arg);
      // Our messages are small: accept only complete, single-frame text.
      const bool whole = info->final && info->index == 0 && info->len == len;
      if (!whole || info->opcode != WS_TEXT) {
        trySend([&] { client->text(R"({"type":"res","id":null,"ok":false,"error":"message too large"})"); return true; });
        return;
      }
      if (!bus::submit(client->id(), reinterpret_cast<const char*>(data), len)) {
        trySend([&] { client->text(R"({"type":"res","id":null,"ok":false,"error":"busy, try again"})"); return true; });
      }
      break;
    }
    default:
      break;
  }
}

}  // namespace

void begin() {
  makeToken();
  ws.onEvent(onWsEvent);
  server.addHandler(&ws);

  // Responses go to one client; events (clientId 0) go to everyone.
  bus::addSink([](uint32_t clientId, const String& json) {
    if (ws.count() == 0) return;
    // Locked (default hotspot password): replies still go out, but of the
    // broadcast events only telemetry (core/lockout.h).
    if (clientId == 0 && config::hotspotLocked() && !lockout::eventAllowedWhileLocked(json.c_str())) return;
    // The WebSocket copies each message once more before sending, and on
    // this platform a failed copy reboots the board (seen in testing: a
    // page reload's "hello" reply at a moment of low memory). The bus has
    // already checked the reply fits; this checks the copy still does,
    // right before it is made, leaving room for the WiFi and Bluetooth
    // stacks. Replies that don't fit get a short error instead; events
    // are dropped (the phone catches up on the next one). Memory can still
    // vanish between this check and the copy; trySend() catches that.
    const size_t need = json.length() + 512;
    if (ESP.getMaxAllocHeap() < need || ESP.getFreeHeap() < need + kHeapFloor) {
      discarded++;
      if (clientId != 0) sendLowMemoryError(clientId, json);
      return;
    }
    if (clientId == 0) {
      trySend([&] { return ws.textAll(json) == AsyncWebSocket::ENQUEUED; });
    } else if (trySend([&] { return ws.text(clientId, json); }) == Sent::OutOfMemory) {
      sendLowMemoryError(clientId, json);
    }
  });

  // Page files (not the WebSocket, whose polling would stop the sweep for
  // good): keep the radio home while the phone downloads them, and send
  // them one at a time (see serveOneAtATime).
  server.addMiddleware([](AsyncWebServerRequest* req, ArMiddlewareNext next) {
    // Other web pages may not use the board (core/web_guard.h).
    if (refuseForeign(req)) return;
    if (req->url() == "/ws") {
      next();
      return;
    }
    // The page token. Tiny, so answered here, outside the one-at-a-time
    // queue. Not secret from phones on the hotspot, only from other sites.
    if (req->url() == "/t") {
      AsyncWebServerResponse* res = req->beginResponse(200, "text/plain", pageToken);
      res->addHeader("Cache-Control", "no-store");
      req->send(res);
      return;
    }
    // Raw saved files: never (history only leaves through /x/ exports).
    if (web_guard::rawDataRefused(req->url().c_str())) {
      notOurPage++;
      req->send(403, "text/plain", "Saved data only comes out through the export buttons.");
      return;
    }
    // Locked (default hotspot password): no exports, no saved files.
    if (lockout::pathRefused(req->url().c_str(), config::hotspotLocked())) {
      req->send(403, "text/plain", "Locked: set your own hotspot password first.");
      return;
    }
    radio::holdHome(kPageHoldMs);
    serveOneAtATime(req, next);
  });

  // Before serveStatic, so /x/ never looks for a file.
  server.on("/x/history.json", HTTP_GET, [](AsyncWebServerRequest* req) { sendExport(req, req->url()); });
  server.on("/x/wigle.csv", HTTP_GET, [](AsyncWebServerRequest* req) { sendExport(req, req->url()); });

  if (storage::mounted()) {
    server.serveStatic("/", storage::webFs(), "/")
        .setDefaultFile("index.html")
        .setCacheControl("no-cache");  // phone re-checks after a reflash
  } else {
    server.on("/", HTTP_GET, [](AsyncWebServerRequest* req) {
      req->send(200, "text/html", kMissingUiPage);
    });
  }

  server.onNotFound([](AsyncWebServerRequest* req) {
    req->send(404, "text/plain", "Not found");
  });

  server.begin();
  LOGI("web", "web server listening on port 80");
}

void update() {
  const uint32_t now = millis();
  if (now - lastCleanupMs >= 1000) {
    lastCleanupMs = now;
    ws.cleanupClients(kMaxClients);
  }
}

size_t clientCount() { return ws.count(); }

uint32_t discards() { return discarded; }

uint32_t turnedAway() { return refusedConns; }

uint32_t notFromOurPage() { return notOurPage; }

uint32_t closedFromNetwork() { return onJoinedNet; }

}  // namespace web_server
