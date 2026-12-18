#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The DeadPixel contributors
"""Black-box test of a running DeadPixel board, through its real command API.

It talks to the board exactly like the phone does (same JSON commands and
events), switches on demo mode so the radio world is made up and the
scripted attack scenes fire on a known timeline, and checks every feature
from Stage 0 to Stage 6. Nothing is transmitted: in demo mode the radio
only runs the hotspot (see src/core/recon/demo.h).

Two ways to reach the board:

    # USB cable (no WiFi needed). Uses pyserial, which PlatformIO's Python has:
    %USERPROFILE%\\.platformio\\penv\\Scripts\\python.exe tools\\blackbox.py --serial COM12

    # Over the hotspot (join DeadPixel-XXXX first). Also checks the web pages
    # and the telemetry stream, which only go out over WiFi:
    python tools/blackbox.py --ws 192.168.4.1

Options:
    --quick      stop the scene run after the deauth scene (~2 min instead of ~6)
    --report F   also write the results as Markdown to file F

At the end it puts the board back how it found it (demo on/off, monitor
mode, listeners). Exit code 0 = every check passed.

Privacy: firmware before the default-password change printed the hotspot
password in the boot log. To stay safe with any build, this script only reads lines that start with "<< " (responses) or "<* " (events) and
never prints raw serial output.
"""

from __future__ import annotations

import argparse
import base64
import gzip
import http.client
import json
import os
import queue
import socket
import struct
import sys
import threading
import time
from dataclasses import dataclass, field

# ---------------------------------------------------------------------------
# What the firmware should offer (Stages 0-6). A missing one is a failure.
# ---------------------------------------------------------------------------
EXPECTED_COMMANDS = [
    "hello", "ping", "help", "sys.info", "led.set", "sys.restart", "console.events",
    "hotspot.status", "hotspot.setpass", "hotspot.resetpass",
    "wifi.scan", "wifi.scan.last",
    "sniff.start", "sniff.stop", "sniff.status",
    "devices.list", "devices.ap", "devices.clear",
    "names.set", "names.list", "hunt.start", "hunt.stop", "hunt.status",
    "monitor.start", "monitor.stop", "monitor.boot", "monitor.status", "monitor.alerts",
    "monitor.ack", "monitor.dismiss", "monitor.clear", "monitor.test", "monitor.trace",
    "trust.add", "trust.remove", "trust.list",
    "demo.set", "demo.status",
    "ble.start", "ble.stop", "ble.status", "ble.list", "ble.clear",
]
OUT_OF_SCOPE = ["wifi.deauth", "wifi.disassoc", "rf.jam", "wifi.evil_twin", "wifi.captive_portal",
                "wifi.handshake", "wifi.pmkid"]
# The demo world (src/core/recon/demo.cpp). Names only; addresses are random.
DEMO_APS = {
    "Lab-Net": {"sec": "WPA2/3", "ch": 6, "pmf": "optional", "phy": ["n", "ax"]},
    "Pixel Cafe": {"sec": "WPA2", "ch": 1},
    "Pixel Cafe Guest": {"sec": "open", "ch": 1},
    "Neon Arcade": {"sec": "WPA2", "ch": 11, "wps": True},
    "SynthShop-Staff": {"sec": "Enterprise", "ch": 11, "pmf": "required"},
    "Grid Office": {"sec": "WPA3", "ch": 3, "pmf": "required"},
    "VHS Rentals": {"sec": "WEP", "ch": 9},
    "Sunset Diner": {"sec": "WPA", "ch": 4, "wps": True},
    "Cassette Lounge": {"sec": "WPA2", "ch": 8},
    "Library Public": {"sec": "open", "ch": 13},
}
DEMO_BLE_KINDS = ["fastpair", "apple", "microsoft", "ibeacon", "eddystone", "findmy", "smarttag", "dult", "named"]


# ---------------------------------------------------------------------------
# Transports
# ---------------------------------------------------------------------------
class Transport:
    def __init__(self):
        self.inbox: "queue.Queue[dict]" = queue.Queue()
        self.closed = False

    def send_line(self, text: str) -> None:
        raise NotImplementedError

    def close(self) -> None:
        self.closed = True


class SerialTransport(Transport):
    """The serial console: '<< ' = response, '<* ' = event (console.events on)."""

    def __init__(self, port: str):
        super().__init__()
        try:
            import serial  # pyserial
        except ImportError:
            sys.exit("pyserial is missing: run this with PlatformIO's Python "
                     "(%USERPROFILE%\\.platformio\\penv\\Scripts\\python.exe) or pip install pyserial")
        s = serial.Serial()
        s.port, s.baudrate, s.timeout = port, 115200, 0.2
        s.dtr = False  # opening the port must not reset the board
        s.rts = False
        s.open()
        self.ser = s
        self.lock = threading.Lock()
        threading.Thread(target=self._reader, daemon=True).start()

    def _reader(self):
        buf = b""
        while not self.closed:
            try:
                chunk = self.ser.read(4096)
            except Exception:
                break
            buf += chunk
            while b"\n" in buf:
                line, buf = buf.split(b"\n", 1)
                text = line.decode("utf-8", "replace").strip()
                if text.startswith("<< ") or text.startswith("<* "):
                    try:
                        self.inbox.put(json.loads(text[3:]))
                    except ValueError:
                        pass  # a line cut by log output; the check will time out and say so

    def send_line(self, text: str) -> None:
        with self.lock:
            self.ser.write(text.encode() + b"\n")
            self.ser.flush()

    def close(self):
        super().close()
        self.ser.close()


class WebSocketTransport(Transport):
    """A minimal RFC 6455 client (standard library only)."""

    def __init__(self, host: str, path: str = "/ws"):
        super().__init__()
        # The board wants its page token on the live link (src/core/web_guard.h).
        conn = http.client.HTTPConnection(host, 80, timeout=10)
        conn.request("GET", "/t")
        token = conn.getresponse().read().decode().strip()
        conn.close()
        self.sock = socket.create_connection((host, 80), timeout=10)
        key = base64.b64encode(os.urandom(16)).decode()
        self.sock.sendall((f"GET {path}?t={token} HTTP/1.1\r\nHost: {host}\r\nUpgrade: websocket\r\n"
                           f"Connection: Upgrade\r\nSec-WebSocket-Key: {key}\r\n"
                           "Sec-WebSocket-Version: 13\r\n\r\n").encode())
        head = b""
        while b"\r\n\r\n" not in head:
            head += self.sock.recv(1)
        if b" 101 " not in head.split(b"\r\n")[0]:
            raise ConnectionError("WebSocket upgrade refused: " + head.split(b"\r\n")[0].decode())
        self.sock.settimeout(None)
        self.lock = threading.Lock()
        threading.Thread(target=self._reader, daemon=True).start()

    def _recv(self, n: int) -> bytes:
        b = b""
        while len(b) < n:
            c = self.sock.recv(n - len(b))
            if not c:
                raise ConnectionError("closed")
            b += c
        return b

    def _reader(self):
        message = b""
        while not self.closed:
            try:
                h1, h2 = self._recv(2)
                n = h2 & 0x7F
                if n == 126:
                    n = struct.unpack(">H", self._recv(2))[0]
                elif n == 127:
                    n = struct.unpack(">Q", self._recv(8))[0]
                mask = self._recv(4) if h2 & 0x80 else None
                data = self._recv(n)
                if mask:
                    data = bytes(b ^ mask[i % 4] for i, b in enumerate(data))
                op = h1 & 0x0F
                if op == 9:  # ping -> pong
                    self._frame(10, data)
                elif op == 8:
                    break
                elif op in (0, 1):
                    message += data
                    if h1 & 0x80:
                        try:
                            self.inbox.put(json.loads(message.decode("utf-8")))
                        except ValueError:
                            pass
                        message = b""
            except Exception:
                break
        self.closed = True

    def _frame(self, op: int, payload: bytes):
        mask = os.urandom(4)
        n = len(payload)
        head = bytes([0x80 | op])
        if n < 126:
            head += bytes([0x80 | n])
        elif n < 65536:
            head += bytes([0x80 | 126]) + struct.pack(">H", n)
        else:
            head += bytes([0x80 | 127]) + struct.pack(">Q", n)
        body = bytes(b ^ mask[i % 4] for i, b in enumerate(payload))
        with self.lock:
            self.sock.sendall(head + mask + body)

    def send_line(self, text: str) -> None:
        self._frame(1, text.encode())

    def close(self):
        super().close()
        try:
            self._frame(8, b"")
            self.sock.close()
        except OSError:
            pass


# ---------------------------------------------------------------------------
# Client: requests with matching ids, plus a log of every event seen
# ---------------------------------------------------------------------------
@dataclass
class Event:
    t: float
    name: str
    data: dict


class Board:
    def __init__(self, transport: Transport):
        self.tr = transport
        self.next_id = 1000
        self.events: list[Event] = []
        self.pending: dict[int, dict] = {}
        self.lock = threading.Lock()
        threading.Thread(target=self._pump, daemon=True).start()

    def _pump(self):
        while True:
            msg = self.tr.inbox.get()
            with self.lock:
                if msg.get("type") == "res":
                    self.pending[msg.get("id")] = msg
                elif msg.get("type") == "evt":
                    self.events.append(Event(time.time(), msg.get("event", ""), msg.get("data") or {}))

    def raw(self, text: str) -> None:
        self.tr.send_line(text)

    def call(self, command: str, params: dict | None = None, timeout: float = 6.0) -> dict:
        """Returns the response message ({ok, data|error}); {ok: False, error: 'timeout'} if none."""
        self.next_id += 1
        rid = self.next_id
        self.tr.send_line(json.dumps({"id": rid, "command": command, "params": params or {}}))
        end = time.time() + timeout
        while time.time() < end:
            with self.lock:
                if rid in self.pending:
                    return self.pending.pop(rid)
            time.sleep(0.02)
        return {"ok": False, "error": "timeout (no response)"}

    def data(self, command: str, params: dict | None = None, timeout: float = 6.0) -> dict:
        r = self.call(command, params, timeout)
        if not r.get("ok"):
            raise CheckError(f"{command} failed: {r.get('error')}")
        return r.get("data") or {}

    def wait_event(self, name: str, since: float, pred=lambda d: True, timeout: float = 5.0) -> Event | None:
        end = time.time() + timeout
        while time.time() < end:
            with self.lock:
                for e in self.events:
                    if e.t >= since and e.name == name and pred(e.data):
                        return e
            time.sleep(0.05)
        return None

    def count_events(self, name: str, since: float) -> int:
        with self.lock:
            return sum(1 for e in self.events if e.t >= since and e.name == name)


class CheckError(Exception):
    pass


# ---------------------------------------------------------------------------
# Result bookkeeping
# ---------------------------------------------------------------------------
@dataclass
class Result:
    section: str
    name: str
    status: str  # PASS / FAIL / SKIP
    detail: str = ""


@dataclass
class Run:
    results: list[Result] = field(default_factory=list)
    section: str = ""

    def start(self, section: str):
        self.section = section
        print(f"\n== {section}")

    def record(self, name: str, status: str, detail: str = ""):
        self.results.append(Result(self.section, name, status, detail))
        line = f"  {status:4}  {name}"
        if detail and status != "PASS":
            line += f"\n        {detail}"
        print(line, flush=True)

    def check(self, name: str, fn):
        """fn() returns None/True for pass, a string (reason) or False for fail."""
        try:
            out = fn()
        except CheckError as e:
            self.record(name, "FAIL", str(e))
            return False
        except Exception as e:  # a crash in a check is a failure, not an abort
            self.record(name, "FAIL", f"{type(e).__name__}: {e}")
            return False
        if out is None or out is True:
            self.record(name, "PASS")
            return True
        self.record(name, "FAIL", out if isinstance(out, str) else "")
        return False

    def skip(self, name: str, why: str):
        self.record(name, "SKIP", why)


def expect(cond: bool, why: str) -> None:
    if not cond:
        raise CheckError(why)


def devices_list(b: "Board", params: dict | None = None) -> dict:
    """devices.list, following its pages ({from: next}) like the phone does."""
    params = dict(params or {})
    d = b.data("devices.list", params)
    while d.get("next") is not None:
        more = b.data("devices.list", {**params, "from": d["next"]})
        d["aps"] = d.get("aps", []) + more.get("aps", [])
        d["clients"] = d.get("clients", []) + more.get("clients", [])
        d["next"] = more.get("next")
    d.pop("next", None)
    return d


def locally_administered(mac: str) -> bool:
    return bool(int(mac.split(":")[0], 16) & 0x02)


# ---------------------------------------------------------------------------
# The test plan, in order. Section names match docs/testing.md.
# ---------------------------------------------------------------------------
def run_all(b: Board, run: Run, over_wifi: bool, host: str, quick: bool) -> None:
    t0 = time.time()

    # -- Stage 0-1: control channel -------------------------------------------
    run.start("Stage 0-1: control channel")
    hello = {}

    def c_hello():
        nonlocal hello
        hello = b.data("hello")
        board = hello.get("board", {})
        expect(board.get("name") == "DeadPixel", f"board name {board.get('name')!r}")
        expect(board.get("version"), "no version")
        expect(board.get("target") in ("headless", "cyd28"), f"target {board.get('target')!r}")
        expect(board.get("flash_kb") == 4096, f"flash {board.get('flash_kb')} KB")
    run.check("hello: board facts (name, version, target, 4 MB flash)", c_hello)

    def c_commands():
        names = {c["name"] for c in b.data("help").get("commands", [])}
        missing = [c for c in EXPECTED_COMMANDS if c not in names]
        expect(not missing, f"missing commands: {missing}")
    run.check(f"all {len(EXPECTED_COMMANDS)} Stage 0-6 commands are registered", c_commands)

    def c_out_of_scope():
        names = {c["name"] for c in b.data("help").get("commands", [])}
        expect(not (names & set(OUT_OF_SCOPE)), f"registered: {names & set(OUT_OF_SCOPE)}")
        for cmd in OUT_OF_SCOPE:
            r = b.call(cmd)
            expect(not r.get("ok") and "passive-only" in (r.get("error") or ""),
                   f"{cmd} -> {r.get('error')!r}")
    run.check("attack commands are refused as 'passive-only'", c_out_of_scope)

    def c_errors():
        r = b.call("no.such.command")
        expect(not r.get("ok") and r.get("error") == "unknown command", f"unknown -> {r}")
        since = time.time()
        b.raw("{this is not json")
        end = time.time() + 4
        got = False
        while time.time() < end and not got:
            with b.lock:
                got = None in b.pending and b.pending[None].get("error") == "bad JSON"
                if got:
                    b.pending.pop(None)
            time.sleep(0.05)
        expect(got, "no 'bad JSON' response to malformed input")
        r = b.call("led.set", {"pattern": "disco"})
        expect(not r.get("ok"), "led.set accepted a bad pattern")
    run.check("bad input gets a clear error (unknown command, bad JSON, bad params)", c_errors)

    def c_ping():
        d = b.data("ping", {"x": 42})
        expect(d.get("pong") is True and d.get("echo", {}).get("x") == 42, f"ping -> {d}")
    run.check("ping echoes its params", c_ping)

    def c_sysinfo():
        d = b.data("sys.info")
        expect(d.get("heap_free", 0) > 20000, f"free heap {d.get('heap_free')} bytes")
        expect("uptime_s" in d and "reset_reason" in d, "missing uptime/reset_reason")
    run.check("sys.info: uptime, reset reason, free heap > 20 KB", c_sysinfo)

    # Only reads and refuses: never saves a password, so the board keeps
    # whatever the owner set.
    def c_hotspot():
        d = b.data("hotspot.status")
        expect(isinstance(d.get("default_pass"), bool), f"hotspot.status -> {d}")
        expect(str(d.get("ssid", "")).startswith("DeadPixel-"), f"ssid {d.get('ssid')}")
        expect(not any("pass" == k or "password" == k for k in d), "hotspot.status sends a password")
        expect(isinstance(b.data("hello").get("board", {}).get("default_pass"), bool), "hello lacks default_pass")
        for bad in ({}, {"pass": "short"}, {"pass": "deadpixel"}, {"pass": "x" * 64}):
            r = b.call("hotspot.setpass", bad)
            expect(r.get("ok") is False, f"hotspot.setpass {bad} accepted")
    run.check("hotspot password: status, default flag, bad passwords refused", c_hotspot)

    if over_wifi:
        def c_telemetry():
            e = b.wait_event("telemetry", time.time() - 0.1, timeout=5)
            expect(e is not None, "no telemetry event in 5 s")
            for k in ("heap_free", "uptime_s", "clients", "alert_unread", "alert_newest", "demo", "led"):
                expect(k in e.data, f"telemetry lacks {k}")
        run.check("telemetry every 2 s with alert counters", c_telemetry)

        def c_http():
            def get(path):
                # Like a browser: accept gzip and unpack it. Text files are
                # stored gzipped on the board (tools/gzip_ui.py).
                c = http.client.HTTPConnection(host, 80, timeout=10)
                c.request("GET", path, headers={"Accept-Encoding": "gzip"})
                r = c.getresponse()
                body = r.read()
                if r.getheader("Content-Encoding") == "gzip":
                    body = gzip.decompress(body)
                    gzipped.add(path)
                return r.status, body
            gzipped = set()
            s, body = get("/")
            expect(s == 200 and b"DeadPixel" in body, f"/ -> {s}")
            for p in ("/app.js", "/manifest.json", "/img/mark.svg", "/fonts/orbitron-800.woff2"):
                s, body = get(p)
                expect(s == 200 and body, f"{p} -> {s}")
            s, body = get("/learn.json")
            expect(s == 200 and len(json.loads(body)["entries"]) >= 50, "learn.json")
            s, _ = get("/no-such-page")
            expect(s == 404, f"missing page -> {s}")
            want = {"/", "/app.js", "/manifest.json", "/img/mark.svg", "/learn.json"}
            expect(want <= gzipped, f"sent without gzip: {sorted(want - gzipped)}")
        run.check("web server serves the phone UI from LittleFS (and 404s)", c_http)
    else:
        run.skip("telemetry stream", "serial console doesn't echo telemetry; run with --ws")
        run.skip("web pages over HTTP", "needs the hotspot; run with --ws")

    # Remember how the board was, to put it back at the end.
    initial = {
        "demo": b.data("demo.status"),
        "monitor": b.data("monitor.status"),
        "sniff": b.data("sniff.status"),
        "ble": b.data("ble.status"),
    }
    run._initial = initial  # so restore() runs even if a later step aborts

    # -- Demo mode ---------------------------------------------------------------
    run.start("Demo mode")
    if initial["monitor"].get("armed"):
        b.data("monitor.stop")
    b.call("hunt.stop")
    real_mac = None

    def c_demo_on():
        nonlocal real_mac
        if initial["demo"].get("on"):
            b.data("demo.set", {"on": False})
        real_mac = b.data("sys.info").get("mac", "")
        since = time.time()
        d = b.data("demo.set", {"on": True, "scenes": True})
        expect(d.get("on") is True and d.get("scenes") is True, f"demo.set -> {d}")
        expect(d.get("clock_s") == 0, f"demo clock should restart at 0, got {d.get('clock_s')}")
        expect(b.wait_event("demo.state", since, lambda x: x.get("on") is True), "no demo.state event")
    run.check("demo.set on: fresh made-up world, clock at 0, demo.state event", c_demo_on)

    def c_demo_mac():
        info = b.data("sys.info")
        mac = info.get("mac", "")
        expect(info.get("demo") is True, "sys.info demo flag not set")
        expect(mac and mac != real_mac, "board MAC not replaced in demo mode")
        expect(locally_administered(mac), "demo board MAC is not locally administered")
    run.check("board's real MAC is hidden (made-up, locally administered)", c_demo_mac)

    def c_demo_lists_empty():
        d = devices_list(b)
        expect(not d.get("aps") and not d.get("clients"), "device list not cleared on switch")
        a = b.data("monitor.alerts")
        expect(not a.get("alerts"), "alerts not cleared on switch")
    run.check("switching clears devices and alerts (real and made-up never mix)", c_demo_lists_empty)

    # -- Stage 2: scanner ----------------------------------------------------------
    run.start("Stage 2: WiFi scan")

    def c_scan_passive():
        since = time.time()
        d = b.data("wifi.scan")
        expect(d.get("passive") is True, "wifi.scan without params must be passive")
        r = b.call("wifi.scan")
        expect(not r.get("ok") and "already" in (r.get("error") or ""), "second scan not refused")
        e = b.wait_event("wifi.scan.result", since, timeout=10)
        expect(e is not None, "no wifi.scan.result within 10 s")
        expect("aps" not in e.data, "the result event should be a summary (networks come in pages)")
        # The networks come 16 per wifi.scan.last reply: {from: next} until no "next".
        first = b.data("wifi.scan.last")
        aps, page = list(first.get("aps", [])), first
        expect(len(aps) <= 16, f"first page has {len(aps)} networks (max 16)")
        while "next" in page:
            page = b.data("wifi.scan.last", {"from": page["next"]})
            expect(page.get("scan_id") == first.get("scan_id"), "pages of one scan must share scan_id")
            aps += page.get("aps", [])
        expect(len(aps) == first.get("count"), f"pages gave {len(aps)} networks, count says {first.get('count')}")
        rssi = [a.get("rssi", 0) for a in aps]
        expect(rssi == sorted(rssi, reverse=True), "networks should come strongest first")
        names = {a.get("ssid") for a in aps}
        expect(len(aps) >= 10, f"only {len(aps)} networks")
        expect({"Lab-Net", "Pixel Cafe", "Neon Arcade"} <= names, f"demo networks missing: {sorted(names)}")
        expect(any(a.get("hidden") for a in aps), "hidden network not listed")
        expect(len(e.data.get("channels", [])) == 13, "channel occupancy should list 13 channels")
        expect(e.data.get("passive") is True, "result not marked passive")
    run.check("wifi.scan defaults to PASSIVE; results + channel occupancy", c_scan_passive)

    def c_scan_active_optin():
        since = time.time()
        d = b.data("wifi.scan", {"passive": False, "dwell_ms": 120})
        expect(d.get("passive") is False, "opt-in active flag not honoured")
        e = b.wait_event("wifi.scan.result", since, timeout=10)
        expect(e is not None, "no result")
        last = b.data("wifi.scan.last")
        expect(last.get("passive") is False and last.get("count", 0) >= 10, "wifi.scan.last mismatch")
    run.check("active scan is an explicit opt-in (demo: radio still silent)", c_scan_active_optin)

    # -- Stage 3: sniffer -----------------------------------------------------------
    run.start("Stage 3: sniffer + packet monitor")
    sniff_t0 = time.time()

    def c_sniff_start():
        d = b.data("sniff.start", {"mode": "sweep"})
        expect(d.get("running") is True and d.get("mode") == "sweep", f"sniff.start -> {d}")
        e = b.wait_event("sniff.stats", sniff_t0, lambda x: x.get("pps", 0) > 0, timeout=6)
        expect(e is not None, "no sniff.stats with traffic within 6 s")
        expect(len(e.data.get("channels", [])) == 13, "stats should cover 13 channels")
    run.check("sniff.start sweep: live sniff.stats with traffic per channel", c_sniff_start)

    def c_ble_start():
        d = b.data("ble.start")
        expect(d.get("running") is True and d.get("demo") is True, f"ble.start -> {d}")
        expect(d.get("passive") is True, "BLE scan must report passive")
    run.check("ble.start (demo): running, passive", c_ble_start)
    ble_t0 = time.time()

    # -- Stage 4a: devices --------------------------------------------------------------
    run.start("Stage 4a: device table + beacon inspector")
    devs = {}

    def poll_devices(cond, timeout):
        nonlocal devs
        end = time.time() + timeout
        while True:
            devs = devices_list(b)
            if cond(devs) or time.time() > end:
                return cond(devs)
            time.sleep(2)

    def by_ssid(aps=None):
        # One entry per name: the radio heard FIRST. Scene radios (evil twin,
        # rogue AP) copy a name later, so this always picks the original.
        out = {}
        for a in (devs.get("aps", []) if aps is None else aps):
            n = a.get("ssid")
            if n not in out or a.get("first", 0) < out[n].get("first", 0):
                out[n] = a
        return out

    def c_devices():
        ok = poll_devices(lambda d: set(DEMO_APS) <= {a.get("ssid") for a in d.get("aps", [])}, 30)
        expect(ok, f"networks heard: {sorted(by_ssid())}")
    run.check("all 10 named demo networks appear in the device table", c_devices)

    def c_security():
        aps, bad = by_ssid(), []
        for name, want in DEMO_APS.items():
            a = aps.get(name)
            if a and want["sec"] not in a.get("sec", []):
                bad.append(f"{name}: {a.get('sec')} (expected {want['sec']})")
            if a and a.get("ch") != want["ch"]:
                bad.append(f"{name}: ch {a.get('ch')} (expected {want['ch']})")
        expect(not bad, "; ".join(bad))
    run.check("security labels and channels match the demo world", c_security)

    def c_inspector():
        aps, bad = by_ssid(), []
        for name, want in DEMO_APS.items():
            if name not in aps:
                continue
            d = b.data("devices.ap", {"bssid": aps[name]["bssid"]})
            if "pmf" in want and d.get("pmf") != want["pmf"]:
                bad.append(f"{name} pmf {d.get('pmf')}")
            if d.get("wps") != want.get("wps", False):
                bad.append(f"{name} wps {d.get('wps')}")
            for p in want.get("phy", []):
                if p not in d.get("phy", []):
                    bad.append(f"{name} phy lacks {p}")
            if d.get("interval_ms") != 102:
                bad.append(f"{name} interval {d.get('interval_ms')}")
        r = b.call("devices.ap", {"bssid": "zz"})
        if r.get("ok"):
            bad.append("bad bssid accepted")
        expect(not bad, "; ".join(bad))
    run.check("beacon inspector: PMF, WPS, 802.11 modes, interval", c_inspector)

    def c_clients():
        ok = poll_devices(lambda d: sum(1 for c in d.get("clients", []) if c.get("bssid")) >= 5 and
                          any(c.get("probed") for c in d.get("clients", [])), 40)
        cl = devs.get("clients", [])
        expect(ok, f"{len(cl)} clients, {sum(1 for c in cl if c.get('bssid'))} linked, "
                   f"probing: {[c.get('probed') for c in cl if c.get('probed')]}")
        lab = by_ssid().get("Lab-Net", {})
        expect(lab.get("clients", 0) >= 3, f"Lab-Net should have 3+ clients, has {lab.get('clients')}")
        expect(all(locally_administered(c["mac"]) for c in cl), "a demo client has a real-looking MAC")
    run.check("client map + probe sniffer (linked clients, probed names)", c_clients)

    def c_since():
        now = devs.get("now", 0)
        time.sleep(1.5)
        d = devices_list(b, {"since": now})
        expect(len(d.get("aps", [])) <= len(devs.get("aps", [])), "since filter returned more")
        expect(all(a.get("last", 0) > now for a in d.get("aps", [])), "since returned old entries")
    run.check("devices.list {since} returns only what changed", c_since)

    # -- Stage 4b: nicknames, Hunt ----------------------------------------------------------
    run.start("Stage 4b: nicknames + Hunt mode")

    def c_names():
        names = {n["name"] for n in b.data("names.list").get("names", [])}
        expect({"Lab router", "Teacher's laptop", "Projector"} <= names, f"demo nicknames: {names}")
        cafe = by_ssid().get("Pixel Cafe", {}).get("bssid")
        expect(cafe, "Pixel Cafe not heard")
        since = time.time()
        d = b.data("names.set", {"mac": cafe, "name": "   Corner cafe router with a long name  "})
        expect(d.get("name") == "Corner cafe router with "[:24], f"trim/cut -> {d.get('name')!r}")
        expect(b.wait_event("names.changed", since), "no names.changed event")
        b.data("names.set", {"mac": cafe, "name": ""})
        names = {n["mac"] for n in b.data("names.list").get("names", [])}
        expect(cafe not in names, "empty name did not remove the nickname")
        expect(not b.call("names.set", {"mac": "nope", "name": "x"}).get("ok"), "bad mac accepted")
    run.check("nicknames: demo list, trim + 24-char cut, remove, event", c_names)

    def c_hunt_errors():
        expect(not b.call("hunt.start", {"mac": "bad"}).get("ok"), "bad mac accepted")
        r = b.call("hunt.start", {"mac": "02:00:00:00:00:01"})
        expect(not r.get("ok"), "unknown device accepted")
    run.check("hunt.start refuses bad or never-heard addresses", c_hunt_errors)

    # -- Stage 5 + demo scenes -----------------------------------------------------------------
    run.start("Stage 5: detectors on the demo timeline")

    def c_monitor_on():
        d = b.data("monitor.start")
        expect(d.get("armed") is True and d.get("listening") is True, f"monitor.start -> {d}")
        r = b.call("sniff.stop")
        expect(not r.get("ok") and "monitor mode" in (r.get("error") or ""), "sniff.stop not refused while armed")
    run.check("monitor mode on: listener kept running, sniff.stop refused", c_monitor_on)

    def demo_clock() -> int:
        return b.data("demo.status").get("clock_s", 0)

    def wait_clock(target: int, label: str) -> None:
        last_print = 0
        while True:
            c = demo_clock()
            if c >= target:
                return
            if time.time() - last_print > 20:
                print(f"        ... waiting for {label} (demo clock {c} s of {target} s)", flush=True)
                last_print = time.time()
            time.sleep(min(5, max(1, target - c)))

    def alerts_of(kind: str) -> list[dict]:
        return [a for a in b.data("monitor.alerts").get("alerts", []) if a.get("kind") == kind]

    def wait_alert(kind: str, timeout: float) -> list[dict]:
        end = time.time() + timeout
        while time.time() < end:
            found = alerts_of(kind)
            if found:
                return found
            time.sleep(1)
        return alerts_of(kind)

    wait_clock(28, "hidden-network reveal at 25 s")

    def c_reveal():
        lst = devices_list(b).get("aps", [])
        hidden = [a for a in lst if a.get("hidden")]
        expect(hidden, "no hidden network in the table")
        expect(any(a.get("ssid") == "Backstage" and a.get("revealed") == "probe response" for a in hidden),
               f"hidden network not revealed: {hidden}")
        expect(b.wait_event("devices.reveal", sniff_t0, lambda d: d.get("ssid") == "Backstage", 1),
               "no devices.reveal event")
    run.check("hidden SSID reveal (scene at 25 s): 'Backstage' via probe response", c_reveal)

    def c_ble():
        devices, frm = [], 0
        for _ in range(8):
            page = b.data("ble.list", {"from": frm})
            devices += page.get("devices", [])
            if "next" not in page:
                break
            frm = page["next"]
        kinds = {d.get("kind") for d in devices}
        missing = [k for k in DEMO_BLE_KINDS if k not in kinds]
        expect(len(devices) >= 9, f"only {len(devices)} BLE devices")
        expect(not missing, f"BLE kinds missing: {missing}")
        sep = [d for d in devices if d.get("tracker") == "separated"]
        expect(sep and sep[0].get("kind") == "findmy", f"separated trackers: {sep}")
        types = {d.get("at") for d in devices}
        expect({"random_static", "resolvable", "non_resolvable"} <= types, f"address types: {types}")
        st = b.data("ble.status")
        expect(st.get("trackers", 0) >= 4 and st.get("separated", 0) >= 1, f"ble.status {st}")
        expect(st.get("follow_min") == 2, f"demo tracker alert time should be 2 min, got {st.get('follow_min')}")
    run.check("BLE scan (Stage 6): device kinds, trackers, address types", c_ble)

    wait_clock(44, "evil-twin scene at 40 s")

    def c_twin():
        found = wait_alert("evil_twin", 10)
        expect(found, "no evil_twin alert")
        a = found[0]
        expect(a.get("ssid") == "Neon Arcade" and a.get("sev") == "high", f"evil_twin alert: {a}")
        expect("open copy of a WPA2 network" in a.get("note", ""), f"note: {a.get('note')}")
        expect(not a.get("note", "").startswith("DEMO"), "scene alert should come from the real detector")
        expect(b.wait_event("monitor.alert", sniff_t0, lambda d: d.get("kind") == "evil_twin", 1),
               "no monitor.alert event")
    run.check("evil twin (scene 40-130 s): open copy of 'Neon Arcade'", c_twin)

    wait_clock(84, "deauth scene at 75-80 s")

    def c_deauth():
        found = wait_alert("deauth_flood", 10)
        expect(found, "no deauth_flood alert")
        a = found[0]
        expect(a.get("ssid") == "Pixel Cafe" and a.get("sev") == "high", f"deauth alert: {a}")
        expect(a.get("count", 0) >= 6, f"count {a.get('count')}")
        expect("sent to every device" in a.get("note", ""), f"note: {a.get('note')}")
    run.check("deauth flood (scene 75-80 s): 'Pixel Cafe', broadcast", c_deauth)

    if over_wifi:
        def c_tel_alerts():
            e = b.wait_event("telemetry", time.time(), timeout=5)
            expect(e and e.data.get("alert_unread", 0) >= 2 and e.data.get("alert_newest", 0) > 0,
                   f"telemetry: {e.data if e else None}")
        run.check("telemetry counts unread alerts (missed-alert safety net)", c_tel_alerts)

    if quick:
        run.skip("rogue AP scene (150-240 s)", "--quick")
        run.skip("karma scene (265 s)", "--quick")
        run.skip("tracker alert (2 min in demo)", "--quick")
    else:
        wait_clock(156, "rogue-AP scene at 150 s")

        def c_rogue():
            found = wait_alert("rogue_ap", 10)
            expect(found, "no rogue_ap alert")
            a = found[0]
            expect(a.get("ssid") == "Lab-Net" and a.get("sev") == "warn", f"rogue alert: {a}")
        run.check("rogue AP (scene 150-240 s): untrusted 'Lab-Net' radio", c_rogue)

        def c_tracker():
            remaining = 160 - (time.time() - ble_t0)
            found = wait_alert("tracker", max(10, remaining))
            expect(found, "no tracker alert ~2.5 min after BLE start")
            a = found[0]
            expect(a.get("sev") == "warn" and "ch" not in a, f"tracker alert: {a}")
            expect("Find My" in a.get("ssid", ""), f"tracker label: {a.get('ssid')}")
        run.check("tracker alert (BLE, separated Find My tag with you 2 min)", c_tracker)

        wait_clock(272, "karma scene at 265-271 s")

        def c_karma():
            found = wait_alert("karma", 10)
            expect(found, "no karma alert")
            note = found[0].get("note", "")
            for n in ("Airport_Free", "Hotel Lobby", "Pixel Cafe Guest"):
                expect(n in note, f"karma note lacks {n}: {note}")
        run.check("karma (scene 265 s): one radio answering as 3 names", c_karma)

    # -- Hunt mode (after the scenes: it parks the listener on one channel) -------------
    run.start("Stage 4b: Hunt mode")

    def c_hunt():
        lab = by_ssid(devices_list(b).get("aps", [])).get("Lab-Net")
        expect(lab, "Lab-Net not in table")
        since = time.time()
        d = b.data("hunt.start", {"mac": lab["bssid"]})
        expect(d.get("active") is True and d.get("ch") == 6 and d.get("ap") is True, f"hunt.start -> {d}")
        s = b.data("sniff.status")
        expect(s.get("mode") == "channel" and s.get("channel") == 6, f"sniffer not parked: {s}")
        time.sleep(3)
        n = b.count_events("hunt.rssi", since)
        heard = b.wait_event("hunt.rssi", since, lambda x: "rssi" in x, 1)
        expect(n >= 8, f"only {n} hunt.rssi events in 3 s (expected ~12)")
        expect(heard, "hunt.rssi never carried a signal reading")
        b.data("hunt.stop")
        s = b.data("sniff.status")
        expect(s.get("running") and s.get("mode") == "sweep", f"sniffer not restored: {s}")
    run.check("hunt Lab-Net: parks on ch 6, 4 readings/s, restores sweep", c_hunt)

    # -- Alert handling + demo alerts -------------------------------------------------------
    run.start("Stage 5: alert handling")

    def c_ack():
        st = b.data("monitor.ack")
        expect(st.get("unread") == 0, f"unread after ack: {st.get('unread')}")
    run.check("monitor.ack marks every alert read", c_ack)

    def c_dismiss():
        lst = b.data("monitor.alerts").get("alerts", [])
        expect(lst, "no alerts to dismiss")
        victim = lst[0]["id"]
        b.data("monitor.dismiss", {"id": victim})
        ids = [a["id"] for a in b.data("monitor.alerts").get("alerts", [])]
        expect(victim not in ids, "dismissed alert still listed")
    run.check("monitor.dismiss hides one alert", c_dismiss)

    def c_test_alerts():
        for kind in ("deauth_flood", "evil_twin", "rogue_ap", "hotspot_clone", "karma"):
            since = time.time()
            b.data("monitor.test", {"kind": kind})
            e = b.wait_event("monitor.alert", since, lambda d: d.get("kind") == kind and not d.get("update"), 3)
            expect(e, f"no new monitor.alert for monitor.test {kind}")
            expect(e.data.get("note", "").startswith("DEMO, not real"), f"{kind} demo alert not labelled")
            expect(e.data.get("learn") == f"find_{kind}", f"{kind} learn key {e.data.get('learn')}")
        expect(not b.call("monitor.test", {"kind": "jam"}).get("ok"), "bad kind accepted")
    run.check("monitor.test: 5 labelled demo alerts with explain keys", c_test_alerts)

    def c_clear():
        st = b.data("monitor.clear")
        expect(st.get("total") == 0, f"total after clear: {st.get('total')}")
        expect(not b.data("monitor.alerts").get("alerts"), "alerts still listed")
    run.check("monitor.clear hides everything", c_clear)

    def c_boot_flag():
        r = b.call("monitor.boot", {})
        expect(not r.get("ok"), "monitor.boot without 'on' accepted")
        st = b.data("monitor.status")
        expect(st.get("deauth_burst") == 6 and st.get("deauth_limit") == 12 and st.get("deauth_window_s") == 15,
               f"thresholds: {st}")
    run.check("monitor.status reports the deauth thresholds (6/1 s, 12/15 s)", c_boot_flag)

    def c_heap():
        d = b.data("sys.info")
        expect(d.get("heap_free", 0) > 20000, f"free heap {d.get('heap_free')} with WiFi+BLE+monitor running")
        expect(d.get("heap_min", 0) > 10000, f"lowest free heap since boot {d.get('heap_min')}")
    run.check("memory: free heap > 20 KB with everything running", c_heap)

    # -- Radio arbiter (src/core/radio.*): who gets the WiFi radio ----------------
    # Runs with the sniffer sweeping, BLE on and monitor mode armed (left so by
    # the sections above). Every "no" must be a sentence the phone can show.
    run.start("Radio arbiter: who gets the radio")

    def holder() -> str:
        return b.data("radio.status").get("holder", "?")

    def refused(r: dict, words: str) -> None:
        err = r.get("error") or ""
        expect(not r.get("ok"), f"expected a refusal, got ok: {r.get('data')}")
        expect(words.lower() in err.lower(), f"refusal '{err}' should mention '{words}'")
        expect(len(err) > 12 and err[0].isalpha() and " " in err, f"refusal '{err}' is not a readable sentence")

    def wait_holder(want: str, timeout: float = 8.0) -> str:
        end, h = time.time() + timeout, ""
        while time.time() < end:
            h = holder()
            if h == want:
                return h
            time.sleep(0.3)
        return h

    def ensure_listening():
        st = b.data("sniff.status")
        if not st.get("running"):
            b.data("sniff.start", {"mode": "sweep"})

    def c_arb_status():
        ensure_listening()
        if not b.data("monitor.status").get("armed"):
            b.data("monitor.start")
        d = b.data("radio.status")
        expect(d.get("holder") == "listen", f"holder {d.get('holder')} while the sweep runs")
        expect(d.get("lendable") is True, "monitor mode armed: the sweep should be lendable to a scan")
        expect(1 <= d.get("home", 0) <= 13, f"home channel {d.get('home')}")
    run.check("radio.status: listen holds the radio, lendable while monitor mode is armed", c_arb_status)

    def c_arb_scan_borrows():
        since = time.time()
        b.data("wifi.scan")
        expect(holder() == "scan", "a scan should hold the radio while it runs")
        refused(b.call("sniff.start", {"mode": "sweep"}), "scan")
        lab = by_ssid(devices_list(b).get("aps", [])).get("Lab-Net")
        if lab:
            refused(b.call("hunt.start", {"mac": lab["bssid"]}), "scan")
        refused(b.call("wifi.scan"), "already")
        expect(b.wait_event("wifi.scan.result", since, timeout=12), "scan never finished")
        h = wait_holder("listen")
        expect(h == "listen", f"monitor mode did not take the radio back after the scan (holder {h})")
    run.check("scan borrows the sweep from monitor mode; Listen/Hunt refused meanwhile; sweep resumes", c_arb_scan_borrows)

    def c_arb_scan_needs_stop():
        b.data("monitor.stop")
        ensure_listening()
        try:
            refused(b.call("wifi.scan"), "packet monitor")
            expect(holder() == "listen", "a refused scan must not change the holder")
        finally:
            b.data("monitor.start")
    run.check("without monitor mode, a scan is refused while the packet monitor runs", c_arb_scan_needs_stop)

    def c_arb_hunt():
        lab = by_ssid(devices_list(b).get("aps", [])).get("Lab-Net")
        expect(lab, "Lab-Net not in table")
        b.data("hunt.start", {"mac": lab["bssid"]})
        try:
            expect(holder() == "hunt", "Hunt should hold the radio")
            refused(b.call("wifi.scan"), "hunt")
            refused(b.call("sniff.start", {"mode": "sweep"}), "")
        finally:
            b.call("hunt.stop")
        h = wait_holder("listen")
        expect(h == "listen", f"sweep not back after Hunt (holder {h})")
    run.check("Hunt holds the radio: scan and Listen refused with reasons; sweep back after", c_arb_hunt)

    def c_arb_burst():
        # Fire competing requests back to back without waiting, like two
        # phones (or an impatient thumb). Exactly one scan may win.
        lab = by_ssid(devices_list(b).get("aps", [])).get("Lab-Net")
        since = time.time()
        ids = []
        for cmd, prm in [("wifi.scan", {}), ("sniff.start", {"mode": "sweep"}),
                         ("hunt.start", {"mac": lab["bssid"]} if lab else {"mac": "00:00:00:00:00:00"}),
                         ("wifi.scan", {}), ("sniff.stop", {}), ("wifi.scan", {})]:
            b.next_id += 1
            ids.append((b.next_id, cmd))
            b.raw(json.dumps({"id": b.next_id, "command": cmd, "params": prm}))
            time.sleep(0.03)
        got = {}
        end = time.time() + 8
        while time.time() < end and len(got) < len(ids):
            with b.lock:
                for rid, cmd in ids:
                    if rid in b.pending:
                        got[rid] = (cmd, b.pending.pop(rid))
            time.sleep(0.05)
        expect(len(got) == len(ids), f"only {len(got)} of {len(ids)} answers")
        scans_ok = sum(1 for c, r in got.values() if c == "wifi.scan" and r.get("ok"))
        expect(scans_ok == 1, f"{scans_ok} scans accepted at once")
        for c, r in got.values():
            if not r.get("ok"):
                err = r.get("error") or ""
                expect(len(err) > 12 and " " in err, f"{c} refusal '{err}' is not a readable sentence")
        expect(b.wait_event("wifi.scan.result", since, timeout=12), "the accepted scan never finished")
        h = wait_holder("listen")
        expect(h == "listen", f"after the burst the radio should go back to the sweep (holder {h})")
        expect(b.data("sys.info").get("uptime_s", 0) > 0, "board not answering")
    run.check("burst of competing requests: one scan wins, all others refused with reasons, sweep back", c_arb_burst)

    def c_arb_channel():
        # Parking the listener on one channel (not the hotspot's) is still
        # "listen" and still yields to a scan. The hotspot moving channel
        # (radio.state) can't be exercised until Stage 7 joins a network.
        b.data("monitor.stop")
        b.data("sniff.stop")
        try:
            d = b.data("sniff.start", {"mode": "channel", "channel": 11})
            expect(d.get("mode") == "channel" and d.get("channel") == 11, f"sniff.start channel 11 -> {d}")
            expect(holder() == "listen", "single-channel listening should hold as listen")
            refused(b.call("wifi.scan"), "packet monitor")
            home = b.data("radio.status").get("home")
            expect(home == b.data("sniff.status").get("home_channel"), "radio and sniffer disagree on the home channel")
        finally:
            b.call("sniff.stop")
            b.data("sniff.start", {"mode": "sweep"})
            b.data("monitor.start")
    run.check("single-channel listening (ch 11): holder listen, scan refused, home channel agreed", c_arb_channel)

    # -- One radio mode at a time (Base boards, real radio) --------------------
    # Demo mode uses no radio, so it is exempt; switch it off for this part.
    run.start("One radio mode at a time (real radio)")
    b.call("monitor.stop"); b.call("ble.stop"); b.call("sniff.stop"); b.call("hunt.stop")
    b.call("demo.set", {"on": False})
    time.sleep(1.5)

    def c_one_flag():
        d = b.data("sys.info")
        expect(d.get("one_radio") is True, f"one_radio {d.get('one_radio')} (Base boards take turns)")
        expect(b.data("radio.status").get("one_at_a_time") is True, "radio.status one_at_a_time")
    run.check("sys.info and radio.status say one radio mode at a time", c_one_flag)

    def c_one_ble_pauses_wifi():
        b.data("sniff.start", {"mode": "sweep"})
        d = b.data("ble.start", timeout=10)
        expect(d.get("paused") == "wifi", f"ble.start should say it paused wifi, got {d.get('paused')}")
        expect(not b.data("sniff.status").get("running"), "WiFi listening still running next to Bluetooth")
        expect(b.data("ble.status").get("running"), "Bluetooth not running")
    run.check("starting Bluetooth stops WiFi listening and says so", c_one_ble_pauses_wifi)

    def c_one_wifi_stops_ble():
        d = b.data("sniff.start", {"mode": "sweep"})
        expect(d.get("paused") == "bluetooth", f"sniff.start should say it stopped bluetooth, got {d.get('paused')}")
        expect(not b.data("ble.status").get("running"), "Bluetooth still running next to WiFi listening")
        b.data("sniff.stop")
    run.check("starting WiFi listening stops Bluetooth and says so", c_one_wifi_stops_ble)

    def c_one_monitor_waits():
        b.data("monitor.start")
        b.data("ble.start", timeout=10)
        time.sleep(3)
        m = b.data("monitor.status")
        expect(m.get("armed") and not m.get("listening") and m.get("waiting") == "bluetooth",
               f"monitor mode should wait for Bluetooth: {m}")
        b.data("ble.stop")
        end = time.time() + 8
        while time.time() < end and not b.data("monitor.status").get("listening"):
            time.sleep(0.5)
        expect(b.data("monitor.status").get("listening"), "monitor mode did not resume after Bluetooth stopped")
        d = b.data("ble.start", timeout=10)
        expect(d.get("paused") == "wifi", "ble.start with monitor mode listening should pause wifi")
        d = b.data("monitor.start")
        expect(d.get("paused") == "bluetooth", "switching monitor mode on again should stop Bluetooth")
        b.data("monitor.stop")
    run.check("monitor mode waits while Bluetooth runs and resumes after; switching it on stops Bluetooth", c_one_monitor_waits)

    def c_one_scan_with_ble():
        b.data("ble.start", timeout=10)
        since = time.time()
        b.data("wifi.scan")
        expect(b.wait_event("wifi.scan.result", since, timeout=15), "scan never finished with Bluetooth on")
        expect(b.data("ble.status").get("running"), "Bluetooth should keep running through a WiFi scan")
        b.data("ble.stop")
        d = b.data("sys.info")
        expect(d.get("heap_free", 0) > 30000, f"free heap {d.get('heap_free')} after the switches")
    run.check("a WiFi scan runs alongside Bluetooth; memory fine after the switches", c_one_scan_with_ble)

    print(f"\n(run took {int(time.time() - t0)} s)")


def restore(b: Board, run: Run) -> None:
    initial = getattr(run, "_initial", None)
    if not initial:
        return
    run.start("Restore the board")

    def c_restore():
        b.call("hunt.stop")
        b.call("monitor.stop")
        b.call("sniff.stop")
        b.call("ble.stop")
        if not initial["demo"].get("on"):
            b.data("demo.set", {"on": False})
        b.data("demo.set", {"scenes": initial["demo"].get("scenes", True)})
        if initial["sniff"].get("running"):
            b.call("sniff.start", {"mode": initial["sniff"].get("mode", "sweep"),
                                   "channel": initial["sniff"].get("channel", 1)})
        if initial["ble"].get("running"):
            b.call("ble.start")
        if initial["monitor"].get("armed"):
            b.data("monitor.start")
        st = b.data("demo.status")
        expect(st.get("on") == bool(initial["demo"].get("on")), "demo mode not restored")
    run.check("board put back as found (demo, monitor, listeners)", c_restore)


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    g = ap.add_mutually_exclusive_group(required=True)
    g.add_argument("--serial", metavar="PORT", help="USB serial port, e.g. COM12")
    g.add_argument("--ws", metavar="HOST", help="board address on the hotspot, e.g. 192.168.4.1")
    ap.add_argument("--quick", action="store_true", help="skip the long scene waits")
    ap.add_argument("--report", metavar="FILE", help="write a Markdown report")
    args = ap.parse_args()

    tr = SerialTransport(args.serial) if args.serial else WebSocketTransport(args.ws)
    b = Board(tr)
    run = Run()
    print(f"DeadPixel black-box test over {'serial ' + args.serial if args.serial else 'WiFi ' + args.ws}")
    if args.serial:
        b.data("console.events", {"on": True})
    try:
        run_all(b, run, over_wifi=bool(args.ws), host=args.ws or "", quick=args.quick)
    except KeyboardInterrupt:
        run.record("run", "FAIL", "interrupted")
    except CheckError as e:
        run.record("setup", "FAIL", str(e))
    finally:
        try:
            restore(b, run)
            if args.serial:
                b.call("console.events", {"on": False})
        finally:
            tr.close()

    counts = {s: sum(1 for r in run.results if r.status == s) for s in ("PASS", "FAIL", "SKIP")}
    print(f"\nSUMMARY: {counts['PASS']} passed, {counts['FAIL']} failed, {counts['SKIP']} skipped")
    if args.report:
        with open(args.report, "w", encoding="utf-8") as f:
            f.write(f"# DeadPixel black-box run\n\n{time.strftime('%Y-%m-%d %H:%M')}, "
                    f"{'serial' if args.serial else 'WiFi'}{', quick' if args.quick else ''}\n\n"
                    f"**{counts['PASS']} passed, {counts['FAIL']} failed, {counts['SKIP']} skipped**\n\n"
                    "| Section | Check | Result | Detail |\n|---|---|---|---|\n")
            for r in run.results:
                f.write(f"| {r.section} | {r.name} | {r.status} | {r.detail.replace('|', '/')} |\n")
    return 1 if counts["FAIL"] else 0


if __name__ == "__main__":
    sys.exit(main())
