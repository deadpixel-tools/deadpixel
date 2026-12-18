#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The DeadPixel contributors
"""DeadPixel soak + flood test over the serial console (see docs/architecture-review.md).

Needs a stress build for the flood phase and stack readings:
    set PLATFORMIO_BUILD_FLAGS=-DDP_STRESS=1 && pio run -e headless -t upload
Run with PlatformIO's Python:
    python tools/soak.py --port COM12 --real-min 60 --flood-min 15 --out soak


Privacy: never prints or stores raw serial lines (older firmware put the
hotspot password in the boot log). Only "<< " responses, "<* " events, and crash/reset
marker lines are looked at, and of the markers only the matched keyword and
the reset reason are kept.
"""
import argparse, csv, json, re, sys, threading, time
import serial

CRASH_MARKERS = ["Guru Meditation", "Backtrace:", "abort()", "task_wdt", "Brownout",
                 "CORRUPT HEAP", "assert failed", "Stack canary", "LoadProhibited",
                 "StoreProhibited", "rst:0x"]
LOGLINE = re.compile(r"^\[\s*\d+\.\d+\] ([WE]) (\w+): ")


class Board:
    def __init__(self, port):
        self.s = serial.Serial()
        self.s.port = port
        self.s.baudrate = 115200
        self.s.dtr = False
        self.s.rts = False
        self.s.timeout = 0.2
        self.s.open()
        self.lock = threading.Lock()
        self.resp = {}
        self.events = []
        self.markers = []
        self.warn_counts = {}
        self.next_id = 1000
        self.stop = False
        threading.Thread(target=self._reader, daemon=True).start()

    def _reader(self):
        buf = b""
        while not self.stop:
            try:
                chunk = self.s.read(4096)
            except Exception as e:  # port vanished
                with self.lock:
                    self.markers.append((time.time(), "serial error " + type(e).__name__))
                time.sleep(1)
                continue
            if not chunk:
                continue
            buf += chunk
            while b"\n" in buf:
                raw, buf = buf.split(b"\n", 1)
                line = raw.decode("utf-8", "replace").rstrip("\r")
                self._line(line)

    def _line(self, line):
        now = time.time()
        if line.startswith("<< "):
            try:
                d = json.loads(line[3:])
            except ValueError:
                return
            with self.lock:
                self.resp[d.get("id")] = (now, d, len(line) - 3)
            return
        if line.startswith("<* "):
            try:
                d = json.loads(line[3:])
            except ValueError:
                return
            with self.lock:
                self.events.append((now, d.get("event")))
            return
        for m in CRASH_MARKERS:
            if m in line:
                with self.lock:
                    self.markers.append((now, m))
        if "reset    :" in line:
            with self.lock:
                self.markers.append((now, "boot banner, reset reason: " + line.split(":", 1)[1].strip()))
        mm = LOGLINE.match(line)
        if mm:
            key = mm.group(1) + " " + mm.group(2)
            with self.lock:
                self.warn_counts[key] = self.warn_counts.get(key, 0) + 1

    def send(self, command, params=None, rid=None):
        if rid is None:
            self.next_id += 1
            rid = self.next_id
        msg = {"id": rid, "command": command}
        if params is not None:
            msg["params"] = params
        self.s.write((json.dumps(msg) + "\n").encode())
        return rid

    def raw(self, text):
        self.s.write((text + "\n").encode())

    def wait(self, rid, timeout=10.0):
        end = time.time() + timeout
        while time.time() < end:
            with self.lock:
                if rid in self.resp:
                    return self.resp.pop(rid)
            time.sleep(0.02)
        return None

    def call(self, command, params=None, timeout=10.0):
        t0 = time.time()
        r = self.wait(self.send(command, params), timeout)
        if r is None:
            return None, None, time.time() - t0
        return r[1], r[2], r[0] - t0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", default="COM12")
    ap.add_argument("--real-min", type=float, default=60)
    ap.add_argument("--flood-min", type=float, default=20)
    ap.add_argument("--out", required=True)
    ap.add_argument("--no-devlist", action="store_true")
    a = ap.parse_args()

    b = Board(a.port)
    time.sleep(1.0)
    b.call("console.events", {"on": False})
    rows = []
    notes = []
    last_uptime = [None]
    restart_needed = [False]
    stats = {"timeouts": 0, "busy": 0, "errors": {}, "max_list_bytes": 0, "max_list_s": 0.0,  # biggest single page, slowest full list
             "max_ble_page_bytes": 0, "resets": 0, "scan_ok": 0, "scan_fail": 0}

    def note(s):
        notes.append(f"{time.strftime('%H:%M:%S')} {s}")
        print(notes[-1], flush=True)

    def sample(phase, extra=None):
        d, n, dt = b.call("sys.info", timeout=15)
        if d is None:
            stats["timeouts"] += 1
            note(f"{phase}: sys.info timed out")
            return None
        x = d.get("data", {})
        up = x.get("uptime_s")
        if last_uptime[0] is not None and up is not None and up < last_uptime[0]:
            stats["resets"] += 1
            restart_needed[0] = True
            note(f"{phase}: BOARD RESET detected (uptime {last_uptime[0]} -> {up}, reason {x.get('reset_reason')})")
        last_uptime[0] = up
        row = {"t": round(time.time()), "phase": phase, "uptime_s": up,
               "heap_free": x.get("heap_free"), "heap_min": x.get("heap_min"),
               "heap_largest": x.get("heap_largest"), "heap_largest_min": x.get("heap_largest_min"),
               "rtt_ms": round(dt * 1000)}
        if extra:
            row.update(extra)
        rows.append(row)
        return row

    def check(d, what):
        if d is None:
            stats["timeouts"] += 1
            note(f"{what}: no response")
            return False
        if not d.get("ok"):
            e = d.get("error")
            stats["errors"][e] = stats["errors"].get(e, 0) + 1
            if e and "busy" in e:
                stats["busy"] += 1
            return False
        return True

    def dev_list():
        # Follows the pages ({from: next}) like the phone does.
        frm, aps, cls, total, t0 = 0, 0, 0, 0, time.time()
        for _ in range(16):
            d, n, dt = b.call("devices.list", {"since": 0, "from": frm}, timeout=30)
            if not check(d, "devices.list"):
                return None, None, None
            stats["max_list_bytes"] = max(stats["max_list_bytes"], n)
            x = d["data"]
            aps += len(x.get("aps", []))
            cls += len(x.get("clients", []))
            total += n
            if "next" not in x:
                break
            frm = x["next"]
        stats["max_list_s"] = max(stats["max_list_s"], time.time() - t0)
        return aps, cls, total

    def ble_list():
        frm, total = 0, 0
        for _ in range(8):
            d, n, dt = b.call("ble.list", {"since": 0, "from": frm}, timeout=15)
            if not check(d, "ble.list"):
                return None
            stats["max_ble_page_bytes"] = max(stats["max_ble_page_bytes"], n)
            total += len(d["data"].get("devices", []))
            if "next" not in d["data"]:
                break
            frm = d["data"]["next"]
        return total

    # ---- initial state
    d0, _, _ = b.call("demo.status")
    m0, _, _ = b.call("monitor.status")
    s0, _, _ = b.call("sys.info")
    if not d0 or not m0 or not s0:
        print("board not answering", file=sys.stderr)
        sys.exit(2)
    demo0 = d0["data"]["on"]
    armed0 = m0["data"].get("armed")
    note(f"start: demo={demo0} monitor_armed={armed0} heap_free={s0['data'].get('heap_free')} "
         f"heap_min={s0['data'].get('heap_min')} largest={s0['data'].get('heap_largest')}")
    sample("idle")

    def start_all(phase):
        for c, p in [("sniff.start", {"mode": "sweep"}), ("ble.start", None), ("monitor.start", None)]:
            d, _, _ = b.call(c, p, timeout=15)
            if d and not d.get("ok") and "already" not in (d.get("error") or ""):
                note(f"{phase}: {c} -> {d.get('error')}")
        time.sleep(3)
        r = sample(phase + "-started")
        if r:
            note(f"{phase}: all listeners on, heap_free={r['heap_free']} largest={r['heap_largest']}")

    # ---- phase A: real radio
    if a.real_min > 0:
        if demo0:
            b.call("demo.set", {"on": False}, timeout=15)
            time.sleep(2)
        start_all("real")
        end = time.time() + a.real_min * 60
        nxt_list = nxt_scan = time.time()
        nxt_scan += 300
        while time.time() < end:
            extra = {}
            if time.time() >= nxt_list:
                nxt_list = time.time() + 30
                aps, cls, n = (None, None, None) if a.no_devlist else dev_list()
                extra.update({"aps": aps, "clients": cls, "list_bytes": n, "ble": ble_list()})
                b.call("monitor.alerts")
                st, _, _ = b.call("sniff.status")
                if st and st.get("ok"):
                    extra["sniff_drops"] = st["data"].get("drops", st["data"].get("queue_drops"))
            if time.time() >= nxt_scan:
                nxt_scan = time.time() + 300
                d, _, _ = b.call("wifi.scan", {"passive": True}, timeout=30)
                if d and d.get("ok"):
                    stats["scan_ok"] += 1
                else:
                    stats["scan_fail"] += 1
                    note(f"real: wifi.scan -> {d and d.get('error')}")
            sample("real", extra)
            if restart_needed[0]:
                restart_needed[0] = False
                start_all("real-restart")
            if int(time.time()) % 600 < 11:
                st, _, _ = b.call("sys.stacks")
                if st and st.get("ok"):
                    note("stacks " + json.dumps(st["data"]))
            time.sleep(10)

    # ---- phase B: demo flood + worst-case tables
    if a.flood_min > 0:
        b.call("sniff.stop")
        b.call("demo.set", {"on": True}, timeout=15)
        time.sleep(2)
        start_all("flood")
        d, _, _ = b.call("demo.stress", {"aps": 64, "clients": 128}, timeout=30)
        note(f"flood: demo.stress -> {d and (d.get('data') if d.get('ok') else d.get('error'))}")
        sample("flood-full")
        aps, cls, n = dev_list()
        r = sample("flood-after-list", {"aps": aps, "clients": cls, "list_bytes": n})
        note(f"flood: full devices.list = {aps} APs, {cls} clients, {n} bytes; heap_min now {r and r['heap_min']}")
        end = time.time() + a.flood_min * 60
        nxt_stress = time.time() + 60
        burst = 0
        while time.time() < end:
            burst += 1
            # Fire a burst without waiting: overfills the 8-deep command queue.
            ids = []
            for c, p in [("devices.list", {"since": 0}), ("ble.list", {"from": 0}), ("hello", None),
                         ("devices.list", {"since": 0}), ("monitor.alerts", None), ("sys.info", None),
                         ("ping", {"pad": "x" * 200}), ("devices.ap", {"bssid": "zz"}),
                         ("wifi.deauth", None), ("sniff.status", None), ("ble.status", None),
                         ("names.list", None)]:
                ids.append((c, b.send(c, p)))
            b.raw("{not json")
            b.raw("{" + "x" * 700 + "}")
            for c, rid in ids:
                r = b.wait(rid, timeout=40)
                if r is None:
                    stats["timeouts"] += 1
                else:
                    check(r[1], c)
                    if c == "devices.list" and r[1].get("ok"):
                        stats["max_list_bytes"] = max(stats["max_list_bytes"], r[2])
            if time.time() >= nxt_stress:
                nxt_stress = time.time() + 60
                b.call("demo.stress", {"aps": 64, "clients": 128}, timeout=30)
            sample("flood", {"burst": burst})
        note(f"flood: {burst} bursts done")

    # ---- restore
    b.call("sniff.stop")
    b.call("ble.stop")
    if not armed0:
        b.call("monitor.stop")
    b.call("demo.set", {"on": demo0}, timeout=15)
    time.sleep(2)
    sample("restored")
    b.stop = True

    with open(a.out + ".csv", "w", newline="") as f:
        keys = []
        for r in rows:
            for k in r:
                if k not in keys:
                    keys.append(k)
        w = csv.DictWriter(f, fieldnames=keys)
        w.writeheader()
        w.writerows(rows)
    summary = {"stats": stats, "markers": [(time.strftime('%H:%M:%S', time.localtime(t)), m) for t, m in b.markers],
               "warn_counts": b.warn_counts, "notes": notes,
               "heap_free_min_seen": min((r["heap_free"] for r in rows if r.get("heap_free")), default=None),
               "heap_min_final": rows[-1].get("heap_min") if rows else None,
               "largest_min_seen": min((r["heap_largest"] for r in rows if r.get("heap_largest")), default=None),
               # Board-side lowest biggest block (sampled every 250 ms, so it
               # also catches dips between our samples; firmware 2026-12-04+).
               "largest_min_board": rows[-1].get("heap_largest_min") if rows else None,
               "samples": len(rows)}
    for ph in sorted({r["phase"] for r in rows}):
        rs = [r for r in rows if r["phase"] == ph and r.get("heap_free")]
        if rs:
            summary["phase_" + ph] = {"n": len(rs), "free_first": rs[0]["heap_free"], "free_last": rs[-1]["heap_free"],
                                       "free_min": min(r["heap_free"] for r in rs),
                                       "largest_min": min(r["heap_largest"] for r in rs),
                                       "rtt_max_ms": max(r["rtt_ms"] for r in rs)}
    with open(a.out + ".json", "w") as f:
        json.dump(summary, f, indent=1)
    print(json.dumps(summary, indent=1))


if __name__ == "__main__":
    main()
