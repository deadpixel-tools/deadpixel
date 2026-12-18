// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// serial_console.h: drive the bus from the serial monitor (a developer aid).
//
// Type a JSON command on one line in the PlatformIO serial monitor:
//   {"id":1,"command":"wifi.scan"}
//   {"id":2,"command":"wifi.scan.last"}
// and the response is printed back, prefixed with "<< ". Events are not
// echoed unless you ask: {"command":"console.events","params":{"on":true}}
// prints them prefixed "<* " (except log lines and telemetry).
//
// It's a second transport on the same bus as the WebSocket, which shows the
// point of the design: commands don't care how they arrived.

#pragma once

namespace serial_console {

void begin();

// Call from loop(): reads any complete lines typed so far.
void update();

}  // namespace serial_console
