// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/net/checkup_rules.h"

#include <string.h>

namespace chk {
namespace {

struct Title {
  const char* key;
  const char* text;
};

// Short titles for the report rows. The full explanations (what, why, how
// to fix) are the learn.json entries with the same keys.
constexpr Title kTitles[] = {
    {"chk_enc_ok", "Encryption is up to date"},
    {"chk_enc_unknown", "Encryption type not recognised"},
    {"chk_open", "Open network: no password"},
    {"chk_owe", "Enhanced Open: encrypted, no password"},
    {"chk_wep", "WEP encryption: broken"},
    {"chk_wpa1", "Old WPA encryption"},
    {"chk_mixed", "WPA/WPA2 mixed mode"},
    {"chk_tkip", "Old TKIP cipher still on"},
    {"chk_wps_off", "WPS is off"},
    {"chk_wps", "WPS is on"},
    {"chk_signal_ok", "Signal is fine here"},
    {"chk_weak", "Weak signal here"},
    {"chk_channel_ok", "Channel isn't crowded"},
    {"chk_crowded", "Crowded channel"},
    {"chk_noscan", "Channel not checked yet"},
    {"chk_lookalike_none", "No look-alikes spotted"},
    {"chk_lookalike", "Look-alike of this network spotted"},
};

Row row(Check c, Sev s, const char* key) { return Row{c, s, key}; }

Row encryption(const AirInput& in) {
  switch (in.sec) {
    case Sec::Open: return row(Check::Encryption, kHigh, "chk_open");
    case Sec::Wep: return row(Check::Encryption, kHigh, "chk_wep");
    case Sec::Wpa: return row(Check::Encryption, kMedium, "chk_wpa1");
    case Sec::WpaWpa2: return row(Check::Encryption, kLow, "chk_mixed");
    case Sec::Owe: return row(Check::Encryption, kInfo, "chk_owe");
    case Sec::Unknown: return row(Check::Encryption, kInfo, "chk_enc_unknown");
    case Sec::Wpa2:
    case Sec::Wpa2Wpa3:
    case Sec::Wpa3:
    case Sec::Enterprise:
      // Modern, but a router can still allow TKIP next to AES.
      if (in.tkip) return row(Check::Encryption, kMedium, "chk_tkip");
      return row(Check::Encryption, kOk, "chk_enc_ok");
  }
  return row(Check::Encryption, kInfo, "chk_enc_unknown");
}

}  // namespace

// Riskiest first, so a stopped check has looked at the important ones.
const Port kPorts[kPortCount] = {
    {23, "Telnet", "chk_svc_telnet", kHigh},
    {21, "FTP", "chk_svc_ftp", kMedium},
    {3389, "Remote Desktop", "chk_svc_rdp", kMedium},
    {5900, "VNC", "chk_svc_vnc", kMedium},
    {554, "RTSP video", "chk_svc_rtsp", kMedium},
    {1883, "MQTT", "chk_svc_mqtt", kMedium},
    {5000, "UPnP / AirPlay", "chk_svc_upnp", kLow},
    {80, "Web page (HTTP)", "chk_svc_http", kLow},
    {8080, "Web page (HTTP)", "chk_svc_http", kLow},
    {53, "DNS", "chk_svc_dns", kLow},
    {445, "File sharing (SMB)", "chk_svc_smb", kInfo},
    {139, "File sharing (NetBIOS)", "chk_svc_smb", kInfo},
    {22, "SSH", "chk_svc_ssh", kInfo},
    {443, "Web page (HTTPS)", "chk_svc_https", kInfo},
    {8443, "Web page (HTTPS)", "chk_svc_https", kInfo},
    {9100, "Printer", "chk_svc_printer", kInfo},
    {631, "Printer (IPP)", "chk_svc_printer", kInfo},
};

const Port* portInfo(uint16_t port) {
  for (const Port& p : kPorts) {
    if (p.port == port) return &p;
  }
  return nullptr;
}

Sev portSev(uint16_t port, bool isGateway) {
  const Port* p = portInfo(port);
  if (!p) return kInfo;
  // Every router answers DNS for its network; anything else doing so is
  // unexpected.
  if (port == 53 && isGateway) return kInfo;
  return p->sev;
}

bool sweepRange(uint32_t ownIp, uint32_t mask, SweepRange& out) {
  out = SweepRange{};
  if (ownIp == 0 || ownIp == 0xFFFFFFFFu) return false;
  // A real mask is ones then zeros; anything else is treated as a /24.
  const uint32_t inv = ~mask;
  const bool contiguous = (inv & (inv + 1)) == 0;
  uint32_t m = contiguous ? mask : 0xFFFFFF00u;
  if ((m & 0xFFFFFF00u) != 0xFFFFFF00u) {  // bigger than a /24
    m = 0xFFFFFF00u;
    out.capped = true;
  }
  const uint32_t net = ownIp & m;
  const uint32_t bcast = net | ~m;
  if (bcast - net < 2) return false;  // /31, /32: no other hosts
  out.first = net + 1;
  out.last = bcast - 1;
  return true;
}

bool overlaps(uint8_t a, uint8_t b) {
  const int d = static_cast<int>(a) - static_cast<int>(b);
  return d > -5 && d < 5;
}

size_t airCheck(const AirInput& in, Row* out, size_t max) {
  Row all[kMaxRows];
  size_t n = 0;
  all[n++] = encryption(in);
  // WPS matters only where there is a password to give away.
  const bool hasPassword = in.sec != Sec::Open && in.sec != Sec::Owe;
  all[n++] = (in.wps && hasPassword) ? row(Check::Wps, kMedium, "chk_wps") : row(Check::Wps, kOk, "chk_wps_off");
  all[n++] = in.rssi < kWeakRssi ? row(Check::Signal, kLow, "chk_weak") : row(Check::Signal, kOk, "chk_signal_ok");
  if (in.neighbours < 0) all[n++] = row(Check::Channel, kInfo, "chk_noscan");
  else if (in.neighbours >= kCrowded) all[n++] = row(Check::Channel, kLow, "chk_crowded");
  else all[n++] = row(Check::Channel, kOk, "chk_channel_ok");
  all[n++] = in.lookalikes ? row(Check::Lookalike, kHigh, "chk_lookalike") : row(Check::Lookalike, kOk, "chk_lookalike_none");
  const size_t k = n < max ? n : max;
  for (size_t i = 0; i < k; ++i) out[i] = all[i];
  return k;
}

Sev worst(const Row* rows, size_t n) {
  Sev w = kOk;
  for (size_t i = 0; i < n; ++i) {
    if (rows[i].sev > w) w = rows[i].sev;
  }
  return w;
}

char grade(const Row* rows, size_t n) {
  for (size_t i = 0; i < n; ++i) {
    if (strcmp(rows[i].key, "chk_open") == 0 || strcmp(rows[i].key, "chk_wep") == 0) return 'F';
  }
  return gradeOf(worst(rows, n));
}

char gradeOf(Sev worstSev) {
  switch (worstSev) {
    case kOk:
    case kInfo: return 'A';
    case kLow: return 'B';
    case kMedium: return 'C';
    case kHigh: return 'D';
  }
  return 'D';
}

Sev forwardSev(uint16_t intPort, bool enabled) {
  if (!enabled) return kInfo;
  const Port* p = portInfo(intPort);
  if (!p) return kLow;
  if (p->sev >= kMedium || intPort == 445 || intPort == 139) return kHigh;
  return kMedium;
}

const char* sevName(Sev s) {
  switch (s) {
    case kOk: return "ok";
    case kInfo: return "info";
    case kLow: return "low";
    case kMedium: return "medium";
    case kHigh: return "high";
  }
  return "info";
}

const char* checkName(Check c) {
  switch (c) {
    case Check::Encryption: return "encryption";
    case Check::Wps: return "wps";
    case Check::Signal: return "signal";
    case Check::Channel: return "channel";
    case Check::Lookalike: return "lookalike";
  }
  return "other";
}

const char* title(const char* key) {
  if (!key) return "";
  for (const Title& t : kTitles) {
    if (strcmp(t.key, key) == 0) return t.text;
  }
  return key;
}

const char* secName(Sec s) {
  switch (s) {
    case Sec::Unknown: return "unknown";
    case Sec::Open: return "Open";
    case Sec::Wep: return "WEP";
    case Sec::Wpa: return "WPA";
    case Sec::WpaWpa2: return "WPA/WPA2";
    case Sec::Wpa2: return "WPA2";
    case Sec::Wpa2Wpa3: return "WPA2/WPA3";
    case Sec::Wpa3: return "WPA3";
    case Sec::Enterprise: return "Enterprise";
    case Sec::Owe: return "Enhanced Open";
  }
  return "unknown";
}

}  // namespace chk
