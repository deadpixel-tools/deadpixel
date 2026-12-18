// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 The DeadPixel contributors

#include "core/net/net_probe.h"

#include <esp_netif.h>
#include <esp_netif_net_stack.h>
#include <lwip/etharp.h>
#include <lwip/ip4_addr.h>
#include <lwip/netif.h>
#include <lwip/sockets.h>
#include <lwip/tcpip.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

namespace net_probe {
namespace {

struct netif* sta = nullptr;

// Runs in lwIP's own task (tcpip_thread): lwIP functions may only be
// called from there (no core locking in this build).
void sendWhoHas(void* ctx) {
  const uint32_t hostOrder = static_cast<uint32_t>(reinterpret_cast<uintptr_t>(ctx));
  struct netif* n = sta;
  // Still up and still has an address? (The board may have just left.)
  if (!n || !netif_is_up(n) || !netif_is_link_up(n) || ip4_addr_isany_val(*netif_ip4_addr(n))) return;
  ip4_addr_t target;
  ip4_addr_set_u32(&target, lwip_htonl(hostOrder));
  // Only ever on the interface's own subnet.
  if (!ip4_addr_netcmp(&target, netif_ip4_addr(n), netif_ip4_netmask(n))) return;
  etharp_request(n, &target);
}

}  // namespace

bool ready() {
  esp_netif_t* h = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
  sta = h ? static_cast<struct netif*>(esp_netif_get_netif_impl(h)) : nullptr;
  return sta != nullptr;
}

// Is ip (host order) on the joined network's own subnet, and not the
// board itself? Read through esp_netif (safe from loop()).
bool onOwnSubnet(uint32_t ip) {
  esp_netif_t* h = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
  esp_netif_ip_info_t info;
  if (!h || esp_netif_get_ip_info(h, &info) != ESP_OK || info.ip.addr == 0) return false;
  const uint32_t n = lwip_htonl(ip);
  return n != info.ip.addr && (n & info.netmask.addr) == (info.ip.addr & info.netmask.addr);
}

int tcpOpen(uint32_t ip, uint16_t port) {
  if (!onOwnSubnet(ip)) return -1;
  const int fd = lwip_socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (fd < 0) return -1;
  const int flags = lwip_fcntl(fd, F_GETFL, 0);
  lwip_fcntl(fd, F_SETFL, flags | O_NONBLOCK);
  // Close with a reset: no FIN handshake and no TIME_WAIT entry left behind
  // for each probe (lwIP has only a handful of connection slots).
  struct linger lg = {1, 0};
  lwip_setsockopt(fd, SOL_SOCKET, SO_LINGER, &lg, sizeof(lg));
  struct sockaddr_in a = {};
  a.sin_family = AF_INET;
  a.sin_port = lwip_htons(port);
  a.sin_addr.s_addr = lwip_htonl(ip);
  // Non-blocking: this returns at once (normally with EINPROGRESS). Either
  // way the handle is kept, and tcpPoll() says how it ended.
  lwip_connect(fd, reinterpret_cast<struct sockaddr*>(&a), sizeof(a));
  return fd;
}

int tcpPoll(int fd) {
  if (fd < 0) return 2;
  fd_set w;
  FD_ZERO(&w);
  FD_SET(fd, &w);
  struct timeval tv = {0, 0};
  const int r = lwip_select(fd + 1, nullptr, &w, nullptr, &tv);
  if (r == 0) return 0;  // still connecting
  if (r < 0) return 2;
  int err = 0;
  socklen_t len = sizeof(err);
  if (lwip_getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &len) != 0) return 2;
  return err == 0 ? 1 : 2;
}

void tcpClose(int fd) {
  if (fd >= 0) lwip_close(fd);
}

// The joined network's router (host order), 0 if unknown.
uint32_t router() {
  esp_netif_t* h = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
  esp_netif_ip_info_t info;
  if (!h || esp_netif_get_ip_info(h, &info) != ESP_OK) return 0;
  return lwip_ntohl(info.gw.addr);
}

int ssdpAsk(uint32_t routerIp, bool group) {
  // Only ever the router of the network we're on, and only from our subnet.
  if (routerIp == 0 || routerIp != router() || !onOwnSubnet(routerIp)) return -1;
  const int fd = lwip_socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (fd < 0) return -1;
  const int flags = lwip_fcntl(fd, F_GETFL, 0);
  lwip_fcntl(fd, F_SETFL, flags | O_NONBLOCK);
  // The standard "is there an Internet Gateway Device?" question. First
  // straight to the router; if it doesn't answer, to the usual SSDP group
  // (every UPnP device hears that; only the router's answer is used).
  struct sockaddr_in a = {};
  a.sin_family = AF_INET;
  a.sin_port = lwip_htons(1900);
  a.sin_addr.s_addr = group ? lwip_htonl(0xEFFFFFFAUL) : lwip_htonl(routerIp);  // 239.255.255.250
  char host[24];
  if (group) snprintf(host, sizeof(host), "239.255.255.250");
  else snprintf(host, sizeof(host), "%u.%u.%u.%u", static_cast<unsigned>(routerIp >> 24), static_cast<unsigned>((routerIp >> 16) & 0xff),
                static_cast<unsigned>((routerIp >> 8) & 0xff), static_cast<unsigned>(routerIp & 0xff));
  char msg[200];
  const int n = snprintf(msg, sizeof(msg),
                         "M-SEARCH * HTTP/1.1\r\nHOST: %s:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 1\r\n"
                         "ST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\n\r\n",
                         host);
  if (n <= 0 || n >= static_cast<int>(sizeof(msg)) ||
      lwip_sendto(fd, msg, static_cast<size_t>(n), 0, reinterpret_cast<struct sockaddr*>(&a), sizeof(a)) != n) {
    lwip_close(fd);
    return -1;
  }
  return fd;
}

int ssdpRead(int fd, char* buf, size_t len, uint32_t& from) {
  if (fd < 0 || len == 0) return -1;
  struct sockaddr_in a = {};
  socklen_t al = sizeof(a);
  const int n = lwip_recvfrom(fd, buf, len - 1, 0, reinterpret_cast<struct sockaddr*>(&a), &al);
  if (n < 0) return errno == EWOULDBLOCK || errno == EAGAIN ? 0 : -1;
  buf[n] = '\0';
  from = lwip_ntohl(a.sin_addr.s_addr);
  return n;
}

void udpClose(int fd) {
  if (fd >= 0) lwip_close(fd);
}

bool httpAsk(int fd, uint32_t routerIp, uint16_t port, const char* path, const char* serviceType, int index) {
  // Read-only questions to the router only: GET of its description, or the
  // one SOAP action that READS a port forward. Nothing that changes it.
  if (fd < 0 || routerIp == 0 || routerIp != router() || !path || path[0] != '/') return false;
  for (const char* c = path; *c; ++c) {
    if (*c <= ' ' || *c == 0x7f) return false;
  }
  char host[24];
  snprintf(host, sizeof(host), "%u.%u.%u.%u:%u", static_cast<unsigned>(routerIp >> 24),
           static_cast<unsigned>((routerIp >> 16) & 0xff), static_cast<unsigned>((routerIp >> 8) & 0xff),
           static_cast<unsigned>(routerIp & 0xff), static_cast<unsigned>(port));
  char req[720];
  int n;
  if (!serviceType) {
    n = snprintf(req, sizeof(req), "GET %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\n\r\n", path, host);
  } else {
    if (strchr(serviceType, '"') || strchr(serviceType, '<') || strchr(serviceType, '\r') || strchr(serviceType, '\n') ||
        index < 0) {
      return false;
    }
    char body[400];
    const int bn = snprintf(body, sizeof(body),
                            "<?xml version=\"1.0\"?><s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
                            "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body>"
                            "<u:GetGenericPortMappingEntry xmlns:u=\"%s\"><NewPortMappingIndex>%d</NewPortMappingIndex>"
                            "</u:GetGenericPortMappingEntry></s:Body></s:Envelope>",
                            serviceType, index);
    if (bn <= 0 || bn >= static_cast<int>(sizeof(body))) return false;
    n = snprintf(req, sizeof(req),
                 "POST %s HTTP/1.1\r\nHost: %s\r\nConnection: close\r\nContent-Type: text/xml; charset=\"utf-8\"\r\n"
                 "SOAPAction: \"%s#GetGenericPortMappingEntry\"\r\nContent-Length: %d\r\n\r\n%s",
                 path, host, serviceType, bn, body);
  }
  if (n <= 0 || n >= static_cast<int>(sizeof(req))) return false;
  return lwip_send(fd, req, static_cast<size_t>(n), 0) == n;
}

int tcpRead(int fd, char* buf, size_t len) {
  if (fd < 0 || len == 0) return -1;
  const int n = lwip_recv(fd, buf, len, 0);
  if (n > 0) return n;
  if (n == 0) return -2;  // the router closed: answer complete
  return errno == EWOULDBLOCK || errno == EAGAIN ? 0 : -1;
}

// --- One-shot name questions (after the device sweep) -------------------------
namespace {

// Appends a DNS name ("_http._tcp.local") as length-prefixed labels.
size_t putName(uint8_t* b, size_t at, size_t cap, const char* dotted) {
  const char* p = dotted;
  while (*p) {
    const char* dot = strchr(p, '.');
    const size_t n = dot ? static_cast<size_t>(dot - p) : strlen(p);
    if (n == 0 || n > 63 || at + 1 + n + 1 > cap) return 0;
    b[at++] = static_cast<uint8_t>(n);
    memcpy(b + at, p, n);
    at += n;
    p += n;
    if (*p == '.') ++p;
  }
  if (at + 1 > cap) return 0;
  b[at++] = 0;
  return at;
}

// The fixed list of service types the mDNS question asks about: the
// "which services are here?" list itself, plus the usual home ones (so a
// device that ignores the list question still answers with its name).
const char* const kServices[] = {
    "_services._dns-sd._udp.local", "_http._tcp.local",      "_googlecast._tcp.local", "_airplay._tcp.local",
    "_raop._tcp.local",             "_ipp._tcp.local",       "_printer._tcp.local",    "_hap._tcp.local",
    "_spotify-connect._tcp.local",  "_rtsp._tcp.local",      "_smb._tcp.local",        "_device-info._tcp.local",
};

}  // namespace

int namesAsk(bool mdns) {
  // Only to the two fixed "everyone on this network" groups, only from the
  // joined network's own address, and never past the local network (TTL 1).
  esp_netif_t* h = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
  esp_netif_ip_info_t info;
  if (!h || esp_netif_get_ip_info(h, &info) != ESP_OK || info.ip.addr == 0) return -1;
  const int fd = lwip_socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (fd < 0) return -1;
  const int flags = lwip_fcntl(fd, F_GETFL, 0);
  lwip_fcntl(fd, F_SETFL, flags | O_NONBLOCK);
  struct in_addr ifAddr;
  ifAddr.s_addr = info.ip.addr;
  lwip_setsockopt(fd, IPPROTO_IP, IP_MULTICAST_IF, &ifAddr, sizeof(ifAddr));
  const uint8_t ttl = 1;
  lwip_setsockopt(fd, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl));
  struct sockaddr_in a = {};
  a.sin_family = AF_INET;
  uint8_t msg[400];
  size_t n = 0;
  if (mdns) {
    // A plain mDNS question (sent from an ordinary port, so devices answer
    // straight back to the board; RFC 6762 "legacy unicast").
    a.sin_port = lwip_htons(5353);
    a.sin_addr.s_addr = lwip_htonl(0xE00000FBUL);  // 224.0.0.251
    const size_t count = sizeof(kServices) / sizeof(kServices[0]);
    const uint8_t head[12] = {0, 0, 0, 0, 0, static_cast<uint8_t>(count), 0, 0, 0, 0, 0, 0};
    memcpy(msg, head, sizeof(head));
    n = sizeof(head);
    for (size_t i = 0; i < count && n; ++i) {
      n = putName(msg, n, sizeof(msg) - 4, kServices[i]);
      if (!n) break;
      const uint8_t q[4] = {0, 12, 0, 1};  // PTR, class IN
      memcpy(msg + n, q, 4);
      n += 4;
    }
  } else {
    // The standard SSDP "every UPnP device, say who you are" question.
    a.sin_port = lwip_htons(1900);
    a.sin_addr.s_addr = lwip_htonl(0xEFFFFFFAUL);  // 239.255.255.250
    static const char kAsk[] =
        "M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\nMAN: \"ssdp:discover\"\r\nMX: 2\r\n"
        "ST: upnp:rootdevice\r\n\r\n";
    n = sizeof(kAsk) - 1;
    memcpy(msg, kAsk, n);
  }
  if (n == 0 || lwip_sendto(fd, msg, n, 0, reinterpret_cast<struct sockaddr*>(&a), sizeof(a)) != static_cast<int>(n)) {
    lwip_close(fd);
    return -1;
  }
  return fd;
}

bool pageAsk(int fd, uint32_t ip, uint16_t port) {
  // One fixed question for a device's start page on our own subnet: no
  // path of our choosing, no login, no form, no cookie.
  if (fd < 0 || !onOwnSubnet(ip) || (port != 80 && port != 8080)) return false;
  char req[160];
  const int n = snprintf(req, sizeof(req),
                         "GET / HTTP/1.0\r\nHost: %u.%u.%u.%u\r\nUser-Agent: DeadPixel-Checkup\r\n"
                         "Accept: text/html\r\nConnection: close\r\n\r\n",
                         static_cast<unsigned>(ip >> 24), static_cast<unsigned>((ip >> 16) & 0xff),
                         static_cast<unsigned>((ip >> 8) & 0xff), static_cast<unsigned>(ip & 0xff));
  if (n <= 0 || n >= static_cast<int>(sizeof(req))) return false;
  return lwip_send(fd, req, static_cast<size_t>(n), 0) == n;
}

bool arpWhoHas(uint32_t ip) {
  if (!sta) return false;
  return tcpip_try_callback(sendWhoHas, reinterpret_cast<void*>(static_cast<uintptr_t>(ip))) == ERR_OK;
}

}  // namespace net_probe
