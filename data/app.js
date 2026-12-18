// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors
//
// DeadPixel phone UI. Plain JavaScript, no framework, no build step.
//
// Talks to the board over one WebSocket using the JSON protocol in
// src/core/bus.h:
//   send     {"id": 7, "command": "ping", "params": {}}
//   receive  {"type": "res", "id": 7, "ok": true, "data": {...}}
//            {"type": "evt", "event": "telemetry", "data": {...}}
"use strict";

const $ = (id) => document.getElementById(id);

// The page token (src/core/web_guard.h): the board refuses the live link
// and exports without it, so other web sites can't use them. Fetched from
// /t before every connect (it changes when the board restarts).
let TOKEN = "";
async function fetchToken() {
  const ac = new AbortController();
  const timer = setTimeout(() => ac.abort(), 4000);
  try {
    const r = await fetch("/t", { cache: "no-store", signal: ac.signal });
    if (!r.ok) return false;
    const t = (await r.text()).trim();
    if (!/^[0-9a-f]{32}$/.test(t)) return false;
    TOKEN = t;
    return true;
  } catch {
    return false;
  } finally {
    clearTimeout(timer);
  }
}

// True while the board is locked (default hotspot password, see showLock).
let LOCKED = false;
const LOCK_OK = ["hello", "ping", "hotspot.status", "hotspot.setpass"];

// ---------------------------------------------------------------------------
// Connection: one WebSocket, reconnecting with backoff if the board reboots
// or the phone wanders out of range.
// ---------------------------------------------------------------------------
const Conn = {
  ws: null,
  nextId: 1,
  pending: new Map(), // id -> {resolve, reject, timer}
  retryMs: 500,
  handlers: {},       // event name -> fn(data)
  onOpen: null,

  lastRx: 0,          // Date.now() of the last message from the board
  retryTimer: null,
  attempts: 0,        // reconnect attempts since the link dropped
  gen: 0,             // connect() calls; a newer one wins over a slow token fetch

  async connect() {
    clearTimeout(this.retryTimer);
    if (this.ws) { this.ws.onclose = null; try { this.ws.close(); } catch {} }
    setConn(this.attempts ? "down" : "connecting", this.attempts);
    const gen = ++this.gen;
    const ok = await fetchToken();
    if (gen !== this.gen) return;  // a newer connect() took over
    if (!ok) { this.dropped(); return; }
    const ws = new WebSocket(`ws://${location.host}/ws?t=${TOKEN}`);
    this.ws = ws;
    ws.onopen = () => {
      this.retryMs = 500;
      this.attempts = 0;
      this.lastRx = Date.now();
      setConn("live");
      if (this.onOpen) this.onOpen();
    };
    ws.onmessage = (e) => { this.lastRx = Date.now(); this.receive(e.data); };
    ws.onclose = () => this.dropped();
  },

  // The link is gone: fail what was waiting and try again with backoff.
  dropped() {
    if (this.ws) { this.ws.onclose = null; this.ws.onmessage = null; }
    for (const [, p] of this.pending) { clearTimeout(p.timer); p.reject(new Error("disconnected")); }
    this.pending.clear();
    setBusy();
    this.attempts++;
    setConn("down", this.attempts);
    clearTimeout(this.retryTimer);
    this.retryTimer = setTimeout(() => this.connect(), this.retryMs);
    this.retryMs = Math.min(this.retryMs * 2, 5000);
  },

  // Try right away (phone woke up, or came back to the page).
  retryNow() {
    if (this.ws && this.ws.readyState === WebSocket.OPEN) return;
    this.retryMs = 500;
    this.connect();
  },

  // Phones often lose WiFi without the socket noticing for a minute or more.
  // The board sends telemetry every 2 s, so silence for 7 s means the link is
  // dead: drop it and reconnect instead of showing stale "LINKED".
  watchdog() {
    if (this.ws && this.ws.readyState === WebSocket.OPEN && Date.now() - this.lastRx > 7000) {
      try { this.ws.close(); } catch {}
      this.dropped();
    }
  },

  receive(text) {
    let msg;
    try { msg = JSON.parse(text); } catch { return; }
    if (msg.type === "res") {
      const p = this.pending.get(msg.id);
      if (!p) return;
      clearTimeout(p.timer);
      this.pending.delete(msg.id);
      setBusy();
      msg.ok ? p.resolve(msg.data || {}) : p.reject(new Error(msg.error || "failed"));
    } else if (msg.type === "evt") {
      const h = this.handlers[msg.event];
      if (h) h(msg.data || {});
    }
  },

  // Sends a command and resolves with its data, or rejects with its error.
  send(command, params = {}, timeoutMs = 5000) {
    return new Promise((resolve, reject) => {
      if (!this.ws || this.ws.readyState !== WebSocket.OPEN) {
        reject(new Error("not connected"));
        return;
      }
      // Locked board: don't even ask (background polls would only be
      // refused). Same list as the board's (src/core/lockout.h).
      if (LOCKED && !LOCK_OK.includes(command)) {
        reject(new Error("locked: set your own hotspot password first"));
        return;
      }
      const id = this.nextId++;
      const timer = setTimeout(() => {
        this.pending.delete(id);
        setBusy();
        reject(new Error("timed out"));
      }, timeoutMs);
      this.pending.set(id, { resolve, reject, timer });
      setBusy();
      this.ws.send(JSON.stringify({ id, command, params }));
    });
  },

  on(event, fn) { this.handlers[event] = fn; },
};

// ---------------------------------------------------------------------------
// Little UI helpers
// ---------------------------------------------------------------------------

// The dead pixel IS the loading indicator: while a command is in flight the
// header mark swaps to the animated "signal tear".
let busyTimer = null;
let scanRunning = false; // a scan also counts as "busy"
function setBusy() {
  clearTimeout(busyTimer);
  if (Conn.pending.size > 0) {
    // Only show it for commands that take a noticeable moment.
    busyTimer = setTimeout(() => document.body.classList.add("busy"), 150);
  } else if (!scanRunning) {
    document.body.classList.remove("busy");
  }
}

// Connection badge in the header: LINKED / RECONNECTING / CONNECTING.
// Short blips only change the badge; the full-screen "reconnecting" cover
// appears only if the link stays down for a few seconds (or never came up).
let everConnected = false;
let overlayTimer = null;
function setConn(state, attempts = 0) {
  const pill = $("conn");
  pill.className = "pill" + (state === "live" ? " live" : state === "down" ? " down" : "");
  $("conn-text").textContent =
    state === "live" ? "LINKED" : state === "down" && everConnected ? "RECONNECTING" : "CONNECTING";
  pill.title = state === "down" && attempts ? `retry ${attempts}` : "";
  const ov = $("overlay");
  clearTimeout(overlayTimer);
  if (state === "live") {
    ov.hidden = true;
    everConnected = true;
    return;
  }
  $("ov-title").textContent = everConnected ? "RECONNECTING" : "CONNECTING";
  $("ov-sub").textContent = attempts > 2
    ? `Is your phone still on the DeadPixel WiFi? Retry ${attempts}…`
    : "Finding the board…";
  if (!everConnected) ov.hidden = false;
  else if (ov.hidden) overlayTimer = setTimeout(() => { ov.hidden = false; }, 4000);
}

function fmtUptime(s) {
  const d = Math.floor(s / 86400), h = Math.floor(s / 3600) % 24, m = Math.floor(s / 60) % 60;
  if (d) return `${d}d ${h}h`;
  if (h) return `${h}h ${m}m`;
  return `${m}m ${s % 60}s`;
}
const kb = (b) => `${Math.round(b / 1024)} KB`;

// ---------------------------------------------------------------------------
// Live log (terminal)
// ---------------------------------------------------------------------------
const MAX_LOG_LINES = 300;

function logLine(t, lvl, tag, msg) {
  const term = $("log");
  const stick = term.scrollTop + term.clientHeight >= term.scrollHeight - 8;
  const ln = document.createElement("span");
  ln.className = "ln";
  const ts = document.createElement("span");
  ts.className = "ts";
  // Board lines carry the board's uptime; the page's own notes have none.
  ts.textContent = t === null ? "[  phone] " : `[${(t / 1000).toFixed(1).padStart(7)}] `;
  const tg = document.createElement("span");
  tg.className = "tg";
  tg.textContent = `${tag}: `;
  const tx = document.createElement("span");
  // Prefixed so a level name can never collide with another style
  // (a bare "info" class picked up the round (i) button look).
  tx.className = `lv-${lvl}`;
  tx.textContent = msg; // textContent, never innerHTML: log text is data
  ln.append(ts, tg, tx);
  term.append(ln);
  while (term.childElementCount > MAX_LOG_LINES) term.firstElementChild.remove();
  if (stick) term.scrollTop = term.scrollHeight;
}

// Notes from this page itself (not the board) show in cyan.
const note = (msg) => logLine(null, "local", "ui", msg);

// A button didn't work: say why where the user is looking, not only in the
// Log tab. Used for refusals such as "stop the packet monitor first" or
// "Hunt mode is using the radio" (the board's own words, see radio.cpp).
let noticeTimer = null;
function failed(what, e) {
  const msg = e && e.message ? e.message : String(e);
  note(`${what}: ${msg}`);
  if (msg === "disconnected") return;  // the RECONNECTING badge already says so
  notice(what, msg);
}
function notice(title, sub) {
  $("notice-title").textContent = title;
  $("notice-sub").textContent = sub;
  $("notice").hidden = false;
  clearTimeout(noticeTimer);
  noticeTimer = setTimeout(() => { $("notice").hidden = true; }, 7000);
}

// One radio mode at a time (boards with one_radio in hello): when starting
// something made the board stop another mode, its reply says which.
function radioSwitched(d) {
  if (!d || !d.paused) return;
  if (d.paused === "bluetooth") {
    notice("Bluetooth scan stopped", "One radio mode at a time. Restart it on the Bluetooth tab when you're done.");
  } else if (d.paused === "wifi") {
    notice("WiFi listening paused", MM.armed
      ? "One radio mode at a time. Monitor mode resumes when Bluetooth stops."
      : "One radio mode at a time. Restart it when you're done with Bluetooth.");
  }
}

// ---------------------------------------------------------------------------
// Rendering board state
// ---------------------------------------------------------------------------
function renderBoard(b) {
  // Ask what the board can do (caps), never which board it is.
  $("h-target").textContent = (b.caps && b.caps.label) || b.target;
  $("h-version").textContent = `v${b.version}`;
  $("t-chip").textContent = b.chip;
  $("t-mac").textContent = b.mac;
  $("t-reset").textContent = `Last restart: ${b.reset_reason}`;
  // A freeze or crash is worth noticing; a power-on or your own restart isn't.
  $("t-reset").style.color = /froze|crash|brownout/.test(b.reset_reason || "") ? "var(--orange)" : "";
}

function renderTelemetry(d) {
  $("t-uptime").textContent = fmtUptime(d.uptime_s);
  $("t-heap").textContent = kb(d.heap_free);
  $("t-heapmin").textContent = d.heap_largest_min !== undefined
    ? `lowest ${kb(d.heap_min)} · block ${kb(d.heap_largest)} (lowest ${kb(d.heap_largest_min)})`
    : `lowest ${kb(d.heap_min)}`;
  $("t-clients").textContent = d.clients;
  $("t-stations").textContent = `${d.stations} on the hotspot`;
  for (const b of document.querySelectorAll("#led-row .btn")) {
    b.setAttribute("aria-pressed", String(b.dataset.led === d.led));
  }
  if (d.alert_unread !== undefined && d.alert_unread !== MM.unread) {
    renderMM({ armed: MM.armed, boot: MM.boot, listening: MM.listening, unread: d.alert_unread });
  }
  if (typeof checkAlerts === "function") checkAlerts(d.alert_newest);
}

// ---------------------------------------------------------------------------
// Learning layer: every (i) button and [data-learn] element opens a short
// explanation from /learn.json (one shared file, reused by the website).
// ---------------------------------------------------------------------------
// Fetched a few seconds after the page, not with it: each file the board
// sends at the same time costs it about 20 KB of RAM (see tools/gzip_ui.py).
let learn = {};
let learnLoading = null;
function loadLearn() {
  if (!learnLoading) {
    learnLoading = fetch("/learn.json")
      .then((r) => r.json())
      .then((j) => {
        learn = j.entries || {};
        // Give screen readers a real label: "What is Signal strength (RSSI)?"
        for (const b of document.querySelectorAll("button.info[data-learn]")) {
          const e = learn[b.dataset.learn];
          if (e) b.setAttribute("aria-label", `What is ${e.title}?`);
        }
      })
      .catch(() => { learnLoading = null; });  // try again on the next (i)
  }
  return learnLoading;
}
setTimeout(loadLearn, 4000);

// ---------------------------------------------------------------------------
// Themes: colors live in CSS variables; a theme is a [data-theme] block in
// index.html. The choice is saved on this phone. To add one: add its CSS
// block, a button in Controls, and an entry here (bar = browser bar color).
// ---------------------------------------------------------------------------
const THEMES = { synthwave: "#0d0221", terminal: "#010a04", outrun: "#1a0824" };
function applyTheme(name) {
  if (!(name in THEMES)) name = "synthwave";
  if (name === "synthwave") delete document.documentElement.dataset.theme;
  else document.documentElement.dataset.theme = name;
  document.querySelector('meta[name="theme-color"]').content = THEMES[name];
  for (const b of document.querySelectorAll("[data-theme-pick]")) {
    b.setAttribute("aria-pressed", String(b.dataset.themePick === name));
  }
  try { localStorage.setItem("dp.theme", name); } catch {}
}
applyTheme(document.documentElement.dataset.theme || "synthwave");
document.addEventListener("click", (ev) => {
  const b = ev.target.closest("[data-theme-pick]");
  if (b) applyTheme(b.dataset.themePick);
});

// ---------------------------------------------------------------------------
// Bottom tab bar: each <section data-tab="..."> belongs to one tab. Only the
// current tab's sections show. The tab is kept in the URL (#monitor) and on
// the phone, so reloads and home-screen launches come back to it.
// ---------------------------------------------------------------------------
const TABS = ["scan", "monitor", "devices", "ble", "network", "settings"];
function showTab(name, save = true) {
  if (name === "log") name = "settings";  // the live log moved into Settings
  if (!TABS.includes(name)) name = "scan";
  document.body.classList.add("tabs");
  for (const s of document.querySelectorAll("main > section[data-tab]")) {
    s.classList.toggle("tab-on", s.dataset.tab === name);
  }
  for (const b of document.querySelectorAll("[data-tab-btn]")) {
    if (b.dataset.tabBtn === name) b.setAttribute("aria-current", "page");
    else b.removeAttribute("aria-current");
  }
  if (save) {
    try { localStorage.setItem("dp.tab", name); } catch {}
    history.replaceState(null, "", `#${name}`);
  }
  // The log is a live tail: land on its newest line.
  if (name === "settings") { const t = $("log"); t.scrollTop = t.scrollHeight; }
}
document.addEventListener("click", (ev) => {
  const b = ev.target.closest("[data-tab-btn]");
  if (!b) return;
  showTab(b.dataset.tabBtn);
  window.scrollTo(0, 0);
});
{
  let start = location.hash.slice(1);
  if (!TABS.includes(start)) { try { start = localStorage.getItem("dp.tab"); } catch {} }
  showTab(start || "scan", false);
}
window.addEventListener("hashchange", () => {
  const t = location.hash.slice(1);
  if (TABS.includes(t)) showTab(t);
});

// ---------------------------------------------------------------------------
// Collapsible sections: tap a section heading to fold it away. Which
// sections are folded is remembered on this phone (localStorage).
// ---------------------------------------------------------------------------
const FOLD_KEY = "dp.folded";
function loadFolded() {
  try { return new Set(JSON.parse(localStorage.getItem(FOLD_KEY)) || []); } catch { return new Set(); }
}
const folded = loadFolded();

for (const sec of document.querySelectorAll("main > section[aria-labelledby]")) {
  const id = sec.getAttribute("aria-labelledby");
  const h2 = document.getElementById(id);
  if (!h2) continue;
  // The heading row: the h2 itself, or the row that holds it (Live log).
  const head = h2.parentElement === sec ? h2 : h2.parentElement;
  head.classList.add("sec-head");
  head.tabIndex = 0;
  head.setAttribute("role", "button");
  const set = (closed, save) => {
    sec.classList.toggle("collapsed", closed);
    head.setAttribute("aria-expanded", String(!closed));
    if (!save) return;
    if (closed) folded.add(id); else folded.delete(id);
    try { localStorage.setItem(FOLD_KEY, JSON.stringify([...folded])); } catch {}
  };
  set(folded.has(id), false);
  const toggle = (ev) => {
    if (ev.target.closest("button")) return; // (i) and Clear keep working
    set(!sec.classList.contains("collapsed"), true);
  };
  head.addEventListener("click", toggle);
  head.addEventListener("keydown", (ev) => {
    if (ev.key === "Enter" || ev.key === " ") { ev.preventDefault(); toggle(ev); }
  });
}

function infoBtn(key, label) {
  const b = el("button", "info", "i");
  b.dataset.learn = key;
  b.setAttribute("aria-label", `What is ${label || key}?`);
  return b;
}

function openLearn(key) {
  if (!learn[key] && !Object.keys(learn).length) { loadLearn().then(() => { if (learn[key]) openLearn(key); }); return; }
  const e = learn[key];
  if (!e) return;
  $("learn-title").textContent = e.title;
  $("learn-what").textContent = e.what;
  $("learn-why").textContent = e.why;
  fillExplain($("learn-more"), e);
  const sheet = $("learn-sheet");
  sheet.hidden = false;
  requestAnimationFrame(() => sheet.classList.add("open"));
  $("learn-close").focus();
}

// Findings (Stage 5) and check-up results carry more parts: how the attack works, how to
// defend, and what its frames look like. Plain fields elsewhere skip this.
function fillExplain(box, e) {
  box.textContent = "";
  for (const [k, label] of [["fix", "How to fix"], ["how", "How it works"], ["defend", "How to defend"], ["frames", "What the frames look like"]]) {
    if (!e[k]) continue;
    box.append(el("h4", "", label), el("p", k === "frames" ? "frames" : "", e[k]));
  }
}

function closeLearn() {
  const sheet = $("learn-sheet");
  sheet.classList.remove("open");
  setTimeout(() => { sheet.hidden = true; }, 260);
}

document.addEventListener("click", (ev) => {
  const t = ev.target.closest("[data-learn]");
  if (t) { ev.preventDefault(); openLearn(t.dataset.learn); return; }
  if (ev.target.closest("#learn-close")) { closeLearn(); return; }
  if (!ev.target.closest("#learn-sheet") && $("learn-sheet").classList.contains("open")) closeLearn();
});
document.addEventListener("keydown", (ev) => {
  if (ev.key !== "Escape") return;
  if ($("learn-sheet").classList.contains("open")) closeLearn();
  else if (!$("finding-sheet").hidden) closeFinding();
  else if (typeof closeInspector === "function") closeInspector();
});

// ---------------------------------------------------------------------------
// WiFi scan: access point list + channel occupancy
// ---------------------------------------------------------------------------
let lastScanAt = 0;      // Date.now() when the shown results were taken
let lastScanInfo = null; // {count, took_ms, passive}

function el(tag, cls, text) {
  const e = document.createElement(tag);
  if (cls) e.className = cls;
  if (text !== undefined) e.textContent = text; // always textContent: SSIDs are untrusted
  return e;
}

// Signal in words: 4 = Strong ... 1 = Weak. Same thresholds as the bars.
const SIG_WORDS = ["Weak", "Fair", "Good", "Strong"];
const sigLevel = (rssi) => (rssi >= -55 ? 4 : rssi >= -67 ? 3 : rssi >= -78 ? 2 : 1);

function signalBars(rssi) {
  const lit = sigLevel(rssi);
  const b = el("span", "bars");
  for (let i = 1; i <= 4; i++) b.append(el("i", i <= lit ? "on" : ""));
  return b;
}

// Bars + "Good" + the dBm number, for any list card.
function sigEl(rssi) {
  const sig = el("span", "sig");
  if (rssi === undefined) {
    sig.append(el("span", "muted", "—"));
  } else {
    const lv = sigLevel(rssi);
    if (lv === 1) sig.classList.add("weak");
    sig.append(signalBars(rssi), el("span", "q", SIG_WORDS[lv - 1]), el("span", "dbm", String(rssi)));
  }
  sig.dataset.learn = "rssi";
  return sig;
}

// ---------------------------------------------------------------------------
// Nicknames (Stage 4b): saved on the board, keyed by MAC; this is a copy.
// ---------------------------------------------------------------------------
const nicks = new Map();
const nickOf = (mac) => (mac ? nicks.get(mac.toLowerCase()) : undefined);

async function loadNames() {
  try {
    const d = await Conn.send("names.list");
    nicks.clear();
    for (const n of d.names) nicks.set(n.mac, n.name);
    rerenderLists();
  } catch (e) {
    // older firmware or a hiccup: lists just show without nicknames
  }
}

function rerenderLists() {
  renderAps();
  renderClients();
  renderNets();
  if (typeof renderLan === "function" && NET.hosts.size) { renderLan(); renderHints(); }
}

Conn.on("names.changed", (d) => {
  if (d.name) nicks.set(d.mac, d.name);
  else nicks.delete(d.mac);
  rerenderLists();
});

// Search, sort and filter helpers (only change what this phone shows).
const matches = (q, ...fields) => !q || fields.some((f) => f && String(f).toLowerCase().includes(q));
const byName = (a, b) => a.localeCompare(b, undefined, { sensitivity: "base" });
function remember(sel, key) {
  try { const v = localStorage.getItem(key); if (v && [...sel.options].some((o) => o.value === v)) sel.value = v; } catch {}
  sel.addEventListener("change", () => { try { localStorage.setItem(key, sel.value); } catch {} });
}

function renderChart(channels) {
  const chart = $("chart");
  chart.textContent = "";
  const max = Math.max(1.5, ...channels.map((c) => c.load));
  for (const c of channels) {
    const col = el("div", "col");
    col.title = `Channel ${c.ch}: ${c.aps} network(s), load ${c.load}`;
    const bar = el("div", "bar" + (c.load < max * 0.35 ? " calm" : ""));
    bar.style.height = `${Math.round((c.load / max) * 82)}%`;
    col.append(el("span", "n", c.aps ? String(c.aps) : ""), bar, el("span", "ch", String(c.ch)));
    chart.append(col);
  }
}

let scanAps = null; // the last scan's networks, as the board sent them
const apQ = $("ap-q"), apSort = $("ap-sort"), apFilter = $("ap-filter");
remember(apSort, "dp.apsort");
remember(apFilter, "dp.apfilter");
for (const c of [apQ, apSort, apFilter]) c.addEventListener("input", () => renderAps());

function renderAps() {
  const list = $("aps");
  if (!scanAps) return;
  const q = apQ.value.trim().toLowerCase();
  const f = apFilter.value;
  const shown = scanAps.filter((ap) =>
    matches(q, ap.ssid, nickOf(ap.bssid), ap.vendor, ap.bssid) &&
    (f === "all" ||
      (f === "weak" && (ap.auth === "open" || ap.auth === "WEP")) ||
      (f === "hidden" && ap.hidden) ||
      (f === "named" && nickOf(ap.bssid))));
  const name = (ap) => nickOf(ap.bssid) || ap.ssid || "￿";
  shown.sort(
    apSort.value === "name" ? (a, b) => byName(name(a), name(b)) :
    apSort.value === "channel" ? (a, b) => a.ch - b.ch || b.rssi - a.rssi :
    (a, b) => b.rssi - a.rssi);
  $("ap-count").textContent = shown.length === scanAps.length ? `(${scanAps.length})` : `(${shown.length} of ${scanAps.length})`;
  list.textContent = "";
  if (!scanAps.length) {
    list.append(el("div", "card muted", "No networks found."));
    return;
  }
  if (!shown.length) {
    list.append(el("div", "card muted", "Nothing matches. Clear the search or pick \"All networks\"."));
    return;
  }
  for (const ap of shown) {
    const card = el("div", "card ap");
    const nick = nickOf(ap.bssid);
    card.append(
      nick ? el("span", "ssid nick", nick) :
      el("span", "ssid" + (ap.hidden ? " hidden" : ""), ap.hidden ? "‹hidden network›" : ap.ssid)
    );
    card.append(sigEl(ap.rssi));

    // Each piece of the line is tappable and opens its explanation.
    const learnable = (cls, text, key) => { const s = el("span", cls, text); s.dataset.learn = key; return s; };
    const meta = el("div", "meta");
    if (nick) meta.append(learnable("", ap.hidden ? "‹hidden›" : ap.ssid, "ssid"), document.createTextNode(" · "));
    const vendor = ap.randomized ? "randomized MAC" : ap.vendor || "unknown vendor";
    meta.append(
      learnable("vendor", vendor, ap.randomized ? "randomized" : "vendor"), document.createTextNode(" · "),
      learnable("", ap.bssid, "bssid"), document.createTextNode(" · "),
      learnable("", `ch ${ap.ch}`, "channel"), document.createTextNode(" · "),
      learnable("badge " + ap.auth.toLowerCase(), ap.auth, "security")
    );
    if (ap.phy) meta.append(document.createTextNode(" · "), learnable("", `802.11${ap.phy}`, "phy"));
    card.append(meta);
    list.append(card);
  }
}

function renderScanStatus() {
  const s = $("scan-status");
  if (document.getElementById("scan").classList.contains("scanning")) {
    s.textContent = $("scan-active").checked ? "Active scan running…" : "Listening on each channel…";
    return;
  }
  if (!lastScanInfo) { s.textContent = "No scan yet."; return; }
  const ago = Math.round((Date.now() - lastScanAt) / 1000);
  s.textContent = "";
  s.append(
    el("span", "mode-tag" + (lastScanInfo.passive ? "" : " active"), lastScanInfo.passive ? "passive" : "active"),
    document.createTextNode(
      ` ${lastScanInfo.count} networks · ${(lastScanInfo.took_ms / 1000).toFixed(1)} s · ${ago < 5 ? "just now" : ago + " s ago"}`
    )
  );
}
setInterval(renderScanStatus, 5000);

function renderScan(d) {
  // The board says whether a scan is still running. The page also hears it
  // from wifi.scan.state, but a phone that drops off the hotspot just as a
  // scan ends misses that event and would show "scanning" forever.
  if (d.running !== undefined) setScanning(d.running);
  if (!d.took_ms && !d.count) return; // the board has no scan yet
  lastScanAt = Date.now() - (d.age_s || 0) * 1000;
  lastScanInfo = { count: d.count, took_ms: d.took_ms, passive: d.passive };
  scanAps = d.aps;
  renderChart(d.channels);
  renderAps();
  renderScanStatus();
  fillNetChoices();  // the Network tab's pick list (function declared further down)
}

// The board sends a scan's networks 16 per reply (wifi.scan.last {from}),
// strongest first; the result event only says a scan finished. Fetch every
// page, then show them together. If another scan finishes meanwhile (the
// scan_id changes), start over so two scans never get mixed.
let scanLoading = null, scanAgain = false;
async function loadScan() {
  if (scanLoading) { scanAgain = true; return scanLoading; }  // reload once this one is done
  scanLoading = (async () => {
    try {
      for (let tries = 0; tries < 3; tries++) {
        let d = await Conn.send("wifi.scan.last");
        const all = { ...d, aps: [...(d.aps || [])] };
        for (let n = 0; n < 8 && d.next !== undefined; n++) {
          d = await Conn.send("wifi.scan.last", { from: d.next });
          if (d.scan_id !== all.scan_id) break;
          all.aps.push(...d.aps);
        }
        if (d.scan_id === all.scan_id) { renderScan(all); return; }
      }
    } catch (e) {
      failed("Can't load the scan results", e);
    } finally {
      scanLoading = null;
    }
    if (scanAgain) { scanAgain = false; await loadScan(); }
  })();
  return scanLoading;
}

function setScanning(on) {
  scanRunning = on;
  document.body.classList.toggle("busy", on || Conn.pending.size > 0);
  $("scan").classList.toggle("scanning", on);
  $("btn-scan").disabled = on;
  renderScanStatus();
}

// ---------------------------------------------------------------------------
// Packet monitor
// ---------------------------------------------------------------------------
const FRAME_TYPES = [
  ["beacon", "Beacon", "f_beacon"],
  ["probe_req", "Probe request", "f_probe_req"],
  ["probe_resp", "Probe response", "f_probe_resp"],
  ["auth", "Auth", "f_auth"],
  ["assoc", "Association", "f_assoc"],
  ["deauth", "Deauth", "f_deauth", true],
  ["disassoc", "Disassoc", "f_disassoc", true],
  ["action", "Action", "f_action"],
  ["data", "Data", "f_data"],
  ["ctrl", "Control", "f_ctrl"],
];
const sparkValues = [];
let monRunning = false;

function buildMonitor() {
  const types = $("m-types");
  for (const [key, label, learnKey, warn] of FRAME_TYPES) {
    const row = el("div", "trow" + (warn ? " warn" : ""));
    row.id = `mt-${key}`;
    const lbl = el("span", "lbl", label);
    lbl.append(infoBtn(learnKey, label));
    const track = el("div", "track");
    track.append(el("div", "fill"));
    row.append(lbl, track, el("span", "num", "0"));
    types.append(row);
  }
  const spark = $("m-spark");
  for (let i = 0; i < 60; i++) spark.append(el("i"));
  const chart = $("m-chart");
  for (let ch = 1; ch <= 13; ch++) {
    const col = el("div", "col");
    col.append(el("span", "n", ""), el("div", "bar calm"), el("span", "ch", String(ch)));
    chart.append(col);
  }
}

function fillModeOptions(home) {
  const sel = $("mon-mode");
  const keep = sel.value;
  sel.textContent = "";
  sel.append(new Option("Sweep all channels", "sweep"));
  for (let ch = 1; ch <= 13; ch++) {
    sel.append(new Option(ch === home ? `Channel ${ch} (hotspot)` : `Channel ${ch}`, String(ch)));
  }
  sel.value = keep || "sweep";
}

let lastSniff = { running: false };
function setMonitorRunning(d) {
  lastSniff = d;
  monRunning = d.running;
  setDevListening(d.running, d);
  $("mon").classList.toggle("scanning", d.running);
  $("btn-mon").textContent = d.running ? "Stop" : "Start";
  $("mon-mode").disabled = d.running;
  if (d.home_channel) fillModeOptions(d.home_channel);
  if (d.running) $("mon-mode").value = d.mode === "sweep" ? "sweep" : String(d.channel);
  $("m-status").textContent = d.running
    ? d.mode === "sweep"
      ? `Listening across channels 1-13, ${d.dwell_ms} ms each. Receive-only.`
      : `Listening on channel ${d.channel}. Receive-only.`
    : "Receive-only. Starts listening when you press Start.";
  // Monitor mode keeps the listener on; its own switch turns it off.
  const held = MM.armed && d.running;
  $("btn-mon").disabled = held;
  $("btn-dev").disabled = held;
  if (held) {
    $("m-status").textContent += " Monitor mode is keeping it on.";
    $("dev-status").textContent += " Monitor mode is keeping it on.";
  }
}

function renderStats(d) {
  if (!monRunning) setMonitorRunning(d);
  $("m-pps").textContent = d.pps;
  $("m-dev").textContent = d.devices + (d.devices_more ? "+" : "");
  $("m-own").textContent = d.own_pps;
  $("m-drops").textContent = d.drops;

  sparkValues.push(d.pps);
  if (sparkValues.length > 60) sparkValues.shift();
  const smax = Math.max(10, ...sparkValues);
  const bars = $("m-spark").children;
  const offset = 60 - sparkValues.length;
  for (let i = 0; i < 60; i++) {
    const v = i < offset ? 0 : sparkValues[i - offset];
    bars[i].style.height = `${Math.round((v / smax) * 100)}%`;
  }

  const tmax = Math.max(5, ...Object.values(d.types));
  for (const [key] of FRAME_TYPES) {
    const row = $(`mt-${key}`);
    const v = d.types[key] || 0;
    row.querySelector(".fill").style.width = `${Math.round((v / tmax) * 100)}%`;
    row.querySelector(".num").textContent = v;
    row.classList.toggle("hot", v > 0);
  }

  const cmax = Math.max(5, ...d.channels);
  const cols = $("m-chart").children;
  d.channels.forEach((v, i) => {
    cols[i].querySelector(".n").textContent = v ? String(v) : "";
    const bar = cols[i].querySelector(".bar");
    bar.style.height = `${Math.round((v / cmax) * 82)}%`;
    bar.classList.toggle("calm", v < cmax * 0.35);
  });
}

buildMonitor();
fillModeOptions(1);

// ---------------------------------------------------------------------------
// Devices tab (Stage 4): probe sniffer, client map, hidden SSID reveal and
// the beacon inspector. The board keeps the table; we poll it for whatever
// changed since last time (devices.list {since}) while the tab is open.
// ---------------------------------------------------------------------------
const dev = { aps: new Map(), clients: new Map(), now: 0, since: 0, evicted: -1, timer: null, busy: false };

function setDevListening(on, d) {
  $("dev").classList.toggle("scanning", on);
  $("btn-dev").textContent = on ? "Stop" : "Start";
  $("dev-status").textContent = !on
    ? "Listen-only. Press Start to listen on every channel."
    : d && d.mode === "channel"
      ? `Listening on channel ${d.channel} only. Receive-only: nothing is transmitted.`
      : "Listening on every channel. Receive-only: nothing is transmitted.";
}

function ago(ms) {
  const s = Math.max(0, Math.round((dev.now - ms) / 1000));
  if (s < 5) return "just now";
  if (s < 90) return `${s} s ago`;
  if (s < 5400) return `${Math.round(s / 60)} min ago`;
  return `${Math.round(s / 3600)} h ago`;
}

const learnable = (cls, text, key) => { const s = el("span", cls, text); s.dataset.learn = key; return s; };
const dot = () => document.createTextNode(" · ");

// Search box (both lists) and sort/filter choices, remembered on the phone.
const devQ = $("dev-q");
const sortSel = $("cl-sort"), dnSort = $("dn-sort"), dnFilter = $("dn-filter");
remember(sortSel, "dp.clsort");
remember(dnSort, "dp.dnsort");
remember(dnFilter, "dp.dnfilter");
devQ.addEventListener("input", () => { renderClients(); renderNets(); });
sortSel.addEventListener("change", renderClients);
dnSort.addEventListener("change", renderNets);
dnFilter.addEventListener("change", renderNets);
const rssiOf = (c) => (c.rssi === undefined ? -999 : c.rssi);
const apName = (a) => nickOf(a.bssid) || a.ssid || "‹hidden network›";

function renderClients() {
  const list = $("clients");
  const mode = sortSel.value;
  const q = devQ.value.trim().toLowerCase();
  const all = [...dev.clients.values()];
  const items = all
    .filter((c) => matches(q, nickOf(c.mac), c.vendor, c.mac, c.ssid, nickOf(c.bssid), ...c.probed))
    .sort(
      mode === "signal" ? (a, b) => rssiOf(b) - rssiOf(a) :
      mode === "named" ? (a, b) => !nickOf(a.mac) - !nickOf(b.mac) || b.last - a.last :
      (a, b) => b.last - a.last);
  $("cl-count").textContent = !all.length ? "" : items.length === all.length ? `(${all.length})` : `(${items.length} of ${all.length})`;
  $("dev-n-cl").textContent = all.length;
  list.textContent = "";
  if (!all.length) { list.append(el("div", "card muted", "Nothing heard yet. Press Start above.")); return; }
  if (!items.length) { list.append(el("div", "card muted", "No devices match your search.")); return; }

  if (mode === "network") {
    // One group per access point, biggest first; devices not connected to
    // anything (only probing) go last.
    const groups = new Map();
    for (const c of items) {
      const key = c.bssid || "";
      if (!groups.has(key)) groups.set(key, []);
      groups.get(key).push(c);
    }
    const keys = [...groups.keys()].sort((a, b) =>
      (a === "") - (b === "") || groups.get(b).length - groups.get(a).length);
    for (const key of keys) {
      const members = groups.get(key);
      const ap = dev.aps.get(key);
      const name = key ? (nickOf(key) || members[0].ssid || ap?.ssid || "‹hidden network›") : "Not connected";
      const head = el("div", "group-head");
      head.append(el("span", nickOf(key) ? "nick" : "", name), el("span", "muted", key ? ` ${key} · ${members.length}` : ` · ${members.length}`));
      if (key && ap) { head.classList.add("tap"); head.dataset.bssid = key; }
      list.append(head);
      for (const c of members) list.append(clientCard(c));
    }
    return;
  }
  for (const c of items) list.append(clientCard(c));
}

// The whole card opens the device inspector (which has an (i) on every
// field), so nothing on the card is a separate tap target.
function clientCard(c) {
  const card = el("div", "card ap tap");
  card.dataset.mac = c.mac;
  const nick = nickOf(c.mac);
  const maker = c.rand ? "Private address" : c.vendor || "Unknown maker";
  const sig = sigEl(c.rssi);
  delete sig.dataset.learn;
  card.append(el("span", nick ? "ssid nick" : "ssid", nick || maker), sig);
  const meta = el("div", "meta");
  if (nick) meta.append(el("span", "vendor", maker), dot());
  meta.append(el("span", "", c.mac), dot());
  if (c.bssid) meta.append(el("span", "vendor", `on ${nickOf(c.bssid) || c.ssid || c.bssid}`));
  else meta.append(el("span", "", "not connected"));
  meta.append(dot(), el("span", "ago", ago(c.last)));
  card.append(meta);
  if (c.probed.length || c.wildcard) {
    const p = el("div", "probed");
    p.append(el("span", "muted", "Looking for: "));
    for (const n of c.probed) p.append(el("span", "chip", n));
    if (c.wildcard) p.append(el("span", "chip", `any network ×${c.wildcard}`));
    card.append(p);
  }
  return card;
}

function renderNets() {
  const list = $("dnets");
  const q = devQ.value.trim().toLowerCase();
  const f = dnFilter.value;
  const all = [...dev.aps.values()];
  const weak = (a) => a.sec[0] === "open" || a.sec.includes("WEP");
  const items = all.filter((a) =>
    matches(q, nickOf(a.bssid), a.ssid, a.vendor, a.bssid) &&
    (f === "all" || (f === "weak" && weak(a)) || (f === "hidden" && a.hidden) ||
      (f === "busy" && a.clients > 0) || (f === "named" && nickOf(a.bssid))));
  const s = dnSort.value;
  items.sort(
    s === "name" ? (a, b) => byName(apName(a), apName(b)) :
    s === "channel" ? (a, b) => a.ch - b.ch || b.rssi - a.rssi :
    s === "devices" ? (a, b) => b.clients - a.clients || b.rssi - a.rssi :
    s === "recent" ? (a, b) => b.last - a.last :
    (a, b) => b.rssi - a.rssi);
  $("dn-count").textContent = !all.length ? "" : items.length === all.length ? `(${all.length})` : `(${items.length} of ${all.length})`;
  $("dev-n-aps").textContent = all.length;
  $("dev-n-hid").textContent = all.filter((a) => a.hidden).length;
  list.textContent = "";
  if (!all.length) { list.append(el("div", "card muted", "Tap a network for its details.")); return; }
  if (!items.length) { list.append(el("div", "card muted", "Nothing matches. Clear the search or pick \"All networks\".")); return; }
  for (const a of items) {
    const card = el("div", "card ap tap");
    card.dataset.bssid = a.bssid;
    const nick = nickOf(a.bssid);
    const sig = sigEl(a.rssi);
    delete sig.dataset.learn;
    card.append(el("span", "ssid" + (nick ? " nick" : a.ssid ? "" : " hidden"), apName(a)), sig);
    const meta = el("div", "meta");
    if (nick) meta.append(el("span", "", a.ssid || "‹hidden›"), dot());
    if (a.hidden) {
      meta.append(el("span", "badge" + (a.revealed ? "" : " wep"), a.revealed ? `revealed · ${a.revealed}` : "hidden"), dot());
    }
    meta.append(
      el("span", "vendor", a.vendor || "unknown vendor"), dot(),
      el("span", "", `ch ${a.ch}`), dot(),
      el("span", "badge" + (weak(a) ? " open" : ""), a.sec.join(" + ")), dot(),
      el("span", "", `${a.clients} device${a.clients === 1 ? "" : "s"}`), dot(),
      el("span", "ago", ago(a.last)),
    );
    card.append(meta);
    list.append(card);
  }
}

async function pollDevices(full = false) {
  if (dev.busy || !Conn.ws || Conn.ws.readyState !== WebSocket.OPEN) return;
  dev.busy = true;
  try {
    // The board sends 16 entries per reply; ask again with {from: next}
    // until there is no "next". Collect everything first, then show it.
    const since = full ? 0 : dev.since;
    const aps = [], clients = [];
    let d, first = null;
    let from = 0;
    for (let n = 0; n < 16; n++) {
      d = await Conn.send("devices.list", { since, from });
      if (!first) first = d;
      aps.push(...d.aps);
      clients.push(...d.clients);
      if (d.next === undefined) break;
      from = d.next;
    }
    if (!full && dev.evicted !== -1 && first.evicted !== dev.evicted) {
      dev.busy = false;
      return pollDevices(true);  // something was replaced or cleared: start over
    }
    if (full) { dev.aps.clear(); dev.clients.clear(); }
    dev.evicted = first.evicted;
    dev.now = first.now;
    dev.since = first.now;  // the first page's time: changes during paging show next poll
    for (const a of aps) dev.aps.set(a.bssid, a);
    for (const c of clients) dev.clients.set(c.mac, c);
    renderClients();
    renderNets();
  } catch (e) {
    // ignore: the next poll tries again
  } finally {
    dev.busy = false;
  }
}

// Poll every 3 s while the Devices tab is on screen.
setInterval(() => {
  if (document.visibilityState !== "visible") return;
  if (!$("dev").classList.contains("tab-on")) return;
  if (monRunning || dev.evicted === -1) pollDevices(dev.evicted === -1);
}, 3000);
document.addEventListener("click", (ev) => {
  if (ev.target.closest('[data-tab-btn="devices"]')) pollDevices(dev.evicted === -1);
});

$("btn-dev").addEventListener("click", async () => {
  try {
    if (monRunning) await Conn.send("sniff.stop");
    else radioSwitched(await Conn.send("sniff.start", { mode: "sweep" }));
  } catch (e) {
    failed("Can't listen", e);
  }
});

$("btn-dev-clear").addEventListener("click", async () => {
  try {
    await Conn.send("devices.clear");
    await pollDevices(true);
  } catch (e) {
    failed("Can't clear", e);
  }
});

Conn.on("devices.reveal", (d) => {
  note(`hidden network ${d.bssid} is "${d.ssid}" (learned from a ${d.how})`);
  pollDevices();
});

// Beacon inspector ----------------------------------------------------------
function kvRow(body, label, learnKey, value, cls) {
  const dt = el("dt", "", label);
  if (learnKey) dt.append(infoBtn(learnKey, label));
  const dd = el("dd", cls || "", value);
  body.append(dt, dd);
}

let insMac = null; // whose details are open in the inspector

// Opens the sheet; the nickname box and Hunt button work on `mac`.
function showInspector(title, mac) {
  insMac = mac;
  const nick = nickOf(mac);
  $("ins-title").textContent = nick ? `★ ${nick}` : title;
  $("nick-in").value = nick || "";
  $("ins-msg").textContent = "";
  $("ins-hunt").disabled = false;
  $("ins-hunt").hidden = false;
  $("ins-mine").hidden = true;  // openLan shows it for NEW devices
  $("ins-actions").hidden = false;
  $("ins-explain").textContent = "";
  BLE.insAddr = null;  // a Bluetooth device sets it again after this
  const sheet = $("inspect-sheet");
  sheet.hidden = false;
  sheet.scrollTop = 0;
  requestAnimationFrame(() => sheet.classList.add("open"));
}

const CHANGE_WORDS = { security_down: "security weaker", security_up: "security stronger", wps_on: "WPS on", channel: "channel", country: "country" };
const sigText = (rssi) => `${SIG_WORDS[sigLevel(rssi) - 1]}, ${rssi} dBm`;

async function openInspector(bssid) {
  let a;
  try {
    a = await Conn.send("devices.ap", { bssid });
  } catch (e) {
    failed("Can't open details", e);
    return;
  }
  dev.now = a.now;
  const b = $("ins-body");
  b.textContent = "";
  if (nickOf(a.bssid)) kvRow(b, "Network name", "ssid", a.ssid || "‹hidden›");
  kvRow(b, "BSSID", "bssid", a.bssid);
  kvRow(b, "Vendor", a.rand ? "randomized" : "vendor", a.rand ? "randomized MAC" : a.vendor || "unknown");
  if (a.hidden) {
    kvRow(b, "Hidden", "hidden_reveal",
      a.revealed ? `yes, name revealed by a ${a.revealed}` : `yes, name not seen yet (${a.ssid_len ? a.ssid_len + " characters long" : "length hidden too"})`);
  }
  kvRow(b, "Channel", "channel", String(a.ch));
  kvRow(b, "Signal", "rssi", `${sigText(a.rssi)} now, best ${a.rssi_best} dBm`);
  const weak = a.sec.includes("open") || a.sec.includes("WEP");
  kvRow(b, "Security", "security", a.sec.join(" + "), weak ? "bad" : "good");
  kvRow(b, "Protected mgmt frames", "pmf", a.pmf, a.pmf === "off" ? "bad" : "good");
  kvRow(b, "WPS", "wps", a.wps ? "on" : "not advertised", a.wps ? "bad" : "");
  kvRow(b, "802.11 modes", "phy", a.phy.join(", "));
  kvRow(b, "Top basic rate", "max_rate", `${a.max_mbps} Mb/s`);
  kvRow(b, "Beacon interval", "beacon_interval", `${a.interval_ms} ms`);
  if (a.country) kvRow(b, "Country", "country", a.country);
  if (a.normal) {
    // Trusted radio: how it looked when trusted, and whether that still holds.
    const n = a.normal;
    const txt = [n.sec, `PMF ${n.pmf}`, n.wps ? "WPS on" : "WPS off", n.ch ? `ch ${n.ch}` : "", n.country || ""]
      .filter(Boolean).join(", ");
    const diff = (a.changed || []).map((c) => CHANGE_WORDS[c] || c);
    kvRow(b, "Normal (trusted)", "normal_fp", `${txt}\n${diff.length ? `Changed: ${diff.join(", ")}` : "No change"}`,
      diff.length ? "bad" : "good");
  }
  kvRow(b, "Beacons heard", "f_beacon", String(a.beacons));
  kvRow(b, "First / last heard", "last_seen", `${ago(a.first)} / ${ago(a.last)}`);
  kvRow(b, "Devices on it", "client_map",
    a.client_list.length ? a.client_list.map((m) => (nickOf(m) ? `${m} (${nickOf(m)})` : m)).join("\n") : "none seen");
  showInspector(a.ssid || "‹hidden network›", a.bssid);
  setTrustRow(a.bssid);
}

// Device inspector: everything the last devices.list said about a client.
function openClient(mac) {
  const c = dev.clients.get(mac);
  if (!c) return;
  const b = $("ins-body");
  b.textContent = "";
  kvRow(b, "MAC address", c.rand ? "randomized" : "vendor", c.mac);
  kvRow(b, "Maker", c.rand ? "randomized" : "vendor", c.rand ? "private (randomized) address" : c.vendor || "unknown");
  kvRow(b, "Connected to", "client_map", c.bssid ? `${nickOf(c.bssid) || c.ssid || "‹hidden›"}\n${c.bssid}` : "nothing we've seen");
  if (c.ch) kvRow(b, "Channel", "channel", String(c.ch));
  kvRow(b, "Signal", "rssi", c.rssi === undefined ? "not heard transmitting yet" : sigText(c.rssi));
  kvRow(b, "Looking for", "probe_sniffer", c.probed.length ? c.probed.join("\n") : "no named networks");
  if (c.wildcard) kvRow(b, "Any-network probes", "wildcard_probe", String(c.wildcard));
  kvRow(b, "First / last heard", "last_seen", `${ago(c.first)} / ${ago(c.last)}`);
  showInspector(c.rand ? "Private address" : c.vendor || "Unknown maker", c.mac);
  setTrustRow(null);
}

function closeInspector() {
  BLE.insAddr = null;
  const sheet = $("inspect-sheet");
  sheet.classList.remove("open");
  setTimeout(() => { sheet.hidden = true; }, 260);
}

document.addEventListener("click", (ev) => {
  if (ev.target.closest("#ins-close")) { closeInspector(); return; }
  // Taps on an (i) inside a card open its explanation, not the inspector.
  if (ev.target.closest("[data-learn]") || ev.target.closest("#learn-sheet") || ev.target.closest("#hunt")) return;
  const card = ev.target.closest("#dnets .ap[data-bssid], #clients .group-head[data-bssid]");
  if (card) { openInspector(card.dataset.bssid); return; }
  const cl = ev.target.closest("#clients .ap[data-mac]");
  if (cl) { openClient(cl.dataset.mac); return; }
  const sheet = $("inspect-sheet");
  if (sheet.classList.contains("open") && !ev.target.closest("#inspect-sheet")) closeInspector();
});

// Nickname: "" removes it. The board tells every phone (names.changed).
$("nick-form").addEventListener("submit", async (ev) => {
  ev.preventDefault();
  if (!insMac) return;
  const name = $("nick-in").value.trim();
  try {
    const d = await Conn.send("names.set", { mac: insMac, name });
    $("ins-msg").textContent = d.name ? `Saved as "${d.name}" on the board.` : "Nickname removed.";
    if (d.name) $("ins-title").textContent = `★ ${d.name}`;
  } catch (e) {
    $("ins-msg").textContent = e.message;
  }
  $("nick-in").blur();
});

// ---------------------------------------------------------------------------
// Hunt mode (Stage 4b): the board parks on the target's channel and sends
// hunt.rssi four times a second. Smoothed a little so the number doesn't
// jitter while you walk.
// ---------------------------------------------------------------------------
const HUNT_N = 60; // 15 s of history
const H = { mac: null, ema: null, hist: [], best: null, lock: null };
const huntFrac = (rssi) => Math.min(1, Math.max(0, (rssi + 95) / 65)); // -95 .. -30 dBm
for (let i = 0; i < HUNT_N; i++) $("hunt-spark").append(el("i"));

function showHunt(d) {
  if (H.mac !== d.mac) { H.ema = null; H.hist = []; H.best = null; }
  H.mac = d.mac;
  const a = dev.aps.get(d.mac), c = dev.clients.get(d.mac);
  $("hunt-title").textContent = nickOf(d.mac) ||
    (a ? apName(a) : c ? (c.rand ? "Private address" : c.vendor || "Unknown maker") : d.mac);
  $("hunt-sub").textContent = `${d.ap ? "Network" : "Device"} ${d.mac} · listening on channel ${d.ch}`;
  $("hunt").hidden = false;
  drawHunt(null);
  // Keep the screen on while hunting, where the browser allows it.
  try { navigator.wakeLock?.request("screen").then((l) => { H.lock = l; }).catch(() => {}); } catch {}
}

function hideHunt() {
  $("hunt").hidden = true;
  H.mac = null;
  try { H.lock?.release(); } catch {}
  H.lock = null;
}

function drawHunt(d) {
  const v = H.ema;
  const stale = v === null || !d || d.quiet_ms === undefined || d.quiet_ms > 3000;
  $("hunt").classList.toggle("stale", stale);
  $("hunt-num").textContent = v === null ? "—" : String(Math.round(v));
  const lv = v === null ? 0 : sigLevel(v);
  $("hunt-word").textContent = v === null ? "listening" : SIG_WORDS[lv - 1];
  const arc = $("hunt-arc");
  arc.setAttribute("stroke-dashoffset", String(75 - (v === null ? 0 : huntFrac(v)) * 75));
  arc.style.stroke = lv === 1 ? "var(--orange)" : lv === 2 ? "var(--magenta)" : "var(--cyan)";
  const tick = $("hunt-best-tick");
  tick.removeAttribute("hidden");
  tick.style.display = H.best === null ? "none" : "";
  if (H.best !== null) tick.setAttribute("stroke-dashoffset", String(-huntFrac(H.best) * 75));
  $("hunt-bestv").textContent = H.best === null ? "—" : String(H.best);
  $("hunt-fps").textContent = d ? String(d.frames * 4) : "0";
  $("hunt-quiet").textContent = !d || d.quiet_ms === undefined ? "—" : d.quiet_ms < 1500 ? "now" : `${Math.round(d.quiet_ms / 1000)} s`;

  // Warmer / colder: now against about 2 seconds ago.
  let prev = null;
  for (let i = H.hist.length - 9; i >= 0 && i >= H.hist.length - 16 && prev === null; i--) prev = H.hist[i];
  const tr = $("hunt-trend");
  tr.className = "trend";
  if (v === null) tr.textContent = "";
  else if (stale) tr.textContent = "not hearing it right now";
  else if (prev === null) tr.textContent = "";
  else if (v - prev >= 3) { tr.textContent = "▲ warmer"; tr.classList.add("up"); }
  else if (prev - v >= 3) { tr.textContent = "▼ colder"; tr.classList.add("down"); }
  else tr.textContent = "steady";

  const bars = $("hunt-spark").children;
  const off = HUNT_N - H.hist.length;
  for (let i = 0; i < HUNT_N; i++) {
    const x = i < off ? null : H.hist[i - off];
    bars[i].style.height = x === null ? "0" : `${Math.max(3, Math.round(huntFrac(x) * 100))}%`;
  }
}

Conn.on("hunt.rssi", (d) => {
  if ($("hunt").hidden) return;
  if (d.rssi !== undefined) H.ema = H.ema === null ? d.rssi : H.ema * 0.6 + d.rssi * 0.4;
  H.hist.push(d.rssi === undefined ? null : H.ema);
  if (H.hist.length > HUNT_N) H.hist.shift();
  if (d.best !== undefined) H.best = d.best;
  drawHunt(d);
});

Conn.on("hunt.state", (d) => {
  if (!d.active) {
    if (!$("hunt").hidden) { hideHunt(); note("hunt ended"); }
  } else if ($("hunt").hidden || H.mac !== d.mac) {
    showHunt(d);
  }
});

$("hunt-stop").addEventListener("click", async () => {
  try { await Conn.send("hunt.stop"); } catch (e) { failed("Hunt", e); }
  hideHunt();
});

$("ins-hunt").addEventListener("click", async () => {
  if (!insMac) return;
  $("ins-hunt").disabled = true;
  $("ins-msg").textContent = "Starting…";
  try {
    const d = await Conn.send("hunt.start", { mac: insMac });
    radioSwitched(d);
    closeInspector();
    showHunt(d);
  } catch (e) {
    $("ins-msg").textContent = e.message;
  } finally {
    $("ins-hunt").disabled = false;
  }
});

// ---------------------------------------------------------------------------
// Monitor mode and alerts (Stage 5). The board runs the detectors and keeps
// the alert list; this page shows it, buzzes/beeps for new ones, and opens an
// "explain this finding" sheet for each.
// ---------------------------------------------------------------------------
const MM = { armed: false, boot: false, listening: false, unread: 0, alerts: new Map(), boardNow: 0, at: 0 };
const trustedSet = new Map(); // bssid -> ssid

// Board times (millis) -> "x s ago", using the last "now" the board sent.
function boardAgo(ms) {
  const nowBoard = MM.boardNow + (Date.now() - MM.at);
  const s = Math.max(0, Math.round((nowBoard - ms) / 1000));
  if (s < 5) return "just now";
  if (s < 90) return `${s} s ago`;
  if (s < 5400) return `${Math.round(s / 60)} min ago`;
  return `${Math.round(s / 3600)} h ago`;
}
function noteBoardNow(now) { if (now !== undefined) { MM.boardNow = now; MM.at = Date.now(); } }

function renderMM(d) {
  MM.armed = d.armed; MM.boot = d.boot; MM.listening = d.listening; MM.unread = d.unread; MM.waiting = d.waiting;
  $("mm").classList.toggle("scanning", d.armed && d.listening);
  $("btn-mm").textContent = d.armed ? "Turn off" : "Turn on";
  $("mm-boot").checked = d.boot;
  $("mm-status").textContent = d.armed
    ? d.listening ? "Watching every channel. You'll be alerted here."
      : d.waiting === "bluetooth" ? "On, waiting for Bluetooth to stop."
      : d.waiting === "network" ? "On, waiting until you leave the network."
      : "On. Resuming listening in a moment…"
    : d.listening ? "Off, but the detectors are running while DeadPixel listens." : "Off. Detectors still run whenever DeadPixel is listening.";
  const badge = $("mon-badge");
  badge.hidden = !d.unread;
  badge.textContent = d.unread > 9 ? "9+" : String(d.unread);
  setMonitorRunning(lastSniff);
}

function loadAlerts(d) {
  noteBoardNow(d.now);
  MM.alerts.clear();
  for (const a of d.alerts) MM.alerts.set(a.id, a);
  renderAlerts();
}

const alertWhere = (a) => a.kind === "new_lan_device" ? `${a.ssid ? `"${a.ssid}"` : "your network"} · ${a.bssid || ""}` : a.kind === "tracker" ? `${a.ssid || "tracker"} · ${a.bssid || ""} · Bluetooth` : [a.ssid ? `"${a.ssid}"` : a.bssid ? "unknown network" : "many networks", a.ch ? `ch ${a.ch}` : ""].filter(Boolean).join(" · ");

function renderAlerts() {
  const box = $("alerts");
  box.textContent = "";
  const list = [...MM.alerts.values()].sort((x, y) => y.first - x.first);
  $("al-count").textContent = list.length ? `(${list.length})` : "";
  if (!list.length) {
    box.append(el("div", "card muted", "No alerts. Turn on monitor mode to start watching."));
    return;
  }
  for (const a of list) {
    const c = el("div", `card ap alert sev-${a.sev}${a.read ? "" : " unread"}`);
    c.dataset.alert = a.id;
    c.append(el("span", "ssid", a.title), el("span", `sevtag sev-${a.sev}`, a.sev === "high" ? "high" : a.sev === "warn" ? "check" : "info"));
    const meta = el("span", "meta");
    meta.append(alertWhere(a));
    if (a.kind === "deauth_flood") meta.append(dot(), `${a.count} frames`);
    meta.append(dot(), el("span", "ago", boardAgo(a.last)));
    c.append(meta);
    if (a.note) c.append(el("span", "note", a.note));
    box.append(c);
  }
}

// --- What changed card (docs/what-changed.md, step 2) ------------------------
const WC = { st: null, newList: [], showNew: false, busy: false };
function wcAgo(s) {
  if (s < 90) return "just now";
  if (s < 5400) return `${Math.round(s / 60)} min ago`;
  return `${Math.round(s / 3600)} h ago`;
}
function renderWC() {
  const st = WC.st;
  if (!st) return;
  const parts = [];
  if (st.set) parts.push(st.set_s_ago !== undefined ? `Normal set ${wcAgo(st.set_s_ago)}` : "Normal set", `${st.networks} network${st.networks === 1 ? "" : "s"}`);
  if (st.trusted) parts.push(`${st.trusted} trusted router${st.trusted === 1 ? "" : "s"}`);
  $("wc-summary").textContent = parts.length ? parts.join(" · ")
    : "Nothing to compare with yet. Trust your router on the Devices tab, then tap \"This is normal\".";
  const paused = !st.listening;
  $("wc-paused").hidden = !paused || !(st.set || st.trusted);
  $("wc-paused-why").textContent = st.waiting === "bluetooth" ? "the Bluetooth scan has the radio (one radio mode at a time). It carries on when the scan stops."
    : st.waiting === "network" ? "the board is on a network (one radio mode at a time). Leave it, or turn on monitor mode to compare later."
    : "DeadPixel isn't listening. Turn on monitor mode, or listen on the Devices tab.";
  const rows = $("wc-rows");
  rows.textContent = "";
  for (const c of st.changes || []) {
    const r = el("div", "card ap alert warn");
    r.dataset.wcInspect = c.bssid;
    r.append(el("span", "ssid", `⚠ ${c.ssid}`), el("span", "sevtag sev-warn", "check"));
    r.append(el("span", "meta", `Changed: ${(c.changed || []).map((x) => CHANGE_WORDS[x] || x).join(", ")}`));
    rows.append(r);
  }
  if (st.set) {
    const r = el("div", "card ap");
    const head = el("span", "ssid", st.new_count ? `● ${st.new_count} new network${st.new_count === 1 ? "" : "s"} nearby` : "No new networks nearby");
    head.append(infoBtn("new_neighbors", "New networks nearby"));
    r.append(head);
    if (st.new_count) {
      const b = el("button", "btn small cyan", WC.showNew ? "hide" : "show");
      b.type = "button";
      b.id = "wc-toggle";
      r.append(b);
    }
    rows.append(r);
  }
  if (st.lan && st.lan.here && st.lan.new) {
    const r = el("div", "card ap");
    const head = el("span", "ssid", `● ${st.lan.new} new device${st.lan.new === 1 ? "" : "s"} on ${st.lan.ssid}`);
    head.append(infoBtn("find_new_lan_device", "New device on your network"));
    r.append(head, el("span", "meta", "Network tab: look for the NEW tags."));
    rows.append(r);
  }
  if (!st.new_count) WC.showNew = false;
  $("wc-forget").hidden = !st.set;
  renderWCNew();
}
function renderWCNew() {
  const box = $("wc-new");
  box.hidden = !WC.showNew;
  $("wc-more").hidden = !WC.showNew || WC.next === undefined;
  if (!WC.showNew) return;
  box.textContent = "";
  for (const n of WC.newList) {
    const c = el("div", "card ap");
    c.dataset.wcInspect = n.bssid;
    c.append(el("span", "ssid", nickOf(n.bssid) || n.ssid || "‹hidden network›"));
    const ok = el("button", "btn small", "That's fine");
    ok.type = "button";
    ok.dataset.wcOk = n.bssid;
    c.append(ok);
    c.append(el("span", "meta", [`ch ${n.ch}`, n.sec, n.vendor || "", sigText(n.rssi)].filter(Boolean).join(" · ")));
    box.append(c);
  }
}
async function loadWC(withList) {
  try {
    WC.st = await Conn.send("norm.status");
    if (withList || WC.showNew) {
      WC.newList = WC.st.new || [];
      WC.next = WC.st.next;
    }
    renderWC();
  } catch (e) {
    $("wc-msg").textContent = e.message;
  }
}
async function moreWC() {
  if (WC.next === undefined) return;
  try {
    const p = await Conn.send("norm.status", { from: WC.next });
    WC.newList.push(...(p.new || []));
    WC.next = p.next;
    renderWCNew();
  } catch (e) {
    $("wc-msg").textContent = e.message;
  }
}
$("wc-more").addEventListener("click", moreWC);
$("wc-set").addEventListener("click", async () => {
  if (WC.st && WC.st.set && !confirm("Replace what's normal with the networks heard right now? Only do this somewhere you know, like home.")) return;
  $("wc-msg").textContent = "";
  try {
    const r = await Conn.send("norm.set");
    $("wc-msg").textContent = `Saved: ${r.networks} network${r.networks === 1 ? "" : "s"} are normal now.`;
    WC.showNew = false;
    loadWC(false);
  } catch (e) {
    $("wc-msg").textContent = e.message;
  }
});
$("wc-forget").addEventListener("click", async () => {
  if (!confirm("Forget what's normal? New networks won't be counted until you tap \"This is normal\" again.")) return;
  try {
    await Conn.send("norm.forget");
    $("wc-msg").textContent = "Forgotten.";
    WC.showNew = false;
    loadWC(false);
  } catch (e) {
    $("wc-msg").textContent = e.message;
  }
});
$("wc-rows").addEventListener("click", (ev) => {
  if (ev.target.closest("#wc-toggle")) {
    WC.showNew = !WC.showNew;
    if (WC.showNew) loadWC(true);
    else renderWC();
    return;
  }
  const r = ev.target.closest("[data-wc-inspect]");
  if (r) openInspector(r.dataset.wcInspect);
});
$("wc-new").addEventListener("click", async (ev) => {
  const ok = ev.target.closest("[data-wc-ok]");
  if (ok) {
    try {
      await Conn.send("norm.accept", { bssid: ok.dataset.wcOk });
      WC.newList = WC.newList.filter((n) => n.bssid !== ok.dataset.wcOk);
      loadWC(false);
    } catch (e) {
      $("wc-msg").textContent = e.message;
    }
    return;
  }
  const r = ev.target.closest("[data-wc-inspect]");
  if (r) openInspector(r.dataset.wcInspect);
});
// Counts changed on the board, or something that feeds the card did.
let wcTimer = null;
const wcSoon = () => { clearTimeout(wcTimer); wcTimer = setTimeout(() => loadWC(false), 400); };
Conn.on("norm.changed", wcSoon);
Conn.on("trust.changed", wcSoon);
Conn.on("monitor.state", wcSoon);
Conn.on("monitor.alert", (a) => { if (CHANGE_KINDS.has(a.kind)) wcSoon(); });

// Re-draw the "ago" times now and then while the Monitor tab is showing.
setInterval(() => { if ($("mm").classList.contains("tab-on") && MM.alerts.size) renderAlerts(); }, 10000);

// --- Buzz and beep (settings saved on this phone) ---------------------------
const canBuzz = "vibrate" in navigator;
const pref = (k, def) => { try { const v = localStorage.getItem(k); return v === null ? def : v === "1"; } catch { return def; } };
const setPref = (k, on) => { try { localStorage.setItem(k, on ? "1" : "0"); } catch {} };
$("al-buzz").checked = pref("dp.buzz", true);
$("al-beep").checked = pref("dp.beep", false);
$("al-buzz").addEventListener("change", (e) => setPref("dp.buzz", e.target.checked));
$("al-beep").addEventListener("change", (e) => { setPref("dp.beep", e.target.checked); unlockAudio(); });
if (!canBuzz) {
  $("al-buzz").disabled = true;
  $("al-buzz-note").textContent = "This phone's browser doesn't let web pages vibrate (iPhones never do). Use Beep instead.";
}

// Phones only allow sound after a tap, so the first tap anywhere unlocks it.
let audio = null;
function unlockAudio() {
  try {
    audio = audio || new (window.AudioContext || window.webkitAudioContext)();
    if (audio.state === "suspended") audio.resume();
  } catch {}
}
document.addEventListener("click", unlockAudio, { capture: true });

function beep(high) {
  if (!audio) return;
  const t = audio.currentTime;
  const tones = high ? [988, 740, 988, 740] : [880, 660];
  tones.forEach((f, i) => {
    const o = audio.createOscillator(), g = audio.createGain();
    o.type = "square";
    o.frequency.value = f;
    g.gain.setValueAtTime(0.0001, t + i * 0.16);
    g.gain.exponentialRampToValueAtTime(0.18, t + i * 0.16 + 0.01);
    g.gain.exponentialRampToValueAtTime(0.0001, t + i * 0.16 + 0.14);
    o.connect(g).connect(audio.destination);
    o.start(t + i * 0.16);
    o.stop(t + i * 0.16 + 0.15);
  });
}

function signal(high) {
  if ($("al-buzz").checked && canBuzz) { try { navigator.vibrate(high ? [220, 90, 220, 90, 420] : [200]); } catch {} }
  if ($("al-beep").checked) beep(high);
}
$("btn-al-test").addEventListener("click", () => {
  unlockAudio();
  if ($("al-buzz").checked && canBuzz) { try { navigator.vibrate([220, 90, 220, 90, 420]); } catch {} }
  setTimeout(() => beep(true), 50); // test plays the beep even if it's switched off
});

// --- New alerts --------------------------------------------------------------
let toastTimer = null;
let toastId = null;
function showToast(a) {
  toastId = a.id;
  $("toast-title").textContent = `⚠ ${a.title}`;
  $("toast-sub").textContent = `${alertWhere(a)}. Tap to see what it means.`;
  $("toast").hidden = false;
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => { $("toast").hidden = true; }, 9000);
}
$("notice").addEventListener("click", () => { $("notice").hidden = true; });
$("toast").addEventListener("click", () => {
  $("toast").hidden = true;
  showTab("monitor");
  if (toastId !== null) openFinding(toastId);
});

Conn.on("monitor.state", renderMM);
// An alert this page hasn't seen before is "new", even if it arrives as an
// update: the first message may have been lost while the board's radio was
// away listening on another channel.
function takeAlert(a) {
  const fresh = !MM.alerts.has(a.id) && !a.read;
  MM.alerts.set(a.id, a);
  if (fresh) {
    note(`ALERT: ${a.title} · ${alertWhere(a)}`);
    showToast(a);
    signal(a.sev === "high");
  }
  if (!$("finding-sheet").hidden && fdId === a.id) openFinding(a.id, true);
}
Conn.on("monitor.alert", (a) => {
  noteBoardNow(a.now);
  takeAlert(a);
  renderAlerts();
});

// Safety net: telemetry (every 2 s) carries the board's newest alert id. If
// it's one we don't have, fetch the list.
let alertsFetching = false;
async function checkAlerts(newest) {
  if (!newest || MM.alerts.has(newest) || alertsFetching) return;
  alertsFetching = true;
  try {
    const d = await Conn.send("monitor.alerts");
    noteBoardNow(d.now);
    for (const a of [...d.alerts].reverse()) takeAlert(a);
    renderAlerts();
  } catch {} finally {
    alertsFetching = false;
  }
}

// Seeing the Monitor tab counts as reading the alerts (the LED calms down).
setInterval(() => {
  if (MM.unread && document.visibilityState === "visible" && $("mm").classList.contains("tab-on")) {
    Conn.send("monitor.ack").catch(() => {});
  }
}, 3000);

$("btn-al-read").addEventListener("click", () => Conn.send("monitor.ack").catch((e) => failed("Alerts", e)));
$("btn-al-clear").addEventListener("click", async () => {
  try { await Conn.send("monitor.clear"); MM.alerts.clear(); renderAlerts(); } catch (e) { failed("Alerts", e); }
});
$("btn-demo").addEventListener("click", async () => {
  unlockAudio();
  try { await Conn.send("monitor.test", { kind: $("demo-kind").value }); } catch (e) { failed("Demo alert", e); }
});

$("btn-mm").addEventListener("click", async () => {
  try {
    const d = await Conn.send(MM.armed ? "monitor.stop" : "monitor.start");
    renderMM(d);
    radioSwitched(d);
  } catch (e) { failed("Monitor mode", e); }
});
$("mm-boot").addEventListener("change", async (ev) => {
  try { renderMM(await Conn.send("monitor.boot", { on: ev.target.checked })); }
  catch (e) { ev.target.checked = !ev.target.checked; failed("Monitor mode", e); }
});

// --- Explain this finding ---------------------------------------------------
let fdId = null;
// Alerts about your own trusted radio changing (docs/what-changed.md).
const CHANGE_KINDS = new Set(["security_down", "security_up", "wps_on", "radio_changed", "new_lan_device"]);
function openFinding(id, refresh = false) {
  const a = MM.alerts.get(Number(id));
  if (!a) return;
  fdId = a.id;
  $("fd-title").textContent = a.title;
  const sev = $("fd-sev");
  sev.textContent = "";
  sev.append(el("span", `sevtag sev-${a.sev}`, a.sev === "high" ? "high: look now" : a.sev === "warn" ? "worth checking" : "probably harmless"));
  const b = $("fd-body");
  b.textContent = "";
  const bt = a.kind === "tracker";  // Bluetooth: an address, not a network
  if (bt) {
    if (a.ssid) kvRow(b, "What it is", "ble_kind", `${a.ssid} (likely)`);
    if (a.bssid) kvRow(b, "Bluetooth address", "ble_address", a.bssid);
  }
  if (a.ssid && !bt) kvRow(b, "Network", "ssid", nickOf(a.bssid) ? `${a.ssid} (${nickOf(a.bssid)})` : a.ssid);
  if (a.bssid && !bt) {
    const macKey = /private/.test(a.note || "") ? "private_mac" : "lan_mac";  // a made-up address?
    if (a.kind === "new_lan_device") kvRow(b, "MAC", macKey, a.bssid);
    else kvRow(b, "BSSID", "bssid", a.bssid);
  }
  if (a.ch) kvRow(b, "Channel", "channel", String(a.ch));
  if (a.rssi) kvRow(b, "Signal", "rssi", sigText(a.rssi));
  if (a.kind === "deauth_flood") kvRow(b, "Frames", "f_deauth", String(a.count));
  if (a.note) kvRow(b, "Detail", null, a.note);
  kvRow(b, "First / last seen", "last_seen", `${boardAgo(a.first)} / ${boardAgo(a.last)}`);
  const e = learn[a.learn] || {};
  const box = $("fd-explain");
  box.textContent = "";
  if (e.what) box.append(el("h4", "", "What it is"), el("p", "", e.what));
  if (e.why) box.append(el("h4", "", "Should I worry?"), el("p", "", e.why));
  const more = el("div");
  fillExplain(more, e);
  box.append(...more.childNodes);
  const demo = (a.bssid || "").startsWith("02:de:ad");
  const changed = CHANGE_KINDS.has(a.kind);  // "what changed": your own router
  $("fd-hunt").hidden = !a.bssid || a.kind === "deauth_flood" || bt || changed || demo;
  $("fd-trust").hidden = a.kind !== "rogue_ap" || demo;
  $("fd-accept").hidden = !changed || demo;
  $("fd-accept").textContent = a.kind === "new_lan_device" ? "It's mine" : "That's fine, update normal";
  if (!refresh) $("fd-msg").textContent = "";
  const sheet = $("finding-sheet");
  if (refresh) return;
  sheet.hidden = false;
  sheet.scrollTop = 0;
  requestAnimationFrame(() => sheet.classList.add("open"));
}
function closeFinding() {
  const sheet = $("finding-sheet");
  sheet.classList.remove("open");
  fdId = null;
  setTimeout(() => { if (fdId === null) sheet.hidden = true; }, 260);
}
document.addEventListener("click", (ev) => {
  if (ev.target.closest("#fd-close")) { closeFinding(); return; }
  if (ev.target.closest("[data-learn]") || ev.target.closest("#learn-sheet") || ev.target.closest("#hunt") || ev.target.closest("#toast")) return;
  const card = ev.target.closest("#alerts .alert[data-alert]");
  if (card) { openFinding(card.dataset.alert); return; }
  const sheet = $("finding-sheet");
  if (sheet.classList.contains("open") && !ev.target.closest("#finding-sheet")) closeFinding();
});

$("fd-hunt").addEventListener("click", async () => {
  const a = MM.alerts.get(fdId);
  if (!a || !a.bssid) return;
  $("fd-msg").textContent = "Starting…";
  try {
    const d = await Conn.send("hunt.start", { mac: a.bssid });
    radioSwitched(d);
    closeFinding();
    showHunt(d);
  } catch (e) {
    $("fd-msg").textContent = e.message;
  }
});
$("fd-trust").addEventListener("click", async () => {
  const a = MM.alerts.get(fdId);
  if (!a || !a.bssid) return;
  try {
    await Conn.send("trust.add", { bssid: a.bssid });
    await Conn.send("monitor.dismiss", { id: a.id });
    MM.alerts.delete(a.id);
    renderAlerts();
    closeFinding();
  } catch (e) {
    $("fd-msg").textContent = e.message;
  }
});
// "That's fine, update normal": how the trusted radio looks now becomes normal.
$("fd-accept").addEventListener("click", async () => {
  const a = MM.alerts.get(fdId);
  if (!a || !a.bssid) return;
  try {
    await Conn.send("norm.accept", a.kind === "new_lan_device" ? { mac: a.bssid } : { bssid: a.bssid });
    await Conn.send("monitor.dismiss", { id: a.id });
    MM.alerts.delete(a.id);
    renderAlerts();
    closeFinding();
  } catch (e) {
    $("fd-msg").textContent = e.message;
  }
});
$("fd-dismiss").addEventListener("click", async () => {
  const id = fdId;
  try {
    await Conn.send("monitor.dismiss", { id });
    MM.alerts.delete(id);
    renderAlerts();
    closeFinding();
  } catch (e) {
    $("fd-msg").textContent = e.message;
  }
});

// --- Trusted networks ----------------------------------------------------------
function loadTrusted(d) {
  trustedSet.clear();
  for (const t of d.trusted) trustedSet.set(t.bssid, t.ssid);
  renderTrusted();
}
function renderTrusted() {
  const box = $("trusted");
  box.textContent = "";
  $("tr-count").textContent = trustedSet.size ? `(${trustedSet.size})` : "";
  if (!trustedSet.size) {
    box.append(el("div", "card muted", 'None yet. Devices tab → tap your network → "Trust this network".'));
    return;
  }
  for (const [bssid, ssid] of trustedSet) {
    const c = el("div", "card trow");
    const t = el("span", "t", nickOf(bssid) || ssid);
    t.append(el("small", "", `${ssid} · ${bssid}`));
    const rm = el("button", "btn small", "Remove");
    rm.dataset.untrust = bssid;
    c.append(t, rm);
    box.append(c);
  }
  if (insMac) setTrustRow($("ins-trust-row").hidden ? null : insMac);
}
$("trusted").addEventListener("click", async (ev) => {
  const b = ev.target.closest("[data-untrust]");
  if (!b) return;
  try { await Conn.send("trust.remove", { bssid: b.dataset.untrust }); } catch (e) { failed("Trusted networks", e); }
});
Conn.on("trust.changed", (d) => {
  if (d.trusted) trustedSet.set(d.bssid, d.ssid);
  else trustedSet.delete(d.bssid);
  renderTrusted();
});

// The network inspector's "Trust this network" button (networks only).
function setTrustRow(bssid) {
  $("ins-trust-row").hidden = !bssid;
  if (bssid) $("ins-trust").textContent = trustedSet.has(bssid) ? "Trusted ✓ (tap to remove)" : "Trust this network";
}
$("ins-trust").addEventListener("click", async () => {
  if (!insMac) return;
  const on = trustedSet.has(insMac);
  try {
    await Conn.send(on ? "trust.remove" : "trust.add", { bssid: insMac });
    $("ins-msg").textContent = on ? "No longer trusted." : "Trusted. Other radios using this name will now raise an alert.";
  } catch (e) {
    $("ins-msg").textContent = e.message;
  }
});

// ---------------------------------------------------------------------------
// Wiring
// ---------------------------------------------------------------------------
Conn.on("sniff.state", setMonitorRunning);
Conn.on("sniff.stats", renderStats);

$("btn-mon").addEventListener("click", async () => {
  try {
    if (monRunning) {
      await Conn.send("sniff.stop");
    } else {
      const v = $("mon-mode").value;
      radioSwitched(await Conn.send("sniff.start", v === "sweep" ? { mode: "sweep" } : { mode: "channel", channel: Number(v) }));
    }
  } catch (e) {
    failed("Packet monitor", e);
  }
});

Conn.on("wifi.scan.state", (d) => setScanning(d.running));
Conn.on("wifi.scan.result", () => { loadScan(); });

$("btn-scan").addEventListener("click", async () => {
  const active = $("scan-active").checked;
  try {
    await Conn.send("wifi.scan", { passive: !active });
  } catch (e) {
    failed("Can't scan", e);
  }
});

// ---------------------------------------------------------------------------
// Demo mode: the board swaps the real WiFi world for a made-up one. When it
// switches (from this phone or another), the page reloads, so no real names
// or addresses linger anywhere in this page's memory.
// ---------------------------------------------------------------------------
let demoOn = null;  // null = not known yet (first hello)
function noteDemo(on) {
  on = !!on;
  if (demoOn !== null && on !== demoOn) { location.reload(); return; }
  demoOn = on;
  $("demo-pill").hidden = !on;
  $("demo-on").checked = on;
  document.title = on ? "DeadPixel · DEMO" : "DeadPixel";
}
Conn.on("demo.state", (d) => { $("demo-scenes").checked = d.scenes; noteDemo(d.on); });
$("demo-on").addEventListener("change", async (ev) => {
  const on = ev.target.checked;
  ev.target.checked = !on;  // until the board confirms
  const what = on ? "Switch to demo mode? Made-up networks replace the real ones"
                  : "Leave demo mode? The real WiFi around you will show again";
  if (!confirm(`${what}. The device list, alerts and log are cleared on every phone.`)) return;
  try {
    await Conn.send("demo.set", { on });
  } catch (e) {
    $("demo-msg").textContent = `Could not switch: ${e.message}`;
  }
});
$("demo-scenes").addEventListener("change", async (ev) => {
  try {
    await Conn.send("demo.set", { scenes: ev.target.checked });
  } catch (e) {
    ev.target.checked = !ev.target.checked;
    $("demo-msg").textContent = `Could not switch: ${e.message}`;
  }
});

// ---------------------------------------------------------------------------
// Hotspot password. Every board ships with the same documented default.
// While the hotspot runs on it the board is LOCKED (locked in hello): it
// refuses every command but setting a password, and this page shows only
// the "set your own password" screen (#lock). The password itself only
// ever travels from this page to the board, never back.
// ---------------------------------------------------------------------------
const PASS = { isDefault: false, ssid: "" };
function showLock(on) {
  LOCKED = on;
  $("lock").hidden = !on;
  if (on) $("lock-ssid").textContent = PASS.ssid || "the DeadPixel WiFi";
}
// Same rules as the board's (config::checkApPassword); null = fine.
function passProblem(pass) {
  if (pass.length < 8 || pass.length > 63) return "The password needs 8 to 63 characters.";
  if (!/^[\x20-\x7e]+$/.test(pass)) return "Use only letters, digits, spaces and plain symbols (no emoji or accents).";
  if (pass === "deadpixel") return "That's the default. Pick a different one.";
  return null;
}
function renderPass(st) {
  if (st.default_pass !== undefined) PASS.isDefault = !!st.default_pass;
  if (st.ssid) PASS.ssid = st.ssid;
  $("pass-ssid").textContent = PASS.ssid || "—";
  const state = $("pass-state");
  state.textContent = PASS.isDefault ? "default password (change it)" : "your own password";
  state.className = `pass-state ${PASS.isDefault ? "def" : "own"}`;
  if (st.locked !== undefined) showLock(!!st.locked);
}
$("lock-show").addEventListener("click", (ev) => {
  const show = $("lock-in").type === "password";
  $("lock-in").type = $("lock-in2").type = show ? "text" : "password";
  ev.target.textContent = show ? "Hide" : "Show";
  ev.target.setAttribute("aria-pressed", String(show));
});
$("lock-form").addEventListener("submit", async (ev) => {
  ev.preventDefault();
  const pass = $("lock-in").value;
  const msg = $("lock-msg");
  const why = passProblem(pass);
  if (why) { msg.textContent = why; return; }
  if (pass !== $("lock-in2").value) { msg.textContent = "The two don't match. Type them again."; return; }
  try {
    await Conn.send("hotspot.setpass", { pass });
    $("lock-in").value = $("lock-in2").value = "";
    msg.textContent = `Saved. The board is restarting. Join ${PASS.ssid || "the DeadPixel WiFi"} with your new password, then this page reconnects.`;
  } catch (e) {
    msg.textContent = `Not saved: ${e.message}`;
  }
});
$("pass-show").addEventListener("click", (ev) => {
  const show = $("pass-in").type === "password";
  $("pass-in").type = show ? "text" : "password";
  ev.target.textContent = show ? "Hide" : "Show";
  ev.target.setAttribute("aria-pressed", String(show));
});
$("pass-form").addEventListener("submit", async (ev) => {
  ev.preventDefault();
  const pass = $("pass-in").value;
  const msg = $("pass-msg");
  const why = passProblem(pass);
  if (why) { msg.textContent = why; return; }
  if (!confirm(`Save this password and restart the board? Your phone will drop off the hotspot; join ${PASS.ssid || "it"} again with the new password.`)) return;
  try {
    await Conn.send("hotspot.setpass", { pass });
    $("pass-in").value = "";
    msg.textContent = `Saved. The board is restarting: join ${PASS.ssid || "the hotspot"} with your new password, then this page reconnects.`;
  } catch (e) {
    msg.textContent = `Not saved: ${e.message}`;
  }
});
// No "back to default" button: hotspot.resetpass is wired-only (REVIEW003
// N6), so a reset needs the board in hand (hold BOOT 5 s).

// ---------------------------------------------------------------------------
// Bluetooth (Stage 6): passive BLE scan. The board keeps the device table;
// this page fetches what changed (ble.list {since}) every 2 s while the tab
// is on screen, like the Devices tab.
// ---------------------------------------------------------------------------
const BLE = { devs: new Map(), now: 0, since: 0, evicted: -1, busy: false, running: false, follow: 10, insAddr: null };
const bleQ = $("ble-q"), bleSort = $("ble-sort"), bleFilter = $("ble-filter");
remember(bleSort, "dp.blesort");
remember(bleFilter, "dp.blefilter");
for (const x of [bleQ, bleSort, bleFilter]) x.addEventListener(x === bleQ ? "input" : "change", () => renderBle());

// Names for the 16-bit service UUIDs we're likely to meet.
const BLE_SERVICES = {
  "180d": "Heart rate", "180f": "Battery", "180a": "Device information", "1812": "Keyboard/mouse (HID)",
  "fe2c": "Google Fast Pair", "feaa": "Eddystone / Find Hub", "fd5a": "Samsung SmartThings Find",
  "feec": "Tile", "feed": "Tile", "fcb2": "Unwanted-tracker alerts (DULT)", "fe9f": "Google",
};
const DULT_NETS = { 1: "Apple Find My", 2: "Google Find Hub", 3: "Samsung", 4: "Amazon" };
const ADDR_TYPES = {
  public: "public (fixed, has a maker prefix)", random_static: "random static (fixed until reset)",
  resolvable: "private, changes every few minutes", non_resolvable: "private, changes and can't be linked",
  random: "random",
};
const TRACKER_STATE = { separated: "away from its owner", near_owner: "near its owner", unknown: "can't tell from its adverts" };
const isTrk = (d) => d.tracker !== undefined;
const bleAgo = (ms) => { const s = dev.now; dev.now = BLE.now; const r = ago(ms); dev.now = s; return r; };
function fmtWith(s) {
  if (s < 90) return `${s} s`;
  if (s < 5400) return `${Math.round(s / 60)} min`;
  return `${(s / 3600).toFixed(1)} h`;
}
const bleTitle = (d) => nickOf(d.addr) || d.name || d.label;

function setBleState(d) {
  BLE.running = !!d.running;
  if (d.follow_min) BLE.follow = d.follow_min;
  $("ble").classList.toggle("scanning", BLE.running);
  $("btn-ble").textContent = BLE.running ? "Stop" : "Start";
  $("ble-status").textContent = BLE.running
    ? d.demo ? "Listening to the made-up demo crowd. The Bluetooth radio is off."
             : "Listening for Bluetooth advertisements. Passive: nothing is sent."
    : "Listen-only. Never connects or pairs.";
}

function renderBle() {
  const list = $("ble-list");
  const q = bleQ.value.trim().toLowerCase();
  const all = [...BLE.devs.values()];
  const f = bleFilter.value, mode = bleSort.value;
  const items = all
    .filter((d) => f === "all" || (f === "trackers" && isTrk(d)) || (f === "named" && d.name) || (f === "recent" && BLE.now - d.last < 60000))
    .filter((d) => matches(q, nickOf(d.addr), d.name, d.label, d.addr, d.company_name, d.maker))
    .sort(
      mode === "recent" ? (a, b) => b.last - a.last :
      mode === "trackers" ? (a, b) => (b.tracker === "separated") - (a.tracker === "separated") || isTrk(b) - isTrk(a) || b.rssi - a.rssi :
      mode === "with" ? (a, b) => (b.with_s ?? -1) - (a.with_s ?? -1) || (b.last - b.first) - (a.last - a.first) :
      (a, b) => b.rssi - a.rssi);
  $("ble-n").textContent = all.length;
  $("ble-n-trk").textContent = all.filter(isTrk).length;
  $("ble-n-sep").textContent = all.filter((d) => d.tracker === "separated").length;
  $("ble-count").textContent = !all.length ? "" : items.length === all.length ? `(${all.length})` : `(${items.length} of ${all.length})`;
  list.textContent = "";
  if (!all.length) { list.append(el("div", "card muted", BLE.running ? "Listening… nothing heard yet." : "Nothing heard yet. Press Start above.")); return; }
  if (!items.length) { list.append(el("div", "card muted", "No devices match.")); return; }
  for (const d of items) list.append(bleCard(d));
}

function bleCard(d) {
  const card = el("div", "card ap tap");
  card.dataset.addr = d.addr;
  const nick = nickOf(d.addr);
  const sig = sigEl(d.rssi);
  delete sig.dataset.learn;
  card.append(el("span", nick ? "ssid nick" : "ssid", bleTitle(d)), sig);
  const meta = el("div", "meta");
  if (nick || d.name) meta.append(el("span", "vendor", d.label), dot());
  meta.append(el("span", "", d.addr), dot());
  meta.append(el("span", "", d.at === "public" ? (d.maker || "public address") : d.at === "random_static" ? "static address" : "private address"));
  meta.append(dot(), el("span", "ago", bleAgo(d.last)));
  card.append(meta);
  if (isTrk(d)) {
    const p = el("div", "probed");
    p.append(el("span", `chip trk${d.tracker === "separated" ? " sep" : ""}`,
      d.tracker === "separated" ? "tracker · away from owner" : "tracker"));
    if (d.with_s !== undefined) p.append(el("span", "chip", `with you ${fmtWith(d.with_s)}`));
    card.append(p);
  }
  return card;
}

async function pollBle(full = false) {
  if (BLE.busy || !Conn.ws || Conn.ws.readyState !== WebSocket.OPEN) return;
  BLE.busy = true;
  try {
    const since = full ? 0 : BLE.since;
    const d = await Conn.send("ble.list", { since });
    if (!full && d.evicted !== BLE.evicted && BLE.evicted !== -1) {
      BLE.busy = false;
      return pollBle(true);  // something was replaced or cleared: start over
    }
    // The board sends 16 devices per message; fetch the rest of the pages.
    const got = [...d.devices];
    for (let next = d.next, n = 0; next !== undefined && n < 8; n++) {
      const p = await Conn.send("ble.list", { since, from: next });
      got.push(...p.devices);
      next = p.next;
    }
    if (full) BLE.devs.clear();
    BLE.evicted = d.evicted;
    BLE.now = d.now;
    BLE.since = d.now;
    for (const x of got) BLE.devs.set(x.addr, x);
    renderBle();
    if (BLE.insAddr && !$("inspect-sheet").hidden) openBle(BLE.insAddr, true);
  } catch (e) {
    // ignore: the next poll tries again
  } finally {
    BLE.busy = false;
  }
}

setInterval(() => {
  if (document.visibilityState !== "visible" || !$("ble").classList.contains("tab-on")) return;
  if (BLE.running || BLE.evicted === -1) pollBle(BLE.evicted === -1);
}, 2000);
document.addEventListener("click", (ev) => {
  if (ev.target.closest('[data-tab-btn="ble"]')) pollBle(BLE.evicted === -1);
});

$("btn-ble").addEventListener("click", async () => {
  try {
    const d = await Conn.send(BLE.running ? "ble.stop" : "ble.start");
    setBleState(d);
    radioSwitched(d);
    pollBle();
  } catch (e) {
    $("ble-status").textContent = `Could not start: ${e.message}`;
  }
});
$("btn-ble-clear").addEventListener("click", async () => {
  try {
    await Conn.send("ble.clear");
    await pollBle(true);
  } catch (e) {
    failed("Can't clear", e);
  }
});
Conn.on("ble.state", setBleState);

// Inspector for one Bluetooth device: every field gets its (i), and
// trackers and beacons get the "explain this finding" card underneath.
function openBle(addr, refresh = false) {
  const d = BLE.devs.get(addr);
  if (!d) return;
  const b = $("ins-body");
  b.textContent = "";
  kvRow(b, "What it is", "ble_kind", d.kind === "unknown" || d.kind === "named" ? d.label : `${d.label} (likely)`);
  if (d.name) kvRow(b, "Name", "ble_name", d.name);
  kvRow(b, "Address", "ble_address", d.addr);
  kvRow(b, "Address type", "ble_addr_type", ADDR_TYPES[d.at] || d.at);
  if (d.at === "public") kvRow(b, "Maker (from address)", "vendor", d.maker || "unknown");
  if (d.company !== undefined) {
    const hex = `0x${d.company.toString(16).padStart(4, "0")}`;
    kvRow(b, "Company ID", "ble_company", d.company_name ? `${d.company_name} (${hex})` : hex);
    kvRow(b, "Manufacturer data", "ble_mfr_data", `${d.mfr.replace(/(..)/g, "$1 ").trim()}${d.mfr_len > d.mfr.length / 2 ? " …" : ""} (${d.mfr_len} bytes)`);
  }
  if (d.uuids) kvRow(b, "Services", "ble_services", d.uuids.map((u) => `${u}${BLE_SERVICES[u] ? ` ${BLE_SERVICES[u]}` : ""}`).join("\n"));
  if (isTrk(d)) {
    kvRow(b, "Tracker state", "tracker_separated", TRACKER_STATE[d.tracker] || d.tracker, d.tracker === "separated" ? "bad" : "");
    if (d.net !== undefined) kvRow(b, "Finding network", "ble_kind_dult", DULT_NETS[d.net] || `network ${d.net}`);
    kvRow(b, "With you for", "tracker_with_you", `${fmtWith(d.with_s)}${d.tracker === "separated" ? ` (alert at ${BLE.follow} min)` : ""}`);
  }
  kvRow(b, "Connectable", "ble_connectable", d.conn ? "yes" : "no (broadcast only)");
  if (d.tx !== undefined) kvRow(b, "Transmit power", "ble_tx_power", `${d.tx} dBm`);
  kvRow(b, "Signal", "rssi", `${sigText(d.rssi)} now, best ${d.best} dBm`);
  kvRow(b, "Adverts heard", "ble_adverts", String(d.n));
  kvRow(b, "First / last heard", "last_seen", `${bleAgo(d.first)} / ${bleAgo(d.last)}`);
  if (!refresh) {
    showInspector(bleTitle(d), d.addr);
    BLE.insAddr = addr;  // keeps it fresh while the list polls
    $("ins-actions").hidden = true;  // nicknames, Hunt and Trust are WiFi tools
  } else {
    $("ins-title").textContent = bleTitle(d);
  }
  // Explain this finding: what the device family is, and what to do.
  const e = learn[`ble_kind_${d.kind}`];
  const box = $("ins-explain");
  box.textContent = "";
  if (e && (isTrk(d) || e.how)) {
    box.append(el("h4", "", "Explain this finding"));
    if (e.what) box.append(el("p", "", e.what));
    if (e.why) box.append(el("h4", "", "Should I worry?"), el("p", "", e.why));
    const more = el("div");
    fillExplain(more, e);
    box.append(...more.childNodes);
  }
}
document.addEventListener("click", (ev) => {
  if (ev.target.closest("[data-learn]") || ev.target.closest("#learn-sheet")) return;
  const card = ev.target.closest("#ble-list .ap[data-addr]");
  if (card) openBle(card.dataset.addr);
});

// ---------------------------------------------------------------------------
// Network tab (Stage 7): join a WiFi network while the hotspot stays up, and
// list the devices on it from what they announce (listen-only).
// ---------------------------------------------------------------------------
const NET = { state: "off", hosts: new Map(), now: 0, since: 0, busy: false, saved: null };
const NET_STATE_TEXT = {
  off: "Not on a network. DeadPixel's own hotspot stays up either way.",
  joining: "Joining…",
  joined: "On the network. Listening to what devices on it announce.",
  failed: "Couldn't join.",
};
function renderNet(d) {
  if (!d) return;
  const was = NET.state;
  NET.state = d.state;
  NET.saved = d.saved;
  const pill = $("net-pill");
  pill.className = `net-pill ${d.state}`;
  pill.textContent = d.state;
  let text = NET_STATE_TEXT[d.state] || d.state;
  if (d.state === "joining") {
    text = d.retry_s ? `Trying '${d.ssid}' again in ${d.retry_s} s (${d.error || "link dropped"})…` : `Joining '${d.ssid}'…`;
  } else if (d.state === "failed") {
    text = `Couldn't join '${d.ssid}': ${d.error}`;
  } else if (d.state === "off" && d.saved) {
    text = `Not on a network. Saved: '${d.saved.ssid}'.`;
  }
  $("net-status").textContent = text;
  $("net").classList.toggle("scanning", d.state === "joining");
  $("net-badge").hidden = d.state !== "joined";

  const kv = $("net-kv");
  kv.textContent = "";
  kv.hidden = d.state !== "joined";
  if (d.state === "joined") {
    kvRow(kv, "Network", "ssid", d.ssid);
    kvRow(kv, "Router", "bssid", d.bssid);
    kvRow(kv, "Signal", "rssi", `${d.rssi} dBm`);
    kvRow(kv, "Channel", "net_channel", `${d.channel} (the hotspot moved here too)`);
    kvRow(kv, "Board's address", "net_ip", d.ip);
    kvRow(kv, "Gateway", "net_gateway", d.gateway);
    kvRow(kv, "Subnet mask", "net_ip", d.netmask);
    if (d.lan) kvRow(kv, "Heard", "lan_devices", `${d.lan.hosts} devices from ${d.lan.frames} announcements${d.lan.dropped ? ` (${d.lan.dropped} missed while busy)` : ""}`);
  }
  $("net-actions").hidden = !(d.state !== "off" || d.saved);
  $("net-leave").hidden = d.state === "off" || d.state === "failed";
  $("net-forget").hidden = !d.saved;
  $("net-auto").parentElement.hidden = !d.saved;
  if (d.saved) $("net-auto").checked = d.saved.auto;
  $("net-form").hidden = d.state === "joined" || d.state === "joining";
  if (d.saved && !$("net-ssid").value) $("net-ssid").value = d.saved.ssid;
  if (d.state !== was && (d.state === "joined" || was === "joined")) pollLan(true);
  // The check-up card follows the joined network (functions are hoisted).
  if (CHK && (!CHK.st || CHK.st.joined !== (d.state === "joined"))) loadChk();
}

// Networks from the last scan as tap-to-pick buttons (strongest first).
// A <datalist> was tried first: most phones never showed its suggestions.
function fillNetChoices() {
  const box = $("net-picks");
  if (!scanAps || !scanAps.length) return;
  box.textContent = "";
  const seen = new Set();
  const typed = $("net-ssid").value;
  for (const ap of [...scanAps].sort((a, b) => b.rssi - a.rssi)) {
    if (!ap.ssid || ap.hidden || seen.has(ap.ssid) || seen.size >= 12) continue;
    seen.add(ap.ssid);
    const b = el("button", "", ap.ssid);
    b.type = "button";
    b.dataset.ssid = ap.ssid;
    b.setAttribute("aria-pressed", String(ap.ssid === typed));
    b.append(el("small", "", ap.auth === "open" ? "open" : `${signalWord(ap.rssi)}`));
    box.append(b);
  }
}
function signalWord(rssi) {
  return rssi >= -55 ? "strong" : rssi >= -67 ? "good" : rssi >= -75 ? "fair" : "weak";
}
$("net-picks").addEventListener("click", (ev) => {
  const b = ev.target.closest("button[data-ssid]");
  if (!b) return;
  $("net-ssid").value = b.dataset.ssid;
  fillNetChoices();
  $("net-pass").focus();
});
$("net-ssid").addEventListener("input", () => fillNetChoices());

const LAN_HOW = { arp: "ARP", dhcp: "DHCP", mdns: "mDNS", ssdp: "SSDP", netbios: "NetBIOS", answered: "answered check-up" };
function lanTitle(h) { return nickOf(h.mac) || h.name || (h.gateway ? "Router" : h.vendor) || h.mac; }
function renderLan() {
  const list = $("lan-list");
  const all = [...NET.hosts.values()].sort((a, b) => (b.gateway === true) - (a.gateway === true) ||
    ipNum(a.ip) - ipNum(b.ip));
  $("lan-count").textContent = all.length ? `(${all.length})` : "";
  $("lan-mine-row").hidden = NET.state !== "joined" || !all.length;
  list.textContent = "";
  if (NET.state !== "joined" && !all.length) {
    list.append(el("div", "card muted", "Join a network to see the devices on it."));
    return;
  }
  if (!all.length) {
    list.append(el("div", "card muted", "Listening… devices appear as they announce themselves (often within a minute)."));
    return;
  }
  for (const h of all) {
    const card = el("div", "card ap");
    const nick = nickOf(h.mac);
    card.append(el("span", nick ? "ssid nick" : "ssid", lanTitle(h)), el("span", "sig", h.ip || ""));
    const meta = el("div", "meta");
    if (h.gateway) meta.append(learnable("vendor", "gateway", "net_gateway"), dot());
    if ((nick || h.name) && h.vendor) meta.append(learnable("vendor", h.vendor, "vendor"), dot());
    if (!h.vendor && h.rand) meta.append(learnable("vendor", "randomized MAC", "randomized"), dot());
    meta.append(learnable("", h.mac, "lan_mac"), dot(), el("span", "ago", lanAgo(h.last)));
    card.append(meta);
    const p = el("div", "probed");
    for (const w of h.how || []) { const c = el("span", "chip", LAN_HOW[w] || w); c.dataset.learn = `lan_how_${w}`; p.append(c); }
    if (h.info) p.append(el("span", "chip", h.info));
    if (h.dhcp_server && !h.gateway) p.append(el("span", "chip trk", "second DHCP server?"));
    if (h.also_ip) { const c = el("span", "chip trk", `also answers for ${h.also_ip}`); c.dataset.learn = "chk_two_ips"; p.append(c); }
    if (window.CHK && CHK.swept && !nick && !h.gateway) { const c = el("span", "chip", "not named yet"); c.dataset.learn = "chk_unknown"; p.append(c); }
    if (h.new) { const c = el("span", "chip trk", "NEW"); c.dataset.learn = "find_new_lan_device"; p.append(c); }
    card.append(p);
    card.dataset.lanMac = h.mac;
    list.append(card);
  }
}
// Tap a device on the joined network: details + nickname ("this one is
// mine"). Hunt is a WiFi-listening tool, which can't run while joined.
function openLan(mac) {
  const h = NET.hosts.get(mac);
  if (!h) return;
  const b = $("ins-body");
  b.textContent = "";
  if (h.ip) kvRow(b, "Address", "lan_ip", h.also_ip ? `${h.ip} (also answers for ${h.also_ip})` : h.ip);
  kvRow(b, "MAC", "lan_mac", h.mac);
  if (h.name) kvRow(b, "Name it gave", "lan_name", h.name);
  kvRow(b, "Maker", "vendor", h.vendor || (h.rand ? "randomized MAC" : "unknown"));
  if (h.info) kvRow(b, "Announced", "lan_info", h.info);
  showInspector(lanTitle(h), h.mac);
  $("ins-hunt").hidden = true;
  $("ins-trust-row").hidden = true;
  $("ins-explain").textContent = nickOf(h.mac) ? "" : "Not named yet. If it's yours, give it a nickname below: named devices count as known in the check-up.";
  $("ins-mine").hidden = !h.new;
  $("ins-mine").dataset.mac = h.mac;
}
$("ins-mine").addEventListener("click", async (ev) => {
  const mac = ev.currentTarget.dataset.mac;
  try {
    await Conn.send("norm.accept", { mac });
    const h = NET.hosts.get(mac);
    if (h) delete h.new;
    ev.currentTarget.hidden = true;
    $("ins-msg").textContent = "Marked as yours: no more NEW tag for it.";
    renderLan();
  } catch (e) {
    $("ins-msg").textContent = e.message;
  }
});
$("lan-mine").addEventListener("click", async () => {
  if (!confirm("Mark every device on this list as yours? Only do this if you recognise them. DeadPixel then tells you when a device it hasn't seen joins this network.")) return;
  try {
    const r = await Conn.send("norm.set", { lan: true });
    $("lan-mine-msg").textContent = `Saved: ${r.lan.devices} device${r.lan.devices === 1 ? "" : "s"}.`;
    pollLan(true);
  } catch (e) {
    $("lan-mine-msg").textContent = e.message;
  }
});
$("lan-list").addEventListener("click", (ev) => {
  if (ev.target.closest(".info, .chip[data-learn]")) return;
  const card = ev.target.closest(".ap[data-lan-mac]");
  if (card) openLan(card.dataset.lanMac);
});
const lanAgo = (ms) => { const s = dev.now; dev.now = NET.now; const r = ago(ms); dev.now = s; return r; };
function ipNum(ip) {
  if (!ip) return 2 ** 32;
  return ip.split(".").reduce((n, x) => n * 256 + Number(x), 0);
}

async function pollLan(full = false) {
  if (NET.busy || !Conn.ws || Conn.ws.readyState !== WebSocket.OPEN) return;
  NET.busy = true;
  try {
    const since = full ? 0 : NET.since;
    const d = await Conn.send("lan.list", { since });
    const got = [...d.hosts];
    for (let next = d.next, n = 0; next !== undefined && n < 4; n++) {
      const p = await Conn.send("lan.list", { since, from: next });
      got.push(...p.hosts);
      next = p.next;
    }
    if (full) NET.hosts.clear();
    NET.now = d.now;
    NET.since = d.now;
    for (const h of got) NET.hosts.set(h.mac, h);
    renderLan();
  } catch (e) {
    // the next poll tries again
  } finally {
    NET.busy = false;
  }
}
setInterval(async () => {
  if (document.visibilityState !== "visible" || !$("net").classList.contains("tab-on")) return;
  if (NET.state === "joined" || NET.state === "joining") {
    try { renderNet(await Conn.send("net.status")); } catch {}
  }
  if (NET.state === "joined") pollLan();
}, 4000);
document.addEventListener("click", (ev) => {
  if (ev.target.closest('[data-tab-btn="network"]')) { fillNetChoices(); pollLan(true); }
});
Conn.on("net.state", renderNet);
Conn.on("lan.new", () => { if ($("net").classList.contains("tab-on")) pollLan(); });

$("net-show").addEventListener("click", (ev) => {
  const p = $("net-pass");
  const show = p.type === "password";
  p.type = show ? "text" : "password";
  ev.currentTarget.textContent = show ? "Hide" : "Show";
  ev.currentTarget.setAttribute("aria-pressed", String(show));
});
$("net-scan").addEventListener("click", async () => {
  // Passive scan (listen only), errors shown right here on this tab.
  $("net-picks").textContent = "Scanning (about 5 seconds)…";
  try {
    await Conn.send("wifi.scan", { passive: true });
  } catch (e) {
    $("net-picks").textContent = `Can't scan: ${e.message}`;
  }
});
$("net-form").addEventListener("submit", async (ev) => {
  ev.preventDefault();
  const ssid = $("net-ssid").value.trim();
  const pass = $("net-pass").value;
  if (!ssid) { $("net-status").textContent = "Type or pick a network name first."; return; }
  const params = { ssid, save: $("net-save").checked, auto: $("net-save").checked };
  // An empty password box with this network saved = use the saved one.
  if (pass || !(NET.saved && NET.saved.ssid === ssid)) params.pass = pass;
  const ap = (scanAps || []).filter((a) => a.ssid === ssid).sort((a, b) => b.rssi - a.rssi)[0];
  if (ap) { params.bssid = ap.bssid; params.channel = ap.ch; }
  try {
    const d = await Conn.send("net.join", params);
    $("net-pass").value = "";
    renderNet(d);
    if (d.paused === "wifi") notice("WiFi listening stopped", "One radio mode at a time on this board. It can start again when you leave the network.");
    else if (d.paused === "bluetooth") notice("Bluetooth scan stopped", "One radio mode at a time on this board. It can start again when you leave the network.");
  } catch (e) {
    $("net-status").textContent = `Couldn't join: ${e.message}`;
  }
});
$("net-leave").addEventListener("click", async () => {
  try { renderNet(await Conn.send("net.leave")); } catch (e) { failed("Leave", e); }
});
$("net-forget").addEventListener("click", async () => {
  if (!confirm("Forget this network? The board erases its name and password.")) return;
  try { renderNet(await Conn.send("net.forget")); $("net-ssid").value = ""; } catch (e) { failed("Forget", e); }
});
$("net-auto").addEventListener("change", async (ev) => {
  try { renderNet(await Conn.send("net.auto", { on: ev.target.checked })); }
  catch (e) { ev.target.checked = !ev.target.checked; failed("Rejoin after restart", e); }
});

// ---------------------------------------------------------------------------
// Network Check-up (docs/network-checkup.md), first slice: the listen-only
// "over the air" report card on the Network tab, and the gate for the later
// active device check: a Settings switch (off by default) plus a permission
// saved per network.
// ---------------------------------------------------------------------------
// var, not const: renderNet() above may run before this line has.
var CHK = { st: null };
const CHK_SEV_TEXT = { ok: "ok", info: "info", low: "low", medium: "fix", high: "fix now" };
function renderChk(d) {
  if (!d) return;
  CHK.st = d;
  $("chk-on").checked = d.enabled;
  $("chk-saved").textContent = d.consents
    ? `${d.consents} of ${d.max_consents} networks have permission.`
    : "No networks have permission.";
  $("chk-forget").hidden = !d.consents;
  $("chk-air").disabled = !d.joined || d.demo;
  $("chk-msg").textContent = d.demo
    ? "Demo mode is on: the check-up only looks at a real network you joined."
    : d.joined ? `On '${d.ssid}'. Check how its router is set up.` : "Join your own network above, then check it.";
  if (!d.joined) $("chk-report").hidden = true;
  const gate = $("chk-gate");
  gate.hidden = !d.joined || d.demo;
  let msg;
  if (!d.enabled) msg = "Off. Switch on Network Check-up in Settings to give this network permission.";
  else if (!d.consent) msg = "Tick the box only if this is your network, or you have permission to test it.";
  else msg = "Permission saved for this network. You can find every device and check them for risky open ports.";
  $("chk-gate-msg").textContent = msg;
  $("chk-consent-box").hidden = !d.enabled;
  $("chk-consent").checked = d.consent;
  $("chk-sweep-box").hidden = !(d.enabled && d.consent && d.joined && !d.demo && d.lan_ready);
  setSweepRunning(!!d.running);
  // Results of a port check run before this page opened (they stay on the
  // board until it leaves the network).
  if (d.joined && d.consent && !CHK.portsLoaded) { CHK.portsLoaded = true; setTimeout(() => { loadPorts(); loadUpnp(); loadSummary(); }, 0); }
  if (!d.joined) CHK.portsLoaded = false;
}
// The device sweep (ACTIVE): button, progress line and the header badge.
function setSweepRunning(on) {
  $("active-pill").hidden = !on;
  $("chk-sweep").hidden = on;
  $("chk-ports").hidden = on;
  $("chk-stop").hidden = !on;
}
function renderSweep(p) {
  setSweepRunning(p.running);
  if (!p.running) return;
  const again = p.phase === "ask_again" ? " · asking the quiet ones again" : p.phase === "listen" ? " · waiting for late answers" : "";
  if (p.phase === "names") {
    $("chk-sweep-msg").textContent = `Asking everyone once for their names (mDNS + SSDP)… ${p.found} devices on the list`;
    return;
  }
  if (p.phase === "upnp") {
    $("chk-ports-msg").textContent = `Asking your router about port forwards (read-only)… ${p.forwards || 0} found`;
    return;
  }
  if (p.phase === "ports") {
    $("chk-ports-msg").textContent = `Checked ${p.checked} of ${p.ports_total} ports · ${p.open} open so far`;
    return;
  }
  $("chk-sweep-msg").textContent = `Asked ${p.sent} of ${p.total} addresses · ${p.found} devices on the list${again}${p.capped ? " · big network: only this board's part (/24)" : ""}`;
}
Conn.on("checkup.progress", renderSweep);
// Check-up hints from the device list: devices not named yet (this phone's
// count, after a sweep), and the board's spoof hints (receive-only).
var CHK_HINTS = null;
function renderHints() {
  const box = $("chk-hints");
  if (!box) return;
  box.textContent = "";
  const card = (title, key, sev, meta) => {
    const c = el("div", "card ap");
    const t = el("span", "ssid", title);
    t.append(infoBtn(key, title));
    c.append(t, el("span", `sevtag sev-${sev}`, CHK_SEV_TEXT[sev] || sev));
    if (meta) c.append(el("span", "meta", meta));
    box.append(c);
  };
  const h = CHK_HINTS || {};
  if (h.spoof) card("Router's address claimed by a second device", "chk_spoof", h.spoof.sev,
    `router ${h.spoof.router_mac} · other ${h.spoof.other_mac} · ${h.spoof.claims} claim${h.spoof.claims === 1 ? "" : "s"}`);
  if (h.two_ips) card(`${h.two_ips.count} device${h.two_ips.count === 1 ? "" : "s"} answer${h.two_ips.count === 1 ? "s" : ""} for two addresses`, "chk_two_ips", h.two_ips.sev, "Marked \"also answers for\" in the list below.");
  if (window.CHK && CHK.swept) {
    const unknown = [...NET.hosts.values()].filter((x) => !x.gateway && !nickOf(x.mac)).length;
    if (unknown) card(`${unknown} device${unknown === 1 ? "" : "s"} not named yet`, "chk_unknown", "info", "Tap each one in the list below and give the ones you recognise a nickname.");
  }
  box.hidden = !box.childElementCount;
}
async function loadHints() {
  try { CHK_HINTS = await Conn.send("checkup.summary"); } catch {}
  renderHints();
}
Conn.on("lan.spoof", () => loadHints());
Conn.on("checkup.done", async (d) => {
  setSweepRunning(false);
  if (d.sent) CHK.swept = true;
  await pollLan(true);
  await loadHints();
  const unnamed = [...NET.hosts.values()].filter((h) => !nickOf(h.mac)).length;
  let t = d.stopped ? `Stopped: ${d.stopped}. ` : "";
  t += `${d.found} devices on the list after ${d.took_s} s.`;
  if (!d.stopped && unnamed) t += ` ${unnamed} have no nickname yet: see below.`;
  $("chk-sweep-msg").textContent = t;
  if (d.ports_total !== undefined) {
    let m = d.stopped ? `Stopped after ${d.checked} of ${d.ports_total} ports. ` : `Checked ${d.ports_total} ports. `;
    m += d.open ? `${d.open} open: tap ⓘ on each for what it is and how to fix it.` : "No risky ports open.";
    if (d.open_full) m += " (List full: showing the first 64.)";
    $("chk-ports-msg").textContent = m;
    await loadPorts();
    await loadUpnp();
    await loadSummary();
  }
});
$("chk-sweep").addEventListener("click", async () => {
  try { const p = await Conn.send("checkup.start", { lan: true }); renderSweep(p); }
  catch (e) { failed("Find every device", e); }
});
// Port check results: one card per open port, worst first, named after the
// device in the list below when we know it.
const CHK_PORTS = [];
function chkDeviceName(ip) {
  for (const h of NET.hosts.values()) if (h.ip === ip) return lanTitle(h);
  return ip;
}
// Same letters as the firmware's chk::gradeOf(): the worst open port
// decides a device's grade.
const CHK_GRADE = { ok: "A", info: "A", low: "B", medium: "C", high: "D" };
const CHK_ORDER = { high: 0, medium: 1, low: 2, info: 3, ok: 4 };
// What an open door said about itself (banner / page), and what we make of it.
const CHK_FINDING = {
  chk_admin_http: "Login page without HTTPS",
  chk_camera: "Looks like a camera",
  chk_http_https: "Sends you on to HTTPS",
  chk_banner_ver: "Shows its version",
};
function renderPorts() {
  const box = $("chk-ports-list");
  box.textContent = "";
  // One card per device with something open, worst device first.
  const byIp = new Map();
  for (const x of CHK_PORTS) {
    if (!byIp.has(x.ip)) byIp.set(x.ip, []);
    byIp.get(x.ip).push(x);
  }
  const devs = [...byIp.entries()].map(([ip, ports]) => {
    ports.sort((a, b) => CHK_ORDER[a.sev] - CHK_ORDER[b.sev] || a.port - b.port);
    return { ip, ports, worst: ports[0].sev, gateway: ports.some((p) => p.gateway) };
  }).sort((a, b) => CHK_ORDER[a.worst] - CHK_ORDER[b.worst] || ipNum(a.ip) - ipNum(b.ip));
  for (const d of devs) {
    const c = el("div", "card chk-dev");
    const head = el("div", "row");
    head.style.justifyContent = "space-between";
    const name = el("span", "ssid", d.gateway ? "Router" : chkDeviceName(d.ip));
    const g = CHK_GRADE[d.worst] || "A";
    head.append(name, el("span", `dgrade g-${g}`, g));
    c.append(head, el("span", "meta", `${d.ip} · ${d.ports.length} open`));
    for (const x of d.ports) {
      const row = el("div", "chk-port");
      const title = x.service || `Port ${x.port}`;
      const t = el("span", "", title);
      if (x.key) t.append(infoBtn(x.key, title));
      row.append(t, el("span", `sevtag sev-${x.sev}`, CHK_SEV_TEXT[x.sev] || x.sev));
      row.append(el("span", "meta", `port ${x.port}`));
      c.append(row);
      if (x.finding || x.text) {
        const said = el("div", "chk-said");
        if (x.finding) {
          const ft = CHK_FINDING[x.finding] || x.finding;
          const f = el("span", "", ft);
          f.append(infoBtn(x.finding, ft));
          said.append(f);
        }
        if (x.text) said.append(el("span", "meta", `${x.text_kind === "title" ? "Page" : x.text_kind === "server" ? "Web server" : "Says"}: "${x.text}"`));
        c.append(said);
      }
    }
    box.append(c);
  }
}
// The overall result (worst device), from the board.
function renderPortsHead(s) {
  const head = $("chk-ports-head");
  if (!s || !s.grade) { head.hidden = true; return; }
  head.hidden = false;
  const g = $("chk-ports-grade");
  g.textContent = s.grade;
  g.className = `chk-grade g-${s.grade}`;
  const open = (s.devices || []).length;
  let t = `${s.checked} devices checked · ${open ? `${open} with something open` : "nothing risky open"}`;
  if (!s.complete) t += " · stopped early, so not every device was checked";
  $("chk-ports-sum").textContent = t;
}
// The router's UPnP result: one card for the router, one per forward.
const CHK_FWD = [];
let CHK_UPNP = null;
function renderUpnp() {
  const box = $("chk-upnp-list");
  box.textContent = "";
  const st = CHK_UPNP;
  $("chk-upnp-box").hidden = !st || st.state === "none";
  if (!st || st.state === "none") return;
  const title = { off: "UPnP looks off", on: "UPnP is on", locked: "UPnP is on (list hidden)", error: "Router check didn't finish" };
  const name = st.state === "listed" ? title.on : title[st.state] || st.state;
  const c = el("div", "card ap");
  const t = el("span", "ssid", name);
  if (st.key) t.append(infoBtn(st.key, name));
  c.append(t, el("span", `sevtag sev-${st.sev || "ok"}`, CHK_SEV_TEXT[st.sev] || "ok"));
  if (st.state === "listed") c.append(el("span", "meta", CHK_FWD.length ? `${CHK_FWD.length} port forward${CHK_FWD.length === 1 ? "" : "s"} open${st.full ? " (showing the first 32)" : ""}` : "No port forwards open right now"));
  box.append(c);
  const all = [...CHK_FWD].sort((a, b) => CHK_ORDER[a.sev] - CHK_ORDER[b.sev] || a.ext - b.ext);
  for (const f of all) {
    const card = el("div", "card ap");
    const what = f.service ? `${f.service}` : (f.desc || `Port ${f.int}`);
    const tt = el("span", "ssid", `Internet port ${f.ext} → ${what}`);
    tt.append(infoBtn(f.key || "chk_fwd", "Port forward"));
    card.append(tt, el("span", `sevtag sev-${f.sev}`, CHK_SEV_TEXT[f.sev] || f.sev));
    const who = f.ip ? chkDeviceName(f.ip) : "unknown device";
    let m = `to ${who}${f.ip && who !== f.ip ? ` (${f.ip})` : ""} port ${f.int} · ${f.proto}`;
    if (f.desc && f.service) m += ` · "${f.desc}"`;
    if (!f.enabled) m += " · switched off";
    if (f.limited) m += " · one outside address only";
    card.append(el("span", "meta", m));
    box.append(card);
  }
}
async function loadUpnp() {
  CHK_FWD.length = 0;
  try {
    let from = 0;
    let r;
    for (let i = 0; i < 4; i++) {
      r = await Conn.send("checkup.upnp", { from });
      CHK_FWD.push(...(r.forwards || []));
      if (r.next === undefined) break;
      from = r.next;
    }
    CHK_UPNP = r;
  } catch {}
  renderUpnp();
}
Conn.on("checkup.forward", (f) => {
  if (!CHK_FWD.some((x) => x.ext === f.ext && x.proto === f.proto)) CHK_FWD.push(f);
  CHK_UPNP = CHK_UPNP && CHK_UPNP.state !== "none" ? CHK_UPNP : { state: "listed", key: "chk_upnp_on", sev: "low" };
  renderUpnp();
});
async function loadSummary() {
  try { CHK_HINTS = await Conn.send("checkup.summary"); renderPortsHead(CHK_HINTS); } catch {}
  renderHints();
}
async function loadPorts() {
  CHK_PORTS.length = 0;
  try {
    let from = 0;
    for (let i = 0; i < 8; i++) {
      const r = await Conn.send("checkup.ports", { from });
      CHK_PORTS.push(...(r.ports || []));
      if (r.next === undefined) break;
      from = r.next;
    }
  } catch {}
  renderPorts();
}
Conn.on("checkup.port", (x) => {
  if (!CHK_PORTS.some((p) => p.ip === x.ip && p.port === x.port)) CHK_PORTS.push(x);
  renderPorts();
});
$("chk-ports").addEventListener("click", async () => {
  CHK_PORTS.length = 0;
  renderPorts();
  renderPortsHead(null);
  CHK_FWD.length = 0;
  CHK_UPNP = null;
  renderUpnp();
  $("chk-ports-msg").textContent = "Finding every device first…";
  try { const p = await Conn.send("checkup.start", { lan: true, ports: true, upnp: true }); renderSweep(p); }
  catch (e) { failed("Check open ports", e); }
});
$("chk-stop").addEventListener("click", async () => {
  try { await Conn.send("checkup.stop"); } catch (e) { failed("Stop", e); }
});
function renderChkReport(r) {
  $("chk-report").hidden = false;
  const g = $("chk-grade");
  g.textContent = r.grade;
  g.className = `chk-grade g-${r.grade}`;
  $("chk-ssid").textContent = r.ssid;
  const problems = r.rows.filter((x) => x.sev !== "ok" && x.sev !== "info").length;
  $("chk-sum").textContent = problems ? `${problems} thing${problems === 1 ? "" : "s"} to look at · tap ⓘ for how to fix` : "Nothing to fix over the air.";
  const box = $("chk-rows");
  box.textContent = "";
  // Worst first, so the thing to fix is on top.
  const order = { high: 0, medium: 1, low: 2, info: 3, ok: 4 };
  for (const x of [...r.rows].sort((a, b) => order[a.sev] - order[b.sev])) {
    const c = el("div", "card ap");
    const t = el("span", "ssid", x.title);
    t.append(infoBtn(x.key, x.title));
    c.append(t, el("span", `sevtag sev-${x.sev}`, CHK_SEV_TEXT[x.sev] || x.sev));
    c.append(el("span", "meta", x.value));
    box.append(c);
  }
}
async function loadChk() {
  try { renderChk(await Conn.send("checkup.status")); } catch {}
}
Conn.on("checkup.state", renderChk);
$("chk-air").addEventListener("click", async (ev) => {
  const b = ev.currentTarget;
  b.disabled = true;
  try { renderChkReport(await Conn.send("checkup.air")); }
  catch (e) { failed("Check-up", e); }
  finally { b.disabled = !(CHK.st && CHK.st.joined); }
});
$("chk-on").addEventListener("change", async (ev) => {
  const on = ev.target.checked;
  if (on && !confirm("Switch on Network Check-up?\n\nIt sends traffic to every device on a network. Only use it on your own network, or with written permission. Otherwise it can be illegal.\n\nEach network still needs its own tick before anything is sent.")) {
    ev.target.checked = false;
    return;
  }
  try { renderChk(await Conn.send("checkup.enable", { on })); }
  catch (e) { ev.target.checked = !on; failed("Network Check-up", e); }
});
$("chk-consent").addEventListener("change", async (ev) => {
  const ok = ev.target.checked;
  try { renderChk(await Conn.send("checkup.consent", { ok })); }
  catch (e) { ev.target.checked = !ok; failed("Permission", e); }
});
$("chk-forget").addEventListener("click", async () => {
  if (!confirm("Forget the permission for every network? Each one asks again next time.")) return;
  try { renderChk(await Conn.send("checkup.consent.clear")); } catch (e) { failed("Forget", e); }
});

Conn.on("telemetry", (d) => { if (d.demo !== undefined) noteDemo(d.demo); if (!LOCKED) renderTelemetry(d); });
Conn.on("log", (d) => logLine(d.t, d.lvl, d.tag, d.msg));

// ---------- Saved data + board clock (Stage 8) ----------
// The board has no clock battery: tell it the time on every connect, so its
// saved history and exports get real dates.
async function sendTime() {
  try {
    await Conn.send("time.set", { epoch: Math.floor(Date.now() / 1000), tz_min: -new Date().getTimezoneOffset() });
  } catch {}
}

function renderStorage(s) {
  if (!s) return;
  $("st-medium").textContent = s.medium === "sd" ? "SD card" : "Board flash";
  $("st-free").textContent = s.ready ? `${s.free_kb} KB of ${s.total_kb} KB` : "not available";
  const used = s.total_kb ? Math.min(100, Math.round((s.used_kb / s.total_kb) * 100)) : 0;
  $("st-bar").style.width = `${used}%`;
  $("st-clock").textContent = s.clock && s.clock.synced
    ? new Date(s.clock.epoch * 1000).toLocaleTimeString([], { hour: "2-digit", minute: "2-digit" })
    : "not set";
  if (!s.ready) $("st-msg").textContent = "No file system on the board, so nothing can be saved. Upload the file system image (pio run -t uploadfs).";
}

function renderHist(h) {
  if (!h) return;
  let t;
  if (!h.on) t = "off (no file system)";
  else if (h.demo) t = "paused in demo mode (made-up data isn't saved)";
  else {
    const mins = Math.max(1, Math.round(h.next_save_s / 60));
    t = `${h.sessions} session${h.sessions === 1 ? "" : "s"} · ${h.kb} of ${h.cap_kb} KB · this one: ${h.records} saved · next save in ${mins} min`;
    if (h.full) t += " · full, new things aren't saved";
  }
  $("st-hist").textContent = t;
}

async function loadStorage() {
  try { renderStorage(await Conn.send("storage.info")); } catch {}
  try { renderHist(await Conn.send("hist.status")); } catch {}
}

$("btn-hist-save").addEventListener("click", async () => {
  try { await Conn.send("hist.save"); note("history saved"); } catch (e) { note(`save failed: ${e.message}`); }
  loadStorage();
});

// Exports: the board streams the file; the phone saves it to Downloads.
const LAST_EXPORT_KEY = "dp_last_export";

function exportUrl(kind, show) {
  const f = $("exp-filter").value;
  const now = Math.floor(Date.now() / 1000);
  const q = new URLSearchParams();
  if (f === "30m") q.set("since", String(now - 30 * 60));
  if (f === "alerts") q.set("kinds", "alert");
  if (f === "new") {
    const last = Number(localStorage.getItem(LAST_EXPORT_KEY) || 0);
    if (last) q.set("new", String(last));
  }
  if (show) q.set("inline", "1");
  q.set("t", TOKEN);  // the board refuses exports without the page token
  const s = q.toString();
  return `/x/${kind === "csv" ? "wigle.csv" : "history.json"}${s ? `?${s}` : ""}`;
}

// iPhone home-screen app: there is no back button, and a download link
// replaces the whole app with the file (owner got stuck there, 2026-12-13).
// There the file opens in a pop-up browser sheet instead, whose Done button
// returns to the app; Share in that sheet saves it to Files.
const IOS = /iPad|iPhone|iPod/.test(navigator.userAgent) || (navigator.platform === "MacIntel" && navigator.maxTouchPoints > 1);
const STANDALONE = navigator.standalone === true || matchMedia("(display-mode: standalone)").matches;

async function startExport(kind) {
  // iPhone home-screen app: it can't download, and neither can the pop-up
  // sheet it opens links in, so there the file opens as text in the sheet
  // (Share -> Save to Files) with an in-app view as backup. Tried and
  // dropped on the owner's iPhone 2026-12-13: <a download> (trapped him in a
  // preview), a sheet filled in later (blank), x-safari-http:// ("invalid
  // address").
  //
  // 2026-12-15: the sheet itself trapped the owner on a JSON export (no
  // way back but closing the app), so the file now opens INSIDE the app
  // first (Close always works), and the sheet is a second, optional tap
  // ("Open to save") from there.
  const sheet = IOS && STANDALONE;
  const url = exportUrl(kind, sheet);
  if (sheet) {
    try { await Conn.send("hist.save"); } catch {}
    showExportHere(url);
  } else {
    $("exp-msg").textContent = "Saving the latest, then downloading…";
    try { await Conn.send("hist.save"); } catch {}  // demo mode / no FS: export what's there
    const a = document.createElement("a");
    a.href = url;
    a.download = "";
    document.body.appendChild(a);
    a.click();
    a.remove();
  }
  localStorage.setItem(LAST_EXPORT_KEY, String(Math.floor(Date.now() / 1000)));
  const where = sheet
    ? "Opened here. To keep it: Copy all, or Open to save → Share → Save to Files. For a real file, open 192.168.4.1 in Safari."
    : "Sent to your downloads.";
  $("exp-msg").textContent = kind === "csv"
    ? `${where} Locations are blank until DeadPixel has GPS.`
    : where;
  loadStorage();
}

// Mark the how-to steps for this device and open them on an iPhone
// home-screen app, where downloading works differently.
(() => {
  const dev = IOS ? (STANDALONE ? "ios-app" : "ios-safari")
    : /Android/i.test(navigator.userAgent) ? "android"
    : matchMedia("(pointer: fine)").matches ? "laptop" : "";
  const el = dev && document.querySelector(`#exp-howto [data-dev="${dev}"]`);
  if (el) el.classList.add("you");
  if (dev === "ios-app") $("exp-howto").open = true;
})();

let expviewUrl = "";
async function showExportHere(url) {
  expviewUrl = url;
  $("expview").hidden = false;
  $("expview-text").value = "";
  $("expview-msg").textContent = "Loading…";
  try {
    const r = await fetch(url, { cache: "no-store" });
    if (!r.ok) throw new Error(`board said ${r.status}`);
    const t = await r.text();
    $("expview-text").value = t;
    $("expview-msg").textContent = `${Math.round(t.length / 1024)} KB`;
  } catch (e) {
    $("expview-msg").textContent = `couldn't load: ${e.message}`;
  }
}

$("expview-close").addEventListener("click", () => { $("expview").hidden = true; $("expview-text").value = ""; });
// The Safari sheet, opened on this tap (iOS blocks it otherwise). Its X or
// Done returns to the app; Share → Save to Files keeps the text.
$("expview-open").hidden = !(IOS && STANDALONE);
$("expview-open").addEventListener("click", () => {
  if (expviewUrl) window.open(new URL(expviewUrl, location.href).href, "_blank");
});
$("expview-copy").addEventListener("click", () => {
  // execCommand works on plain http, where navigator.clipboard doesn't exist.
  const t = $("expview-text");
  t.focus();
  t.setSelectionRange(0, t.value.length);
  const ok = document.execCommand && document.execCommand("copy");
  $("expview-msg").textContent = ok ? "Copied: paste it into Notes or Files" : "Select the text and copy it";
});

// ---- Findings report (Stage 8 step 5) ------------------------------------
// Built here on the phone from the JSON export (same filter as the export
// row), so the board only streams the file it already makes. Printing it
// (or Save as PDF in the print dialog) gives a PDF.
const RP_ALERT = {
  deauth_flood: "Deauth flood", evil_twin: "Possible evil twin",
  rogue_ap: "Unknown radio using your network's name", hotspot_clone: "Copy of DeadPixel's hotspot",
  karma: "Karma-style fake access point", tracker: "Tracker travelling with you",
  security_down: "Your network's security got weaker", security_up: "Your network's security changed (stronger)",
  wps_on: "WPS switched on", radio_changed: "Your router changed a setting",
  new_lan_device: "New device on your network",
};
const RP_SEV = ["", "Info", "Warning", "High"];
const RP_BLE = ["Unknown", "Apple Find My", "Tracker (DULT)", "Google Find Hub", "Samsung SmartTag", "Tile",
  "iBeacon", "Eddystone beacon", "Apple device", "Windows device", "Fast Pair accessory", "Named device"];
const RP_FILTER = { all: "Everything", "30m": "Last 30 minutes", alerts: "Alerts only", new: "New since last export" };

function rpEsc(v) {
  return String(v == null ? "" : v).replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" }[c]));
}
function rpTime(epoch) {
  if (!epoch) return "—";
  return new Date(epoch * 1000).toLocaleString([], { month: "short", day: "numeric", hour: "2-digit", minute: "2-digit" });
}
function rpSec(r) {
  if (r.sec === 0) return "Open";
  const s = r.sec, out = [];
  if (s & 1) out.push("WEP");
  if (s & 2) out.push("WPA");
  if (s & 4) out.push("WPA2");
  if (s & 8) out.push("WPA3");
  if (s & 16) out.push("Enterprise");
  if (s & 32) out.push("OWE");
  return out.join(" / ") || "?";
}
// The same thing heard in several sessions is one row: earliest first seen,
// latest last seen, strongest signal, counts added up.
function rpMerge(records) {
  const m = new Map();
  for (const r of records) {
    const key = r.kind === "alert" ? `alert|${r.alert}|${r.mac}|${r.session}|${r.first_ms}` : `${r.kind}|${r.mac}`;
    const o = m.get(key);
    if (!o) { m.set(key, { ...r }); continue; }
    if (r.first && (!o.first || r.first < o.first)) o.first = r.first;
    if (r.last && (!o.last || r.last > o.last)) { o.last = r.last; if (r.ssid != null) o.ssid = r.ssid; if (r.name) o.name = r.name; }
    if (r.rssi > o.rssi) o.rssi = r.rssi;
    o.count = (o.count || 0) + (r.count || 0);
    if (r.wps) o.wps = true;
  }
  return [...m.values()];
}
function rpTable(head, rows) {
  if (!rows.length) return '<p class="rp-note">None.</p>';
  return `<table><thead><tr>${head.map((h) => `<th>${h}</th>`).join("")}</tr></thead><tbody>${
    rows.map((r) => `<tr>${r.map((c) => `<td>${c}</td>`).join("")}</tr>`).join("")}</tbody></table>`;
}

function renderReport(j) {
  const all = rpMerge(j.records || []);
  const aps = all.filter((r) => r.kind === "ap");
  const clients = all.filter((r) => r.kind === "client");
  const ble = all.filter((r) => r.kind === "ble");
  const alerts = all.filter((r) => r.kind === "alert").sort((a, b) => (b.sev - a.sev) || ((b.first || 0) - (a.first || 0)));
  const trackers = ble.filter((r) => r.tracker >= 1 || (r.type >= 1 && r.type <= 5));
  const weak = aps.filter((r) => r.sec === 0 || (r.sec & 1 && !(r.sec & 14)) || r.wps);
  const sessions = j.sessions || [];
  const starts = sessions.map((s) => s.start).filter(Boolean);
  const lasts = all.map((r) => r.last).filter(Boolean);
  const from = starts.length ? Math.min(...starts) : 0;
  const to = lasts.length ? Math.max(...lasts) : 0;
  const high = alerts.filter((a) => a.sev >= 3).length, warn = alerts.filter((a) => a.sev === 2).length;
  const name = (r) => (r.ssid ? rpEsc(r.ssid) : (r.hidden ? "<i>hidden</i>" : "—"));

  const tile = (n, label) => `<div class="rp-tile"><b>${n}</b><span>${label}</span></div>`;
  let h = `<h1>DEADPIXEL FINDINGS REPORT</h1>
<div class="rp-meta">Made ${rpEsc(new Date().toLocaleString())} · firmware ${rpEsc(j.version || "?")} · ${rpEsc(RP_FILTER[$("exp-filter").value] || "Everything")}<br>
Covers ${sessions.length} session${sessions.length === 1 ? "" : "s"}${from ? `, ${rpEsc(rpTime(from))} to ${rpEsc(rpTime(to))}` : ""}${j.skipped_sessions ? ` · ${j.skipped_sessions} session(s) left out (no clock, so no times to filter on)` : ""}</div>
<div class="rp-tiles">${tile(alerts.length, `alerts (${high} high, ${warn} warning)`)}${tile(weak.length, "weak networks")}${tile(trackers.length, "trackers")}${tile(aps.length, "WiFi networks")}${tile(clients.length, "WiFi devices")}${tile(ble.length, "Bluetooth devices")}</div>`;

  h += `<h2>ALERTS</h2>` + rpTable(["When", "What", "Network", "Radio", "Level"], alerts.map((a) => [
    rpEsc(rpTime(a.first)), rpEsc(RP_ALERT[a.alert] || a.alert), name(a), `<span class="mono">${rpEsc(a.mac)}</span>`,
    `<span class="sev${a.sev}">${RP_SEV[a.sev] || ""}</span>`]));

  h += `<h2>WEAK NETWORKS</h2><p class="rp-note">Open or WEP networks anyone nearby can read or join, and networks with WPS switched on.</p>` +
    rpTable(["Network", "Radio", "Security", "WPS", "Last seen"], weak.map((r) => [
      name(r), `<span class="mono">${rpEsc(r.mac)}</span>`, rpEsc(rpSec(r)), r.wps ? "on" : "", rpEsc(rpTime(r.last))]));

  h += `<h2>TRACKERS</h2><p class="rp-note">Item trackers and beacons heard. A separated tracker seen for a long time is worth a look.</p>` +
    rpTable(["Type", "Name", "Address", "State", "First seen", "Last seen"], trackers.map((r) => [
      rpEsc(RP_BLE[r.type] || "?"), rpEsc(r.name || "—"), `<span class="mono">${rpEsc(r.mac)}</span>`,
      ["", "unknown", "near its owner", "<b>separated</b>"][r.tracker] || "", rpEsc(rpTime(r.first)), rpEsc(rpTime(r.last))]));

  const topAps = aps.slice().sort((a, b) => b.rssi - a.rssi).slice(0, 40);
  h += `<h2>WIFI NETWORKS</h2><p class="rp-note">${aps.length > 40 ? `The 40 strongest of ${aps.length}.` : ""} Signal is the strongest heard.</p>` +
    rpTable(["Network", "Radio", "Security", "Ch", "Signal", "First seen", "Last seen"], topAps.map((r) => [
      name(r), `<span class="mono">${rpEsc(r.mac)}</span>`, rpEsc(rpSec(r)), r.ch || "", `${r.rssi} dBm`,
      rpEsc(rpTime(r.first)), rpEsc(rpTime(r.last))]));

  const topBle = ble.filter((r) => !trackers.includes(r)).sort((a, b) => b.rssi - a.rssi).slice(0, 30);
  h += `<h2>BLUETOOTH DEVICES</h2><p class="rp-note">${ble.length - trackers.length > 30 ? `The 30 strongest of ${ble.length - trackers.length}.` : ""} Many phones change their address often, so one phone can show up more than once.</p>` +
    rpTable(["Type", "Name", "Address", "Signal", "Last seen"], topBle.map((r) => [
      rpEsc(RP_BLE[r.type] || "?"), rpEsc(r.name || "—"), `<span class="mono">${rpEsc(r.mac)}</span>`, `${r.rssi} dBm`, rpEsc(rpTime(r.last))]));

  h += `<h2>SESSIONS</h2>` + rpTable(["Session", "Started", "Things saved"], sessions.map((s) => [
    s.id, rpEsc(s.start ? rpTime(s.start) : "no clock"), s.records]));
  h += `<p class="rp-note" style="margin-top:16px">Everything here was heard over the air. DeadPixel only listens, unless you switched on active scan or the Network Check-up.</p>`;
  $("report-doc").innerHTML = h;
}

async function openReport() {
  $("report").hidden = false;
  $("report-doc").innerHTML = "";
  $("report-msg").textContent = "Saving the latest, then building…";
  try { await Conn.send("hist.save"); } catch {}
  try {
    const r = await fetch(exportUrl("json", false), { cache: "no-store" });
    if (!r.ok) throw new Error(`board said ${r.status}`);
    renderReport(await r.json());
    $("report-msg").textContent = "";
  } catch (e) {
    $("report-msg").textContent = `couldn't build it: ${e.message}`;
  }
}
$("btn-report").addEventListener("click", openReport);
$("report-close").addEventListener("click", () => { $("report").hidden = true; $("report-doc").innerHTML = ""; });
// The iPhone home-screen app ignores window.print() (owner's check,
// 2026-12-14), the same limit as downloads. There the button says how to do
// it from Safari instead of doing nothing.
if (IOS && STANDALONE) $("report-print").textContent = "Save as PDF?";
$("report-print").addEventListener("click", () => {
  if (IOS && STANDALONE) {
    $("report-msg").textContent = "The home-screen app can't print. Open 192.168.4.1 in Safari → Settings → Saved data → Findings report → Print / Save as PDF.";
    return;
  }
  window.print();
});

$("btn-exp-json").addEventListener("click", () => startExport("json"));
$("btn-exp-csv").addEventListener("click", () => startExport("csv"));

$("btn-hist-clear").addEventListener("click", async () => {
  if (!confirm("Delete all saved history on the board? This can't be undone.")) return;
  try { const r = await Conn.send("hist.clear"); note(`history cleared (${r.deleted} sessions)`); } catch (e) { note(`clear failed: ${e.message}`); }
  loadStorage();
});

let helloRetries = 0;  // start-up attempts on this connection after a failure
Conn.onOpen = async () => {
  try {
    const hello = await Conn.send("hello");
    // Locked (default hotspot password): the board refuses everything but
    // setting a password, so draw only that screen.
    if (hello.board.locked) {
      renderBoard(hello.board);
      try { renderPass(await Conn.send("hotspot.status")); } catch {}
      renderPass(hello.board);
      note("locked: set your own hotspot password");
      return;
    }
    showLock(false);
    noteDemo(hello.board.demo);
    try { $("demo-scenes").checked = (await Conn.send("demo.status")).scenes; } catch {}
    $("log").textContent = "";
    for (const l of hello.log) logLine(l.t, l.lvl, l.tag, l.msg);
    renderBoard(hello.board);
    await sendTime();
    await loadStorage();
  for (const el of document.querySelectorAll(".one-radio")) el.hidden = !hello.board.one_radio;
    renderPass(hello.board);
    // Early, so the Network tab fills in right after a reload instead of
    // after every other tab's state has loaded.
    try { renderNet(await Conn.send("net.status")); } catch {}
    try { renderPass(await Conn.send("hotspot.status")); } catch {}
    await loadChk();
    note(`connected · ${hello.command_count} commands available`);
    await loadScan();
    setMonitorRunning(await Conn.send("sniff.status"));
    await loadNames();
    // Reconnected in the middle of a hunt? Pick the meter back up.
    const h = await Conn.send("hunt.status");
    if (h.active) showHunt(h);
    else if (!$("hunt").hidden) hideHunt();
    renderMM(await Conn.send("monitor.status"));
    loadAlerts(await Conn.send("monitor.alerts"));
    loadTrusted(await Conn.send("trust.list"));
    await loadWC(false);
    setBleState(await Conn.send("ble.status"));
    fillNetChoices();
    helloRetries = 0;
  } catch (e) {
    note(`hello failed: ${e.message}`);
    // The board refuses a reply it has no memory for right now ("reply too
    // large for free memory"). Try the whole start-up again shortly rather
    // than leave the page half loaded until the next reconnect.
    if (helloRetries++ < 5) {
      const ws = Conn.ws;
      setTimeout(() => { if (Conn.ws === ws && ws.readyState === WebSocket.OPEN) Conn.onOpen(); }, 3000);
    }
  }
};

$("btn-ping").addEventListener("click", async () => {
  const t0 = performance.now();
  try {
    await Conn.send("ping");
    const ms = Math.round(performance.now() - t0);
    $("ping-out").textContent = `pong in ${ms} ms`;
  } catch (e) {
    $("ping-out").textContent = `ping failed: ${e.message}`;
  }
});

$("led-row").addEventListener("click", async (ev) => {
  const btn = ev.target.closest("[data-led]");
  if (!btn) return;
  try {
    await Conn.send("led.set", { pattern: btn.dataset.led });
  } catch (e) {
    failed("Light", e);
  }
});

$("btn-restart").addEventListener("click", async () => {
  if (!confirm("Restart the DeadPixel board?")) return;
  try {
    await Conn.send("sys.restart");
    note("restarting… the page will reconnect by itself");
  } catch (e) {
    failed("Restart", e);
  }
});

$("btn-clear").addEventListener("click", () => { $("log").textContent = ""; });

Conn.connect();
setInterval(() => Conn.watchdog(), 2000);
// Coming back to the page (unlocking the phone, switching apps) or the
// phone's WiFi returning: reconnect immediately instead of waiting.
document.addEventListener("visibilitychange", () => {
  if (document.visibilityState === "visible") { Conn.watchdog(); Conn.retryNow(); }
});
window.addEventListener("online", () => Conn.retryNow());
window.addEventListener("pageshow", (e) => { if (e.persisted) Conn.retryNow(); });
