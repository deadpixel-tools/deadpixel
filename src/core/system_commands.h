// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// system_commands.h: the always-available commands.
//
//   hello        first message a client sends: board facts, command list and
//                the recent log, so a freshly opened page can draw itself
//   ping         round-trip check, echoes params back
//   help         list every registered command
//   sys.info     board facts plus uptime and memory
//   led.set      set the status LED pattern {"pattern": "heartbeat"|...}
//   sys.restart  reboot the board (after the response has been sent)
//
// The hotspot password (see core/config.h):
//   hotspot.status     {"ssid", "default_pass": true while the shipped
//                      default is in use}; the password itself is never sent
//   hotspot.setpass    {"pass": "..."} save your own password (8-63 plain
//                      characters) and restart, so the hotspot comes back up
//                      with it; the phone must rejoin with the new password
//   hotspot.resetpass  back to the default password, then restart. Wired
//                      only (USB serial, CYD screen): phones are refused
//                      (lockout::kWiredOnly, REVIEW003 N6)
// Holding the BOOT button for 5 seconds does the same as hotspot.resetpass,
// for when the password is forgotten and no phone can get in.

#pragma once

#include "hal/status_led.h"

namespace system_commands {

void begin(StatusLed& led);

// Call from loop(): watches the BOOT button and carries out a requested
// restart once it is safe.
void update();

}  // namespace system_commands
