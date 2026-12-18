// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/system_commands.h"

#include "core/lockout.h"
#include "core/bus.h"
#include "core/config.h"
#include "core/history/history.h"
#include "core/log.h"
#include "core/system_info.h"
#include "hal/boot_button.h"
#include "transport/wifi_ap.h"

namespace system_commands {
namespace {

StatusLed* statusLed = nullptr;
uint32_t restartAtMs = 0;  // 0 = no restart requested

// BOOT held this long resets the hotspot password. Long enough that a
// bump or a quick press does nothing; the LED blinks fast from 1 s on, so
// you can see it counting.
constexpr uint32_t kResetHoldMs = 5000;
constexpr uint32_t kHoldFeedbackMs = 1000;
bool holdFeedback = false;
StatusLed::Pattern ledBeforeHold = StatusLed::Pattern::Heartbeat;

// Restart a moment later, so the reply (and the log line) still reach the
// phone first.
void restartSoon(uint32_t ms) {
  restartAtMs = millis() + ms;
  if (restartAtMs == 0) restartAtMs = 1;
}

void watchBootButton() {
  if (restartAtMs) return;  // already on the way down
  const uint32_t held = boot_button::update();
  if (held >= kResetHoldMs) {
    config::resetApPassword();
    LOGW("sys", "BOOT held 5 s: hotspot password back to the default, restarting");
    statusLed->setPattern(StatusLed::Pattern::Alert);
    restartSoon(750);
  } else if (held >= kHoldFeedbackMs && !holdFeedback) {
    holdFeedback = true;
    ledBeforeHold = statusLed->pattern();
    statusLed->setPattern(StatusLed::Pattern::Busy);
  } else if (held == 0 && holdFeedback) {
    holdFeedback = false;  // let go early: nothing happens
    statusLed->setPattern(ledBeforeHold);
  }
}

void fillLog(JsonArray out) {
  dplog::forEachSince(0, [&](const dplog::Line& line) {
    JsonObject o = out.add<JsonObject>();
    o["t"] = line.ms;
    o["lvl"] = dplog::levelName(line.level);
    o["tag"] = line.tag;
    o["msg"] = line.text;
  });
}

}  // namespace

void begin(StatusLed& led) {
  statusLed = &led;
  boot_button::begin();
  // Locked while the hotspot runs on the shipped password (core/lockout.h).
  bus::setGate([](uint32_t clientId, const char* command) {
    return lockout::refusal(clientId, command, config::hotspotLocked());
  });

  bus::registerCommand("hello", "Board facts, commands and recent log",
                       [](JsonVariantConst, JsonObject out) -> const char* {
                         sysinfo::fillStatic(out["board"].to<JsonObject>());
                         // Only the count: the full list with summaries is
                         // 6-7 KB, and after a long uptime a hello that big
                         // could be refused for memory. "help" lists them.
                         out["command_count"] = bus::commandCount();
                         // Locked: no log lines (they can name networks and
                         // devices). The serial console prints them anyway.
                         JsonArray log = out["log"].to<JsonArray>();
                         if (!config::hotspotLocked()) fillLog(log);
                         return nullptr;
                       });

  bus::registerCommand("ping", "Round-trip check; echoes params",
                       [](JsonVariantConst params, JsonObject out) -> const char* {
                         out["pong"] = true;
                         out["uptime_ms"] = millis();
                         if (!params.isNull()) out["echo"] = params;
                         return nullptr;
                       });

  bus::registerCommand("help", "List every command",
                       [](JsonVariantConst, JsonObject out) -> const char* {
                         bus::listCommands(out["commands"].to<JsonArray>());
                         return nullptr;
                       });

  bus::registerCommand("sys.info", "Board facts, uptime and memory",
                       [](JsonVariantConst, JsonObject out) -> const char* {
                         sysinfo::fillStatic(out);
                         sysinfo::fillDynamic(out);
                         return nullptr;
                       });

  bus::registerCommand(
      "led.set", "Status LED: off|on|heartbeat|busy|alert",
      [](JsonVariantConst params, JsonObject out) -> const char* {
        const char* name = params["pattern"] | "";
        StatusLed::Pattern p;
        if (!StatusLed::patternFromName(name, p)) {
          return "pattern must be off, on, heartbeat, busy or alert";
        }
        statusLed->setPattern(p);
        out["pattern"] = StatusLed::patternName(p);
        LOGI("led", "pattern -> %s", StatusLed::patternName(p));
        return nullptr;
      });

#ifdef DP_STRESS
  // Test builds only: how close each task has come to running out of stack
  // (smallest free stack seen since boot, in bytes).
  bus::registerCommand("sys.stacks", "TEST BUILD ONLY: lowest free stack per task",
                       [](JsonVariantConst, JsonObject out) -> const char* {
                         static const char* const kTasks[] = {
                             "loopTask", "async_tcp", "wifi", "tiT", "sys_evt",
                             "arduino_events", "nimble_host", "btController", "IDLE0", "IDLE1"};
                         for (const char* name : kTasks) {
                           TaskHandle_t h = xTaskGetHandle(name);
                           if (h) out[name] = uxTaskGetStackHighWaterMark(h);
                         }
                         return nullptr;
                       });
  // Test builds only: hang loop() on purpose, to check the loop watchdog
  // (core/watchdog.h) restarts the board. The reply never comes; after a
  // restart sys.info says reset_reason "froze, restarted by the watchdog".
  bus::registerCommand("sys.hang", "TEST BUILD ONLY: hang loop() so the watchdog restarts the board",
                       [](JsonVariantConst, JsonObject) -> const char* {
                         LOGW("sys", "hanging on purpose (watchdog test)");
                         for (;;) delay(100);  // delay() lets other tasks run; only the loop task is stuck
                         return nullptr;
                       });
  // Test builds only: a reply of about `kb` KB, to check that a reply too
  // big for free memory is refused cleanly (bus.cpp) instead of cut short.
  bus::registerCommand("sys.bigreply", "TEST BUILD ONLY: reply of about {kb} KB",
                       [](JsonVariantConst params, JsonObject out) -> const char* {
                         const uint32_t kb = params["kb"] | 4u;
                         JsonArray a = out["filler"].to<JsonArray>();
                         for (uint32_t i = 0; i < kb * 1024 / 64; ++i) {
                           a.add("0123456789012345678901234567890123456789012345678901234");
                         }
                         return nullptr;
                       });
#endif

  bus::registerCommand("sys.restart", "Reboot the board",
                       [](JsonVariantConst, JsonObject out) -> const char* {
                         restartSoon(750);
                         out["restarting"] = true;
                         LOGW("sys", "restart requested from a client");
                         return nullptr;
                       });

  // The hotspot password. The password itself never goes into a reply or
  // the log (both reach every phone, and the log can be screen-recorded).
  bus::registerCommand("hotspot.status", "Hotspot name and whether the default password is in use",
                       [](JsonVariantConst, JsonObject out) -> const char* {
                         out["ssid"] = wifi_ap::ssid();
                         out["default_pass"] = config::apPasswordIsDefault();
                         out["locked"] = config::hotspotLocked();
                         out["min"] = config::kApPasswordMin;
                         out["max"] = config::kApPasswordMax;
                         return nullptr;
                       });

  bus::registerCommand("hotspot.setpass", "Save your own hotspot password {pass}, then restart",
                       [](JsonVariantConst params, JsonObject out) -> const char* {
                         if (!params["pass"].is<const char*>()) return "pass missing";
                         if (const char* why = config::setApPassword(params["pass"].as<const char*>())) return why;
                         // A reboot is the simplest safe way to bring the
                         // hotspot back with the new password: the radio is
                         // shared with the sniffer, monitor mode and BLE,
                         // and starting fresh puts them all back in order.
                         restartSoon(1500);
                         out["saved"] = true;
                         out["restarting"] = true;
                         LOGW("sys", "hotspot password changed, restarting");
                         return nullptr;
                       });

  bus::registerCommand("hotspot.resetpass", "Hotspot password back to the default, then restart (USB/screen only)",
                       [](JsonVariantConst, JsonObject out) -> const char* {
                         config::resetApPassword();
                         restartSoon(1500);
                         out["reset"] = true;
                         out["restarting"] = true;
                         LOGW("sys", "hotspot password reset to the default, restarting");
                         return nullptr;
                       });
}

void update() {
  watchBootButton();
  if (restartAtMs && static_cast<int32_t>(millis() - restartAtMs) >= 0) {
    history::saveNow();  // keep the last few minutes of history
    ESP.restart();
  }
}

}  // namespace system_commands
