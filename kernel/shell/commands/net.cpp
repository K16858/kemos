#include <cstring>

#include "drivers/e1000.hpp"
#include "drivers/rtl8168.hpp"
#include "fs/vfs.hpp"
#include "interrupt/timer.hpp"
#include "net/arp.hpp"
#include "net/bytes.hpp"
#include "net/dhcp.hpp"
#include "net/dns.hpp"
#include "net/http.hpp"
#include "net/icmp.hpp"
#include "net/ip.hpp"
#include "net/netif.hpp"
#include "net/tcp.hpp"
#include "net/tls.hpp"
#include "shell/command.hpp"
#include "shell/printk.hpp"

namespace {

constexpr uint32_t kArpTimeoutMs = 2000;
constexpr uint32_t kArpPollMs = 10;
constexpr uint32_t kPingMaxCount = 16;
constexpr uint32_t kPingTimeoutMs = 1000;
constexpr uint32_t kPingIntervalMs = 1000;
constexpr uint32_t kTcpConnectTimeoutMs = 5000;
constexpr uint32_t kTcpRecvTimeoutMs = 3000;
constexpr size_t kHttpPreviewBytes = 512;
constexpr uint32_t kNettestDhcpWaitMs = 10000;
constexpr uint32_t kNettestPollMs = 100;
constexpr const char* kNettestHost = "example.com";

void FormatMac(const uint8_t mac[6], char out[18]) {
  static const char kHex[] = "0123456789abcdef";
  for (int i = 0; i < 6; ++i) {
    out[3 * i] = kHex[mac[i] >> 4];
    out[3 * i + 1] = kHex[mac[i] & 0xf];
    out[3 * i + 2] = ':';
  }
  out[17] = '\0';
}

const char* ModeName(E1000Mode mode) {
  return mode == E1000Mode::kMsi ? "msi" : "polling";
}

Status CmdIfconfig(const char* args, Output& out) {
  if (args[0] != '\0') {
    return UsageError();
  }
  if (NetIfCount() == 0) {
    return Failure("no network interface", ErrorKind::kNoDevice);
  }
  out.BeginArray("interfaces");
  for (int i = 0; i < NetIfCount(); ++i) {
    NetIf& n = NetIfAt(i);
    char mac[18];
    char ip[16];
    char mask[16];
    char gateway[16];
    char dns[16];
    const Ipv4Config c = IpConfig();
    const IpStats s = IpGetStats();
    FormatMac(n.mac, mac);
    FormatIp(c.ip, ip);
    FormatIp(c.mask, mask);
    FormatIp(c.gateway, gateway);
    FormatIp(c.dns, dns);
    const bool link = n.ops->link_up(n);
    const char* mode = ModeName(E1000GetMode());
    out.BeginObject();
    out.Str("name", n.name);
    out.Str("mac", mac);
    out.Str("ip", ip);
    out.Str("netmask", mask);
    out.Str("gateway", gateway);
    out.Str("dns", dns);
    out.Uint("lease_secs", c.lease_secs);
    out.Uint("ip_rx_packets", s.rx_packets);
    out.Uint("ip_rx_bad", s.rx_bad);
    out.Uint("ip_rx_fragments", s.rx_fragments);
    out.Uint("ip_tx_packets", s.tx_packets);
    out.Bool("link", link);
    out.Str("irq_mode", mode);
    out.Uint("irq_count", E1000IrqCount());
    out.Uint("rx_frames", n.stats.rx_frames);
    out.Size("rx_bytes", n.stats.rx_bytes);
    out.Uint("rx_dropped", n.stats.rx_dropped);
    out.Uint("tx_frames", n.stats.tx_frames);
    out.Size("tx_bytes", n.stats.tx_bytes);
    out.Uint("tx_errors", n.stats.tx_errors);
    out.EndObject();
  }
  out.EndArray();
  return Ok();
}

Status CmdArping(const char* args, Output& out) {
  uint8_t ip[4];
  if (!ParseIp(args, ip)) {
    return UsageError();
  }
  if (NetIfCount() == 0) {
    return Failure("no network interface", ErrorKind::kNoDevice);
  }
  NetIf& n = NetIfAt(0);
  if (!ArpRequest(n, ip)) {
    return Failure("send failed");
  }
  uint8_t mac[6];
  bool found = false;
  for (uint32_t waited = 0; waited < kArpTimeoutMs && !found;
       waited += kArpPollMs) {
    SleepMs(kArpPollMs);
    found = ArpLookup(ip, mac);
  }
  if (!found) {
    return Failure("no reply", ErrorKind::kTimeout);
  }
  char ip_text[16];
  char mac_text[18];
  FormatIp(ip, ip_text);
  FormatMac(mac, mac_text);
  out.Str("ip", ip_text);
  out.Str("mac", mac_text);
  return Ok();
}

void BeginPing(Output& out, const char* host, uint32_t count) {
  out.Str("host", host);
  out.Uint("sent", count);
  out.Uint("resolution_ms", 1000 / TimerFrequency());
  out.BeginArray("replies");
}

void PingReply(Output& out, uint32_t seq, int32_t rtt) {
  out.BeginObject();
  out.Uint("seq", seq);
  out.Bool("ok", rtt >= 0);
  out.Str("result", rtt >= 0 ? "reply" : rtt == -1 ? "timeout" : "send_failed");
  if (rtt >= 0) {
    out.Uint("rtt_ms", static_cast<uint32_t>(rtt));
  }
  out.EndObject();
}

Status CmdPing(const char* args, Output& out) {
  uint8_t ip[4];
  char host[16];
  size_t n = 0;
  while (args[n] != '\0' && args[n] != ' ' && n < sizeof(host) - 1) {
    host[n] = args[n];
    ++n;
  }
  host[n] = '\0';
  if (!ParseIp(host, ip)) {
    return UsageError();
  }
  const char* rest = args + n;
  while (*rest == ' ') {
    ++rest;
  }
  uint32_t count = 4;
  if (*rest != '\0') {
    count = 0;
    for (; *rest >= '0' && *rest <= '9'; ++rest) {
      count = count * 10 + static_cast<uint32_t>(*rest - '0');
      if (count > kPingMaxCount) {
        return UsageError();
      }
    }
    if (*rest != '\0' || count == 0) {
      return UsageError();
    }
  }
  if (NetIfCount() == 0) {
    return Failure("no network interface", ErrorKind::kNoDevice);
  }
  int32_t rtt[kPingMaxCount];
  uint32_t received = 0;
  char ip_text[16];
  FormatIp(ip, ip_text);
  const bool stream = !out.json();
  if (stream) {
    BeginPing(out, ip_text, count);
  }
  for (uint32_t seq = 0; seq < count; ++seq) {
    if (seq > 0) {
      SleepMs(kPingIntervalMs);
    }
    uint32_t ms = 0;
    switch (IcmpEcho(ip, static_cast<uint16_t>(seq), kPingTimeoutMs, &ms)) {
      case PingResult::kReply:
        rtt[seq] = static_cast<int32_t>(ms);
        ++received;
        break;
      case PingResult::kTimeout:
        rtt[seq] = -1;
        break;
      case PingResult::kSendFailed:
        rtt[seq] = -2;
        break;
    }
    if (stream) {
      PingReply(out, seq, rtt[seq]);
    }
  }
  if (!stream) {
    if (received == 0) {
      return Failure("no reply", ErrorKind::kTimeout);
    }
    BeginPing(out, ip_text, count);
    for (uint32_t seq = 0; seq < count; ++seq) {
      PingReply(out, seq, rtt[seq]);
    }
  }
  out.EndArray();
  out.Uint("received", received);
  if (received == 0) {
    return Failure("no reply", ErrorKind::kTimeout);
  }
  return Ok();
}

Status CmdDhcp(const char* args, Output& out) {
  if (args[0] != '\0') {
    return UsageError();
  }
  const char* err = DhcpAcquire();
  if (err != nullptr) {
    return Failure(err);
  }
  const Ipv4Config c = IpConfig();
  char ip[16];
  char mask[16];
  char gateway[16];
  char dns[16];
  FormatIp(c.ip, ip);
  FormatIp(c.mask, mask);
  FormatIp(c.gateway, gateway);
  FormatIp(c.dns, dns);
  out.Str("ip", ip);
  out.Str("netmask", mask);
  out.Str("gateway", gateway);
  out.Str("dns", dns);
  out.Uint("lease_secs", c.lease_secs);
  return Ok();
}

Status CmdResolve(const char* args, Output& out) {
  if (args[0] == '\0') {
    return UsageError();
  }
  for (const char* c = args; *c != '\0'; ++c) {
    if (*c == ' ') {
      return UsageError();
    }
  }
  DnsResult result;
  const char* err = DnsResolve(args, result);
  if (err != nullptr) {
    return Failure(err);
  }
  char ip[16];
  FormatIp(result.ip, ip);
  out.Str("name", args);
  out.Str("ip", ip);
  out.Uint("ttl", result.ttl);
  out.Bool("cached", result.cached);
  return Ok();
}

Status CmdTcptest(const char* args, Output& out) {
  char ip_text[16];
  size_t n = 0;
  while (args[n] != '\0' && args[n] != ' ' && n < sizeof(ip_text) - 1) {
    ip_text[n] = args[n];
    ++n;
  }
  ip_text[n] = '\0';
  uint8_t ip[4];
  if (!ParseIp(ip_text, ip) || args[n] != ' ') {
    return UsageError();
  }
  const char* p = args + n + 1;
  unsigned port = 0;
  if (*p < '0' || *p > '9') {
    return UsageError();
  }
  for (; *p >= '0' && *p <= '9'; ++p) {
    port = port * 10 + static_cast<unsigned>(*p - '0');
    if (port > 65535) {
      return UsageError();
    }
  }
  if (*p++ != ' ' || *p == '\0' || port == 0) {
    return UsageError();
  }
  size_t text_len = 0;
  while (p[text_len] != '\0') {
    ++text_len;
  }
  const int h = TcpConnect(ip, static_cast<uint16_t>(port), kTcpConnectTimeoutMs);
  if (h < 0) {
    return Failure(TcpErrorName(h));
  }
  int rc = TcpSend(h, reinterpret_cast<const uint8_t*>(p), text_len);
  char reply[256];
  int got = 0;
  if (rc >= 0) {
    got = TcpRecv(h, reinterpret_cast<uint8_t*>(reply), sizeof(reply) - 1,
                  kTcpRecvTimeoutMs);
    rc = got;
  }
  TcpClose(h);
  if (rc < 0) {
    return Failure(TcpErrorName(rc));
  }
  reply[got] = '\0';
  for (int i = 0; i < got; ++i) {
    if (reply[i] < ' ' || reply[i] > '~') {
      reply[i] = '.';
    }
  }
  out.Str("ip", ip_text);
  out.Uint("port", port);
  out.Uint("sent", text_len);
  out.Uint("received", static_cast<unsigned>(got));
  out.Str("data", reply);
  return Ok();
}

struct BodyCrc {
  uint32_t crc = 0xffffffffu;
};

void CrcUpdate(void* ctx, const uint8_t* data, size_t len) {
  uint32_t crc = static_cast<BodyCrc*>(ctx)->crc;
  for (size_t i = 0; i < len; ++i) {
    crc ^= data[i];
    for (int bit = 0; bit < 8; ++bit) {
      crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1)));
    }
  }
  static_cast<BodyCrc*>(ctx)->crc = crc;
}

void Sanitize(char* s, size_t len) {
  for (size_t i = 0; i < len; ++i) {
    if (s[i] != '\n' && (s[i] < ' ' || s[i] > '~')) {
      s[i] = '.';
    }
  }
}

struct Url {
  bool tls;
  char host[128];
  uint16_t port;
  const char* path;
};

bool ParseUrl(const char* text, Url& url) {
  constexpr char kHttp[] = "http://";
  constexpr char kHttps[] = "https://";
  url.tls = strncmp(text, kHttps, sizeof(kHttps) - 1) == 0;
  if (!url.tls && strncmp(text, kHttp, sizeof(kHttp) - 1) != 0) {
    return false;
  }
  const char* p = text + (url.tls ? sizeof(kHttps) : sizeof(kHttp)) - 1;
  size_t n = 0;
  while (*p != '\0' && *p != ':' && *p != '/') {
    if (n + 1 >= sizeof(url.host)) {
      return false;
    }
    url.host[n++] = *p++;
  }
  url.host[n] = '\0';
  unsigned port = url.tls ? 443 : 80;
  if (*p == ':') {
    port = 0;
    ++p;
    if (*p < '0' || *p > '9') {
      return false;
    }
    for (; *p >= '0' && *p <= '9'; ++p) {
      port = port * 10 + static_cast<unsigned>(*p - '0');
      if (port > 65535) {
        return false;
      }
    }
  }
  if (n == 0 || port == 0 || (*p != '\0' && *p != '/')) {
    return false;
  }
  url.port = static_cast<uint16_t>(port);
  url.path = *p == '\0' ? "/" : p;
  for (const char* c = url.path; *c != '\0'; ++c) {
    if (*c == ' ') {
      return false;
    }
  }
  return true;
}

const char* ResolveHost(const char* host, uint8_t ip[4]) {
  if (ParseIp(host, ip)) {
    return nullptr;
  }
  DnsResult result;
  const char* err = DnsResolve(host, result);
  if (err == nullptr) {
    NetCopy(ip, result.ip, 4);
  }
  return err;
}

Status CmdHttp(const char* args, Output& out) {
  Url url;
  if (!ParseUrl(args, url)) {
    return UsageError();
  }
  uint8_t ip[4];
  if (const char* err = ResolveHost(url.host, ip)) {
    return Failure(err);
  }
  char headers[1024];
  char preview[kHttpPreviewBytes + 1];
  BodyCrc crc;
  HttpResponse resp = {};
  resp.headers = headers;
  resp.headers_cap = sizeof(headers);
  resp.body = reinterpret_cast<uint8_t*>(preview);
  resp.body_cap = kHttpPreviewBytes;
  resp.on_body = CrcUpdate;
  resp.on_body_ctx = &crc;
  const auto request = url.tls ? HttpRequestTls : HttpRequestTcp;
  const char* err = request(ip, "GET", url.host, url.port, url.path, "",
                            nullptr, 0, kHttpRecvTimeoutMs, resp);
  if (err != nullptr) {
    return Failure(err);
  }
  const size_t shown =
      resp.body_total < kHttpPreviewBytes ? resp.body_total : kHttpPreviewBytes;
  preview[shown] = '\0';
  Sanitize(preview, shown);
  size_t headers_len = 0;
  while (headers[headers_len] != '\0') {
    ++headers_len;
  }
  Sanitize(headers, headers_len);
  const uint32_t checksum = ~crc.crc;
  char ip_text[16];
  FormatIp(ip, ip_text);
  out.Str("ip", ip_text);
  out.Uint("status", static_cast<uint64_t>(resp.status));
  out.Str("headers", headers);
  out.Uint("body_bytes", resp.body_total);
  out.Hex("crc32", checksum);
  out.BeginStr("body_preview");
  out.StrChunk(preview, shown);
  out.EndStr();
  return Ok();
}

constexpr int kFetchMaxRedirects = 5;

bool IsRedirect(int status) {
  return status == 301 || status == 302 || status == 303 || status == 307 ||
         status == 308;
}

// Copies the value of the Location header into out. False if there is none or
// it does not fit.
bool LocationHeader(const char* headers, char* out, size_t cap) {
  constexpr char kName[] = "location:";
  for (const char* line = headers; *line != '\0';) {
    const char* end = strchr(line, '\n');
    const size_t len = end != nullptr ? static_cast<size_t>(end - line)
                                      : strlen(line);
    bool match = len >= sizeof(kName) - 1;
    for (size_t i = 0; match && i < sizeof(kName) - 1; ++i) {
      const char c = line[i] >= 'A' && line[i] <= 'Z' ? line[i] + 32 : line[i];
      match = c == kName[i];
    }
    if (match) {
      const char* value = line + sizeof(kName) - 1;
      const char* stop = line + len;
      while (value < stop && *value == ' ') {
        ++value;
      }
      while (stop > value && (stop[-1] == ' ' || stop[-1] == '\r')) {
        --stop;
      }
      const size_t n = static_cast<size_t>(stop - value);
      if (n == 0 || n >= cap) {
        return false;
      }
      memcpy(out, value, n);
      out[n] = '\0';
      return true;
    }
    line = end != nullptr ? end + 1 : line + len;
  }
  return false;
}

// Builds the absolute URL that the Location value `loc` of a response to
// `cur` points to. False if it does not fit in cap or has another scheme.
bool RedirectUrl(const Url& cur, const char* loc, char* out, size_t cap) {
  if (strncmp(loc, "http://", 7) == 0 || strncmp(loc, "https://", 8) == 0) {
    if (strlen(loc) >= cap) {
      return false;
    }
    strcpy(out, loc);
    return true;
  }
  const char* scheme = cur.tls ? "https" : "http";
  if (loc[0] == '/' && loc[1] == '/') {
    if (strlen(scheme) + 1 + strlen(loc) >= cap) {
      return false;
    }
    snprintk(out, cap, "%s:%s", scheme, loc);
    return true;
  }
  const char* colon = loc;
  while (*colon != '\0' && *colon != ':' && *colon != '/') {
    ++colon;
  }
  if (*colon == ':') {
    return false;
  }
  size_t dir_len = 0;
  if (loc[0] != '/') {
    const char* query = strchr(cur.path, '?');
    dir_len = query != nullptr ? static_cast<size_t>(query - cur.path)
                               : strlen(cur.path);
    while (dir_len > 0 && cur.path[dir_len - 1] != '/') {
      --dir_len;
    }
  }
  if (strlen(scheme) + 3 + strlen(cur.host) + 7 + dir_len + strlen(loc) >= cap) {
    return false;
  }
  snprintk(out, cap, "%s://%s:%u", scheme, cur.host,
           static_cast<unsigned>(cur.port));
  const size_t n = strlen(out);
  memcpy(out + n, cur.path, dir_len);
  strcpy(out + n + dir_len, loc);
  return true;
}

struct FetchSink {
  const HttpResponse* resp;
  const char* path;
  int fd = -1;
  uint64_t bytes = 0;
  FsError error = FsError::kOk;
};

void FetchWrite(void* ctx, const uint8_t* data, size_t len) {
  auto& sink = *static_cast<FetchSink*>(ctx);
  if (sink.error != FsError::kOk || sink.resp->status != 200) {
    return;
  }
  if (sink.fd < 0) {
    sink.error = VfsOpen(sink.path, kVfsWrite | kVfsCreate | kVfsTruncate,
                         &sink.fd);
    if (sink.error != FsError::kOk) {
      return;
    }
  }
  while (len > 0) {
    uint32_t done;
    const uint32_t n = len < 0x10000 ? static_cast<uint32_t>(len) : 0x10000;
    sink.error = VfsWrite(sink.fd, data, n, &done);
    if (sink.error != FsError::kOk) {
      return;
    }
    data += done;
    len -= done;
    sink.bytes += done;
  }
}

Status CmdFetch(const char* args, Output& out) {
  static char message[64];
  char url_text[256];
  char path[kVfsPathMax];
  const char* p = args;
  size_t n = 0;
  while (*p != '\0' && *p != ' ') {
    if (n + 1 >= sizeof(url_text)) {
      return UsageError();
    }
    url_text[n++] = *p++;
  }
  url_text[n] = '\0';
  while (*p == ' ') {
    ++p;
  }
  n = 0;
  while (*p != '\0' && *p != ' ') {
    if (n + 1 >= sizeof(path)) {
      return UsageError();
    }
    path[n++] = *p++;
  }
  path[n] = '\0';
  Url url;
  if (n == 0 || *p != '\0' || !ParseUrl(url_text, url)) {
    return UsageError();
  }
  char headers[1024];
  HttpResponse resp = {};
  FetchSink sink = {&resp, path};
  const char* err = nullptr;
  int redirects = 0;
  for (;; ++redirects) {
    uint8_t ip[4];
    err = ResolveHost(url.host, ip);
    if (err != nullptr) {
      break;
    }
    resp = {};
    headers[0] = '\0';
    resp.headers = headers;
    resp.headers_cap = sizeof(headers);
    resp.on_body = FetchWrite;
    resp.on_body_ctx = &sink;
    const auto request = url.tls ? HttpRequestTls : HttpRequestTcp;
    err = request(ip, "GET", url.host, url.port, url.path, "", nullptr, 0,
                  kHttpRecvTimeoutMs, resp);
    if (err != nullptr || !IsRedirect(resp.status)) {
      break;
    }
    char location[256];
    char next[256];
    if (redirects == kFetchMaxRedirects) {
      err = "too many redirects";
    } else if (!LocationHeader(headers, location, sizeof(location))) {
      err = "redirect without a usable Location";
    } else if (!RedirectUrl(url, location, next, sizeof(next))) {
      err = "bad redirect Location";
    } else {
      strcpy(url_text, next);
      if (!ParseUrl(url_text, url)) {
        err = "bad redirect Location";
      }
    }
    if (err != nullptr) {
      break;
    }
  }
  if (err == nullptr && resp.status != 200) {
    snprintk(message, sizeof(message), "HTTP status %d", resp.status);
    err = message;
  }
  if (err == nullptr && sink.error == FsError::kOk && sink.fd < 0) {
    sink.error = VfsOpen(path, kVfsWrite | kVfsCreate | kVfsTruncate, &sink.fd);
  }
  if (err == nullptr && sink.error != FsError::kOk) {
    err = FsErrorMessage(sink.error);
  }
  if (sink.fd >= 0) {
    VfsClose(sink.fd);
    if (err != nullptr) {
      VfsRemove(path);
    }
  }
  if (err != nullptr) {
    return Failure(err);
  }
  out.Str("path", path);
  out.Uint("bytes", sink.bytes);
  out.Uint("status", static_cast<uint64_t>(resp.status));
  out.Uint("redirects", static_cast<uint64_t>(redirects));
  return Ok();
}

void WriteNicdiag(Output& out, const Rtl8168Diag& d) {
  out.Hex("xid", d.xid);
  out.Hex("cr", d.cr);
  out.Hex("tcr", d.tcr);
  out.Hex("rcr", d.rcr);
  out.Hex("isr", d.isr);
  out.Hex("phy_status", d.phy_status);
  out.Hex("misc", d.misc);
  out.Hex("mcu", d.mcu);
  out.Uint("tx_owned", d.tx_owned);
  out.Uint("rx_ipv4", d.rx_ipv4);
  out.Uint("rx_arp", d.rx_arp);
  out.Uint("rx_other", d.rx_other);
  out.Bool("tally_ok", d.tally_ok);
  out.Uint("tx_ok", d.tx_ok);
  out.Uint("rx_ok", d.rx_ok);
  out.Uint("tx_err", d.tx_err);
  out.Uint("rx_err", d.rx_err);
  out.Uint("rx_missed", d.rx_missed);
  out.Uint("align_err", d.align_err);
  out.Uint("rx_unicast", d.rx_unicast);
  out.Uint("rx_broadcast", d.rx_broadcast);
  out.Uint("rx_multicast", d.rx_multicast);
  out.Uint("tx_aborted", d.tx_aborted);
  out.Uint("tx_underrun", d.tx_underrun);
}

Status CmdNicdiag(const char* args, Output& out) {
  if (args[0] != '\0') {
    return UsageError();
  }
  Rtl8168Diag d;
  if (!Rtl8168GetDiag(&d)) {
    return Failure("no RTL8168", ErrorKind::kNoDevice);
  }
  WriteNicdiag(out, d);
  return Ok();
}

void WriteStep(Output& out, const char* name, bool ok, const char* detail) {
  out.BeginObject();
  out.Str("name", name);
  out.Bool("ok", ok);
  out.Str("detail", detail);
  out.EndObject();
}

Status CmdNettest(const char* args, Output& out) {
  if (args[0] != '\0') {
    return UsageError();
  }
  if (NetIfCount() == 0) {
    return Failure("no network interface", ErrorKind::kNoDevice);
  }
  NetIf& n = NetIfAt(0);
  char text[64];
  out.BeginArray("steps");
  const bool link = n.ops->link_up(n);
  WriteStep(out, "link", link, n.name);

  uint32_t waited = 0;
  while (IpConfig().ip[0] == 0 && waited < kNettestDhcpWaitMs) {
    SleepMs(kNettestPollMs);
    waited += kNettestPollMs;
  }
  const Ipv4Config c = IpConfig();
  const bool dhcp = c.ip[0] != 0;
  FormatIp(c.ip, text);
  WriteStep(out, "dhcp", dhcp, text);

  bool gateway = false;
  FormatIp(c.gateway, text);
  if (dhcp) {
    uint32_t ms = 0;
    gateway = IcmpEcho(c.gateway, 0, kPingTimeoutMs, &ms) == PingResult::kReply;
  }
  WriteStep(out, "gateway", gateway, dhcp ? text : "skipped");

  DnsResult dns_result;
  const char* err = dhcp ? DnsResolve(kNettestHost, dns_result) : "skipped";
  const bool dns = err == nullptr;
  if (dns) {
    FormatIp(dns_result.ip, text);
  }
  WriteStep(out, "dns", dns, dns ? text : err);

  HttpResponse resp = {};
  char headers[512];
  uint8_t body[64];
  resp.headers = headers;
  resp.headers_cap = sizeof(headers);
  resp.body = body;
  resp.body_cap = sizeof(body);
  err = dns ? HttpRequestTcp(dns_result.ip, "GET", kNettestHost, 80, "/", "",
                             nullptr, 0, kHttpRecvTimeoutMs, resp)
            : "skipped";
  const bool http = err == nullptr && resp.status == 200;
  if (err == nullptr) {
    snprintk(text, sizeof(text), "status %d, %lu bytes", resp.status,
             static_cast<unsigned long long>(resp.body_total));
  }
  WriteStep(out, "http", http, err == nullptr ? text : err);
  out.EndArray();

  out.Uint("passed", link + dhcp + gateway + dns + http);
  out.Uint("total", 5);
  out.BeginObject("counters");
  out.Uint("rx_frames", n.stats.rx_frames);
  out.Uint("tx_frames", n.stats.tx_frames);
  const IpStats s = IpGetStats();
  out.Uint("rx_dropped", n.stats.rx_dropped);
  out.Uint("ip_rx_packets", s.rx_packets);
  out.Uint("ip_rx_bad", s.rx_bad);
  out.Uint("ip_rx_fragments", s.rx_fragments);
  out.EndObject();
  return Ok();
}

const Command kCommands[] = {
    {"ifconfig", "show network interfaces", "ifconfig", CmdIfconfig},
    {"dhcp", "obtain the IPv4 configuration with DHCP", "dhcp", CmdDhcp},
    {"resolve", "look up an A record with DNS", "resolve <name>", CmdResolve},
    {"ping", "send ICMP echo requests", "ping <a.b.c.d> [count]", CmdPing},
    {"tcptest", "send text over TCP and print the reply",
     "tcptest <a.b.c.d> <port> <text>", CmdTcptest},
    {"http", "GET a http:// or https:// URL and print status, headers and body start",
     "http http[s]://host[:port]/path", CmdHttp},
    {"fetch", "download a http:// or https:// URL into a file (follows up to 5 redirects)",
     "fetch http[s]://host[:port]/path <file>", CmdFetch},
    {"arping", "resolve an IPv4 address with ARP", "arping <a.b.c.d>",
     CmdArping},
    {"nicdiag", "show RTL8168 registers and tally counters", "nicdiag",
     CmdNicdiag},
    {"nettest", "check link, DHCP, gateway ping, DNS and HTTP in one run",
     "nettest", CmdNettest},
};

}  // namespace

const CommandTable kNetCommands = {kCommands,
                                   sizeof(kCommands) / sizeof(kCommands[0])};
