// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// bus.h: the command/event bus. Every feature talks to the outside world
// through this, so the phone web UI, the CYD screen and (maybe) BLE all drive
// the firmware the same way.
//
// The JSON protocol (one JSON object per WebSocket message):
//
//   phone -> board   {"id": 7, "command": "ping", "params": {}}
//   board -> phone   {"type": "res", "id": 7, "ok": true,  "data": {...}}
//                    {"type": "res", "id": 7, "ok": false, "error": "..."}
//   board -> phone   {"type": "evt", "event": "telemetry", "data": {...}}
//
// "id" is chosen by the phone and echoed back, so it can match responses to
// requests. Events are unsolicited (telemetry, log lines, later scan results).
//
// Threading: transports call submit() from their own task. Commands are
// queued and only run inside process(), which the main loop calls. So command
// handlers never run in parallel with each other or with loop().

#pragma once

#include <Arduino.h>
#include <ArduinoJson.h>

#include <functional>

namespace bus {

// A command handler fills `out` with its result and returns nullptr on
// success, or returns a short error message on failure.
using Handler =
    std::function<const char*(JsonVariantConst params, JsonObject out)>;

// Where outgoing messages go. clientId 0 means "every connected client".
using Sink = std::function<void(uint32_t clientId, const String& json)>;

void begin();

// Registers a command. `name` and `summary` must be string literals (they are
// stored as pointers). Example names: "ping", "sys.info", "wifi.scan".
void registerCommand(const char* name, const char* summary, Handler handler);

// Lists registered commands into a JSON array: [{"name","summary"}, ...].
void listCommands(JsonArray out);

// How many commands are registered (hello reports the count; help the list).
size_t commandCount();

// Optional check run before every command (core/lockout.h): returns nullptr
// to let `command` from `clientId` run, otherwise the error to reply with.
using Gate = std::function<const char*(uint32_t clientId, const char* command)>;
void setGate(Gate gate);

// Adds a transport. Every response and event is offered to every sink.
void addSink(Sink sink);

// Replies and events refused because they wouldn't fit in free memory. A
// refused reply becomes {"ok": false, "error": "reply too large ..."}.
uint32_t refused();

// Queues a raw JSON request from a client. Safe to call from any task.
// Returns false if the queue is full or the message too long.
bool submit(uint32_t clientId, const char* json, size_t len);

// Runs queued commands and sends their responses. Call from loop().
void process();

// Sends an event to every client. `fill` writes the event's data object.
void emit(const char* event, const std::function<void(JsonObject)>& fill);

}  // namespace bus
