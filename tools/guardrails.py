#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 The DeadPixel contributors
"""Guardrail checks: the project's non-negotiable rules, checked by reading
the source (no board, no compiler needed).

    python tools/guardrails.py          # from the repo root; exit code 0 = all PASS

What it checks (see CLAUDE.md "Guardrails" and docs/testing.md, layer 1):
  - no code that transmits frames, advertises, connects or scans actively
    (WiFi raw TX, BLE advertising/connecting, classic BT inquiry)
  - WiFi scans default to passive; sniffer scan passes are passive
  - BLE scans are passive and NimBLE is built observer-only
  - the Stage 7 LAN watcher has no sending calls (listen-only)
  - mDNS (deadpixel.local) is switched off while on a joined network
  - ESP32 builds strip the builder's folder names from the firmware
  - the out-of-scope command names stay reserved and unregistered
  - the phone UI loads nothing from the internet (no CDN, no Google Fonts)
  - LittleFS file names fit (31 characters)
  - every (i) key the UI asks for exists in data/learn.json, and every alert
    kind and BLE device kind has an explanation
  - demo mode only invents locally administered addresses
  - source files carry SPDX licence headers
  - CLAUDE.md still states the passive-only guardrails
  - no personal e-mail addresses in tracked files

Standard library only. Prints PASS/FAIL per check and a summary line.
"""

from __future__ import annotations

import json
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
results: list[tuple[str, bool, str]] = []


def check(name: str):
    def wrap(fn):
        try:
            problems = fn()
        except Exception as e:  # a broken check is a failing check
            problems = [f"check crashed: {e!r}"]
        results.append((name, not problems, "; ".join(problems[:8]) + (" ..." if len(problems) > 8 else "")))
        return fn
    return wrap


def read(rel: str) -> str:
    return (ROOT / rel).read_text(encoding="utf-8")


def strip_comments(code: str) -> str:
    """C/C++ comments out (so documentation that names an API doesn't trip a check)."""
    code = re.sub(r"/\*.*?\*/", "", code, flags=re.S)
    return re.sub(r"//[^\n]*", "", code)


def sources(*exts: str, base: str = "src") -> list[Path]:
    return sorted(p for p in (ROOT / base).rglob("*") if p.suffix in exts)


# ---------------------------------------------------------------------------
# Passive only
# ---------------------------------------------------------------------------
FORBIDDEN_APIS = {
    # WiFi: raw frame transmission (deauth, beacon spam, injection)
    "esp_wifi_80211_tx": "raw 802.11 transmit",
    "esp_wifi_internal_tx": "raw 802.11 transmit",
    "ieee80211_raw_frame_sanity_check": "raw-TX sanity bypass",
    "WIFI_SCAN_TYPE_ACTIVE": "active scan type (probe requests)",
    # BLE: advertising, connecting, active scanning
    "NimBLEAdvertising": "BLE advertising",
    "getAdvertising": "BLE advertising",
    "startAdvertising": "BLE advertising",
    "ble_gap_adv_start": "BLE advertising",
    "esp_ble_gap_start_advertising": "BLE advertising",
    "esp_ble_gap_config_adv_data": "BLE advertising",
    "NimBLEClient": "BLE connections",
    "createClient": "BLE connections",
    "ble_gap_connect": "BLE connections",
    "NimBLEServer": "BLE GATT server",
    "createServer": "BLE GATT server",
    "setActiveScan(true)": "active BLE scan (sends SCAN_REQ)",
    # Classic Bluetooth inquiry transmits
    "esp_bt_gap_start_discovery": "classic BT inquiry (transmits)",
    "BluetoothSerial": "classic BT stack",
}


@check("no transmit / advertise / connect APIs in src/")
def _():
    problems = []
    for p in sources(".cpp", ".h", ".c", ".hpp"):
        code = strip_comments(p.read_text(encoding="utf-8"))
        flat = re.sub(r"\s+", "", code)
        for api, why in FORBIDDEN_APIS.items():
            needle = re.sub(r"\s+", "", api)
            if needle in flat:
                problems.append(f"{p.relative_to(ROOT)} uses {api} ({why})")
    return problems


@check("WiFi scan is passive unless the user opts in")
def _():
    code = strip_comments(read("src/core/recon/wifi_scanner.cpp"))
    problems = []
    if not re.search(r'params\["passive"\]\s*\|\s*true', code):
        problems.append('wifi.scan must default to passive (params["passive"] | true)')
    calls = re.findall(r"WiFi\.scanNetworks\(([^)]*)\)", code)
    if not calls:
        problems.append("WiFi.scanNetworks call not found")
    for args in calls:
        parts = [a.strip() for a in args.split(",")]
        if len(parts) < 3 or parts[2] != "scanPassive":
            problems.append(f"WiFi.scanNetworks({args}) must pass scanPassive as the passive flag")
    return problems


@check("sniffer channel hops use passive scan passes")
def _():
    code = strip_comments(read("src/core/recon/sniffer.cpp"))
    types = re.findall(r"scan_type\s*=\s*(\w+)", code)
    if not types:
        return ["no scan_type set in sniffer.cpp"]
    return [f"sniffer scan_type is {t}" for t in types if t != "WIFI_SCAN_TYPE_PASSIVE"]


@check("LAN watcher (Stage 7) only listens on the joined network")
def _():
    # Passive LAN discovery must never send: no sockets, no raw lwIP output,
    # no ARP requests, no pings. Sending belongs to the opt-in Network
    # Check-up (docs/network-checkup.md), which will live in its own files.
    sending = [
        "socket(", "sendto(", "send(", "connect(", "udp_send", "udp_sendto", "raw_send",
        "raw_sendto", "etharp_request", "etharp_query", "linkoutput", "->output(", "ping_",
        "WiFiUDP", "WiFiClient", "beginPacket", "igmp_joingroup", "mdns_query",
    ]
    problems = []
    for rel in ("src/core/net/lan_watch.cpp", "src/core/net/lan_parse.cpp"):
        code = strip_comments(read(rel))
        for api in sending:
            if api in code:
                problems.append(f"{rel} uses {api} (the LAN watcher must only listen)")
    return problems


@check("Network Check-up is opt-in, gated, and never attacks")
def _():
    # Off until the user switches it on (docs/network-checkup.md), and none
    # of the "hard rules" tools: no ARP spoofing, no UPnP changes, no
    # password guessing. Only net_probe.cpp may send on the joined network:
    # plain ARP "who has?" questions, TCP connect checks (plus one fixed
    # "GET /" on web ports), one-shot name questions and read-only UPnP to
    # the router, and only checkup.cpp may call it,
    # after checking the gate (switch + per-network permission).
    problems = []
    cfg = strip_comments(read("src/core/config.cpp"))
    if not re.search(r"getBool\(\s*kCheckupKey\s*,\s*false\s*\)", cfg):
        problems.append("config.cpp: Network Check-up must default to off (getBool(kCheckupKey, false))")
    never = ["etharp_raw", "etharp_add_static_entry", "etharp_gratuitous", "AddPortMapping", "DeletePortMapping",
             "AddAnyPortMapping", "SetConnectionType", "RequestConnection", "ForceTermination",
             "SetDefaultConnectionService", "\"PUT ", "\"DELETE "]
    sending = ["socket(", "sendto(", "connect(", "udp_send", "raw_send", "etharp_request", "etharp_query",
               "WiFiUDP", "WiFiClient", "beginPacket", "->output(", "linkoutput"]
    for rel in ("src/core/net/checkup.cpp", "src/core/net/checkup_rules.cpp", "src/core/net/net_probe.cpp"):
        code = strip_comments(read(rel))
        for api in never:
            if api in code:
                problems.append(f"{rel} uses {api} (the check-up looks, it never changes or intercepts)")
        allowed = {"etharp_request", "socket(", "connect(", "sendto("} if rel.endswith("net_probe.cpp") else set()
        for api in sending:
            if api in code and api not in allowed:
                problems.append(f"{rel} uses {api} (only net_probe.cpp sends: ARP questions and connect checks)")
    probe = strip_comments(read("src/core/net/net_probe.cpp"))
    if "ip4_addr_netcmp" not in probe:
        problems.append("net_probe.cpp lost its own-subnet check (ip4_addr_netcmp)")
    # Data goes out only in the read-only UPnP functions (router only), the
    # one-shot name questions (two fixed multicast groups) and the one fixed
    # "GET /" for a web page on our own subnet; reads only in ssdpRead and
    # tcpRead. Banners are listened for, never asked for.
    def body_of(code, name):
        m = re.search(r"\b" + name + r"\([^)]*\)\s*\{(.*?)\n\}", code, flags=re.S)
        return m.group(1) if m else ""
    rest = probe
    for fn in ("ssdpAsk", "ssdpRead", "httpAsk", "tcpRead", "namesAsk", "pageAsk"):
        b = body_of(probe, fn)
        if not b:
            problems.append(f"net_probe.cpp lost {fn} (the guardrail checks its body)")
        if fn in ("ssdpAsk", "httpAsk") and "router()" not in b:
            problems.append(f"net_probe.cpp {fn} must check it only talks to the router (router())")
        if fn == "namesAsk":
            groups = set(re.findall(r"0x[0-9A-Fa-f]{8}", b))
            if groups - {"0xE00000FB", "0xEFFFFFFA"} or "IP_MULTICAST_TTL" not in b or "%" in b:
                problems.append("net_probe.cpp namesAsk may only send its fixed questions to 224.0.0.251 / "
                                "239.255.255.250 with a TTL of 1")
        if fn == "pageAsk":
            fmt = re.findall(r'"GET ([^ ]*) HTTP', b)
            if "onOwnSubnet(" not in b or fmt != ["/"] or "%s" in b:
                problems.append('net_probe.cpp pageAsk may only send the fixed "GET /" on its own subnet')
        rest = rest.replace(b, "") if b else rest
    for api in ("send(", "write(", "writev(", "sendmsg(", "sendto(", "recv(", "recvfrom(", "read("):
        if re.search(r"\b(lwip_)?" + re.escape(api), rest):
            problems.append(f"net_probe.cpp uses {api} outside the read-only UPnP functions")
    actions = set(re.findall(r"#(\w+)", re.sub(r"#include[^\n]*", "", probe))) | set(re.findall(r"<u:(\w+)", probe))
    if actions - {"GetGenericPortMappingEntry"}:
        problems.append(f"net_probe.cpp UPnP actions other than GetGenericPortMappingEntry: {sorted(actions)}")
    m = re.search(r"int tcpOpen\([^)]*\)\s*\{(.*?)\n\}", probe, flags=re.S)
    tcp = m.group(1) if m else ""
    if not tcp or tcp.find("onOwnSubnet(") < 0 or tcp.find("onOwnSubnet(") > tcp.find("connect("):
        problems.append("net_probe.cpp tcpOpen must check onOwnSubnet() before connecting")
    for p in sources(".cpp"):
        rel = str(p.relative_to(ROOT)).replace("\\", "/")
        if rel in ("src/core/net/net_probe.cpp", "src/core/net/checkup.cpp"):
            continue
        if "net_probe::" in strip_comments(p.read_text(encoding="utf-8")):
            problems.append(f"{rel} calls net_probe (only the gated check-up may send)")
    chk = strip_comments(read("src/core/net/checkup.cpp"))
    m = re.search(r"void update\(\)\s*\{(.*?)\n\}", chk, flags=re.S)
    body = m.group(1) if m else ""
    for call in ("arpWhoHas", "tcpOpen", "ssdpAsk", "httpAsk", "namesAsk", "pageAsk"):
        if not body or body.find("gateProblem()") < 0 or body.find(call) < 0 or body.find("gateProblem()") > body.find(call):
            problems.append(f"checkup.cpp update() must re-check gateProblem() before {call}")
    if "allowedHere" not in read("src/core/net/checkup.h"):
        problems.append("checkup.h lost allowedHere() (the switch + per-network permission gate)")
    return problems


@check("mDNS stays on the hotspot (off while on a joined network)")
def _():
    # The mDNS responder answers on every interface with an address, so on a
    # joined network it would announce "deadpixel.local" there. Only
    # wifi_ap.cpp may start it, and station.cpp must switch it off before
    # each join attempt (wifi_ap::setMdns, see wifi_ap.h).
    problems = []
    for path in sorted((ROOT / "src").rglob("*.cpp")):
        rel = path.relative_to(ROOT).as_posix()
        code = strip_comments(path.read_text(encoding="utf-8"))
        if rel != "src/transport/wifi_ap.cpp" and ("MDNS.begin" in code or "mdns_init" in code):
            problems.append(f"{rel} starts mDNS; only wifi_ap.cpp may (via setMdns)")
    station = strip_comments(read("src/core/net/station.cpp"))
    m = re.search(r"void beginAttempt\(\)\s*\{(.*?)\n\}", station, flags=re.S)
    if not m or "wifi_ap::setMdns(false)" not in m.group(1):
        problems.append("station.cpp beginAttempt() must call wifi_ap::setMdns(false) before joining")
    return problems
@check("builds strip the builder's folder names (clean_paths.py)")
def _():
    # Without -ffile-prefix-map the .bin carries C:\\Users\\<name>\\... paths.
    ini = "\n".join(l for l in read("platformio.ini").splitlines() if not l.strip().startswith(";"))
    if "pre:tools/clean_paths.py" not in ini:
        return ["platformio.ini [esp32] extra_scripts must include pre:tools/clean_paths.py"]
    if "-ffile-prefix-map" not in read("tools/clean_paths.py"):
        return ["tools/clean_paths.py no longer adds -ffile-prefix-map"]
    return []


@check("BLE scan is passive and NimBLE is observer-only")
def _():
    problems = []
    code = strip_comments(read("src/core/recon/ble_scanner.cpp"))
    if "setActiveScan(false)" not in code.replace(" ", ""):
        problems.append("ble_scanner.cpp must call setActiveScan(false)")
    ini = "\n".join(l for l in read("platformio.ini").splitlines() if not l.strip().startswith(";"))
    for flag in ("CONFIG_BT_NIMBLE_ROLE_CENTRAL_DISABLED", "CONFIG_BT_NIMBLE_ROLE_PERIPHERAL_DISABLED",
                 "CONFIG_BT_NIMBLE_ROLE_BROADCASTER_DISABLED"):
        if f"-D{flag}" not in ini:
            problems.append(f"platformio.ini is missing -D{flag}")
    return problems


@check("out-of-scope command names stay reserved and unregistered")
def _():
    bus = read("src/core/bus.cpp")
    m = re.search(r"kOutOfScope\[\]\s*=\s*\{(.*?)\};", bus, flags=re.S)
    if not m:
        return ["kOutOfScope list not found in bus.cpp"]
    reserved = re.findall(r'"([^"]+)"', strip_comments(m.group(1)))
    problems = []
    for need in ("wifi.deauth", "wifi.disassoc", "rf.jam", "wifi.evil_twin", "wifi.captive_portal",
                 "wifi.handshake", "wifi.pmkid", "net.bruteforce", "net.exploit", "net.mitm"):
        if need not in reserved:
            problems.append(f"{need} is no longer reserved in bus.cpp")
    registered = set()
    for p in sources(".cpp"):
        registered.update(re.findall(r'registerCommand\(\s*"([^"]+)"', p.read_text(encoding="utf-8")))
    for name in sorted(registered):
        if name in reserved:
            problems.append(f"reserved command {name} is registered")
        if re.search(r"deauth|disassoc|jam|evil|captive|handshake|pmkid|spam|inject|flood|karma\.start", name):
            if name not in ("monitor.test",):
                problems.append(f"suspicious command name {name}")
    return problems


# ---------------------------------------------------------------------------
# Phone UI
# ---------------------------------------------------------------------------
@check("phone UI is self-hosted (no CDN / web fonts / remote assets)")
def _():
    problems = []
    patterns = [
        (r"<script[^>]+src\s*=\s*[\"']?(https?:)?//", "remote <script>"),
        (r"<link[^>]+href\s*=\s*[\"']?(https?:)?//", "remote <link>"),
        (r"<img[^>]+src\s*=\s*[\"']?(https?:)?//", "remote <img>"),
        (r"url\(\s*[\"']?(https?:)?//", "remote url() in CSS"),
        (r"@import", "CSS @import"),
        (r"fetch\(\s*[\"'`](https?:)?//", "fetch() to another host"),
        (r"fonts\.googleapis|fonts\.gstatic|cdnjs|jsdelivr|unpkg", "CDN host"),
    ]
    for p in sorted((ROOT / "data").rglob("*")):
        if p.suffix not in (".html", ".js", ".css", ".json", ".svg"):
            continue
        text = p.read_text(encoding="utf-8")
        for rx, why in patterns:
            for m in re.finditer(rx, text, flags=re.I):
                line = text.count("\n", 0, m.start()) + 1
                problems.append(f"{p.relative_to(ROOT)}:{line} {why}")
    return problems


@check("LittleFS file names are 31 characters or fewer (incl. .gz)")
def _():
    # tools/gzip_ui.py stores text files as name.gz, 3 characters longer.
    gz = {".html", ".js", ".json", ".css", ".svg"}
    def stored(p: Path) -> int:
        return len(p.name) + (3 if p.suffix.lower() in gz and p.name != "oui.bin" else 0)
    return [f"{p.relative_to(ROOT)} ({stored(p)} chars on the board)" for p in (ROOT / "data").rglob("*")
            if p.is_file() and stored(p) > 31]


@check("every (i) key used by the UI exists in learn.json")
def _():
    learn = json.loads(read("data/learn.json"))["entries"]
    html, js = read("data/index.html"), read("data/app.js")
    used = set(re.findall(r'data-learn="(\w+)"', html))
    used |= set(re.findall(r'dataset\.learn\s*=\s*"(\w+)"', js))
    used |= set(re.findall(r'infoBtn\(\s*"(\w+)"', js))
    frame_types = re.search(r"const FRAME_TYPES = \[(.*?)\n\];", js, flags=re.S)
    if frame_types:  # [key, label, learnKey, warn?]
        used |= set(re.findall(r'\[\s*"\w+",\s*"[^"]*",\s*"(\w+)"', frame_types.group(1)))
    # kvRow(body, label, KEY, ...) and learnable(cls, text, KEY): take every
    # literal in that argument (it may be a ternary).
    # One line at a time: the key argument always sits on the call's first line.
    for line in js.splitlines():
        for m in re.finditer(r"\b(kvRow|learnable)\(", line):
            args, depth, cur, i = [], 0, "", m.end()
            while i < len(line):
                c = line[i]
                if c in "\"'`":  # copy a whole string literal
                    j = line.find(c, i + 1)
                    j = len(line) - 1 if j < 0 else j
                    cur += line[i:j + 1]
                    i = j + 1
                    continue
                if c in "([{":
                    depth += 1
                elif c in ")]}":
                    if depth == 0:
                        break
                    depth -= 1
                if c == "," and depth == 0:
                    args.append(cur)
                    cur = ""
                else:
                    cur += c
                i += 1
            args.append(cur)
            if len(args) > 2:
                used |= set(re.findall(r'"(\w+)"', args[2]))
    used.discard("null")
    return [f"learn.json has no entry '{k}'" for k in sorted(used) if k not in learn]


@check("every alert kind, BLE device kind and check-up result has an explanation")
def _():
    learn = json.loads(read("data/learn.json"))["entries"]
    problems = []
    mon = read("src/core/recon/monitor.cpp")
    m = re.search(r"const char\* kindName\(Kind k\)\s*\{(.*?)\n\}", mon, flags=re.S)
    kinds = re.findall(r'return "(\w+)"', m.group(1)) if m else []
    if not kinds:
        problems.append("could not read alert kinds from monitor.cpp")
    for k in kinds:
        if k != "unknown" and f"find_{k}" not in learn:
            problems.append(f"no 'find_{k}' explain-this-finding entry")
    adv = read("src/core/recon/ble_adv.cpp")
    m = re.search(r"const char\* kindName\(Kind k\)\s*\{(.*?)\n\}", adv, flags=re.S)
    for k in re.findall(r'return "(\w+)"', m.group(1)) if m else []:
        if f"ble_kind_{k}" not in learn:
            problems.append(f"no 'ble_kind_{k}' entry")
    rules = "".join(read(f) for f in ("src/core/net/checkup_rules.cpp", "src/core/net/checkup.cpp",
                                      "src/core/net/probe_parse.cpp"))
    for k in sorted(set(re.findall(r'"(chk_\w+)"', rules))):
        if k not in learn:
            problems.append(f"no '{k}' check-up explanation")
    return problems


# ---------------------------------------------------------------------------
# Demo mode, licences, docs, privacy
# ---------------------------------------------------------------------------
@check("demo mode invents only locally administered addresses")
def _():
    code = strip_comments(read("src/core/recon/demo.cpp"))
    if not re.search(r"out\[0\]\s*=\s*\(out\[0\]\s*&\s*0xFC\)\s*\|\s*0x02", code):
        return ["demo.cpp randomMac() must clear the group bit and set the local bit"]
    return []


@check("source files carry SPDX licence headers")
def _():
    files = sources(".cpp", ".h") + sources(".cpp", ".h", ".py", base="test") + sources(".py", base="tools")
    return [str(p.relative_to(ROOT)) for p in files if "SPDX-License-Identifier" not in p.read_text(encoding="utf-8")[:400]]


@check("CLAUDE.md still states the passive-only guardrails")
def _():
    text = read("CLAUDE.md")
    needles = ["Passive / observational only", "deauth / disassociation transmission",
               "evil-twin / rogue AP", "WPA handshake or PMKID capture", "Active scanning is opt-in only"]
    return [f"CLAUDE.md lost: {n!r}" for n in needles if n not in text]


@check("no personal e-mail addresses in tracked files")
def _():
    try:
        files = subprocess.run(["git", "ls-files"], cwd=ROOT, capture_output=True, text=True, check=True).stdout.split()
    except Exception:
        files = [str(p.relative_to(ROOT)) for p in ROOT.rglob("*") if p.is_file() and ".git" not in p.parts]
    allowed = re.compile(r"noreply|example\.(com|org)|@users\.noreply\.github\.com|deadpixelsc\.tools", re.I)
    problems = []
    for f in files:
        p = ROOT / f
        if p.suffix in (".bin", ".png", ".woff2", ".jpg") or not p.is_file():
            continue
        try:
            text = p.read_text(encoding="utf-8")
        except UnicodeDecodeError:
            continue
        for m in re.finditer(r"[\w.+-]+@[\w-]+\.[\w.-]+", text):
            if not allowed.search(m.group(0)) and not m.group(0).startswith(("@", "git@")):
                line = text.count("\n", 0, m.start()) + 1
                problems.append(f"{f}:{line}")  # the address itself is not printed
    return problems


def main() -> int:
    width = max(len(n) for n, _, _ in results)
    failed = 0
    print("DeadPixel guardrail checks\n")
    for name, ok, detail in results:
        print(f"  {'PASS' if ok else 'FAIL'}  {name.ljust(width)}" + ("" if ok else f"\n        {detail}"))
        failed += not ok
    print(f"\n{len(results) - failed} passed, {failed} failed")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
