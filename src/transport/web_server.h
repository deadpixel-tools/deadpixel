// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// web_server.h: serves the phone UI and carries the JSON protocol.
//
//   GET  /       the phone UI (files from LittleFS, i.e. the repo's data/)
//   WS   /ws     WebSocket: commands in, responses + events out (core/bus.h)
//
// It's an "async" server: requests are handled on the network task as they
// arrive, without blocking loop(). That's why incoming commands are handed to
// the bus queue rather than run here.

#pragma once

#include <Arduino.h>

namespace web_server {

void begin();

// Call from loop(): housekeeping (drops dead WebSocket clients).
void update();

// Phone pages currently connected over the WebSocket.
size_t clientCount();

// Messages the WebSocket library threw away because a phone's send queue
// was full (since boot). Diagnostics for monitor.trace.
uint32_t discards();

// Connections turned away because memory was too low to serve them (since
// boot). They get a short "busy, retrying" page instead.
uint32_t turnedAway();

// Requests refused because they didn't come from DeadPixel's own page
// (wrong Host, Origin or page token; core/web_guard.h). Since boot.
uint32_t notFromOurPage();

// Connections that arrived over the joined network (Stage 7) instead of the
// hotspot, and were closed: the web UI only answers on the hotspot.
uint32_t closedFromNetwork();

}  // namespace web_server
