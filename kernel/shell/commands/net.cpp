#include "drivers/e1000.hpp"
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
#include "shell/command.hpp"

namespace {

constexpr uint32_t kArpTimeoutMs = 2000;
constexpr uint32_t kArpPollMs = 10;
constexpr uint32_t kPingMaxCount = 16;
constexpr uint32_t kPingTimeoutMs = 1000;
constexpr uint32_t kPingIntervalMs = 1000;
constexpr uint32_t kTcpConnectTimeoutMs = 5000;
constexpr uint32_t kTcpRecvTimeoutMs = 3000;
constexpr size_t kHttpPreviewBytes = 512;

void FormatMac(const uint8_t mac[6], char out[18]) {
  static const char kHex[] = "0123456789abcdef";
  for (int i = 0; i < 6; ++i) {
    out[3 * i] = kHex[mac[i] >> 4];
    out[3 * i + 1] = kHex[mac[i] & 0xf];
    out[3 * i + 2] = ':';
  }
  out[17] = '\0';
}

void FormatIp(const uint8_t ip[4], char out[16]) {
  int n = 0;
  for (int i = 0; i < 4; ++i) {
    if (i > 0) {
      out[n++] = '.';
    }
    if (ip[i] >= 100) {
      out[n++] = static_cast<char>('0' + ip[i] / 100);
    }
    if (ip[i] >= 10) {
      out[n++] = static_cast<char>('0' + ip[i] / 10 % 10);
    }
    out[n++] = static_cast<char>('0' + ip[i] % 10);
  }
  out[n] = '\0';
}

bool ParseIp(const char* s, uint8_t ip[4]) {
  for (int i = 0; i < 4; ++i) {
    if (*s < '0' || *s > '9') {
      return false;
    }
    unsigned v = 0;
    while (*s >= '0' && *s <= '9') {
      v = v * 10 + static_cast<unsigned>(*s++ - '0');
      if (v > 255) {
        return false;
      }
    }
    ip[i] = static_cast<uint8_t>(v);
    if (i < 3 && *s++ != '.') {
      return false;
    }
  }
  return *s == '\0';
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
    out.Text("%s: mac %s ip %s link %s irq %s\n", n.name, mac, ip,
             link ? "up" : "down", mode);
    out.Text("  mask %s gateway %s dns %s lease %us\n", mask, gateway, dns,
             c.lease_secs);
    out.Text("  ip rx %lu bad %lu fragments %lu, tx %lu\n", s.rx_packets,
             s.rx_bad, s.rx_fragments, s.tx_packets);
    out.Text("  rx %lu frames %lu bytes %lu dropped, tx %lu frames %lu bytes "
             "%lu errors\n",
             n.stats.rx_frames, n.stats.rx_bytes, n.stats.rx_dropped,
             n.stats.tx_frames, n.stats.tx_bytes, n.stats.tx_errors);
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
    out.Uint("rx_bytes", n.stats.rx_bytes);
    out.Uint("rx_dropped", n.stats.rx_dropped);
    out.Uint("tx_frames", n.stats.tx_frames);
    out.Uint("tx_bytes", n.stats.tx_bytes);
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
  out.Text("%s is at %s\n", ip_text, mac_text);
  out.Str("ip", ip_text);
  out.Str("mac", mac_text);
  return Ok();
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
  for (uint32_t seq = 0; seq < count; ++seq) {
    if (seq > 0) {
      SleepMs(kPingIntervalMs);
    }
    uint32_t ms = 0;
    switch (IcmpEcho(ip, static_cast<uint16_t>(seq), kPingTimeoutMs, &ms)) {
      case PingResult::kReply:
        rtt[seq] = static_cast<int32_t>(ms);
        ++received;
        out.Text("reply from %s: seq=%u rtt=%u ms\n", ip_text, seq, ms);
        break;
      case PingResult::kTimeout:
        rtt[seq] = -1;
        out.Text("seq=%u timeout\n", seq);
        break;
      case PingResult::kSendFailed:
        rtt[seq] = -2;
        out.Text("seq=%u send failed (no route or ARP)\n", seq);
        break;
    }
  }
  out.Text("%u sent, %u received (rtt has 10 ms resolution)\n", count,
           received);
  if (received == 0) {
    return Failure("no reply", ErrorKind::kTimeout);
  }
  out.Str("host", ip_text);
  out.Uint("sent", count);
  out.Uint("received", received);
  out.Uint("resolution_ms", 1000 / TimerFrequency());
  out.BeginArray("replies");
  for (uint32_t i = 0; i < count; ++i) {
    out.BeginObject();
    out.Uint("seq", i);
    out.Bool("ok", rtt[i] >= 0);
    if (rtt[i] >= 0) {
      out.Uint("rtt_ms", static_cast<uint32_t>(rtt[i]));
    }
    out.EndObject();
  }
  out.EndArray();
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
  out.Text("ip %s mask %s gateway %s dns %s lease %us\n", ip, mask, gateway,
           dns, c.lease_secs);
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
  out.Text("%s has address %s (ttl %us%s)\n", args, ip, result.ttl,
           result.cached ? ", cached" : "");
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
  out.Text("sent %u bytes, received %u bytes: %s\n", text_len, got, reply);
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

Status CmdHttp(const char* args, Output& out) {
  constexpr char kScheme[] = "http://";
  for (size_t i = 0; kScheme[i] != '\0'; ++i) {
    if (args[i] != kScheme[i]) {
      return UsageError();
    }
  }
  const char* p = args + sizeof(kScheme) - 1;
  char host[128];
  size_t n = 0;
  while (*p != '\0' && *p != ':' && *p != '/') {
    if (n + 1 >= sizeof(host)) {
      return UsageError();
    }
    host[n++] = *p++;
  }
  host[n] = '\0';
  unsigned port = 80;
  if (*p == ':') {
    port = 0;
    ++p;
    if (*p < '0' || *p > '9') {
      return UsageError();
    }
    for (; *p >= '0' && *p <= '9'; ++p) {
      port = port * 10 + static_cast<unsigned>(*p - '0');
      if (port > 65535) {
        return UsageError();
      }
    }
  }
  if (n == 0 || port == 0 || (*p != '\0' && *p != '/')) {
    return UsageError();
  }
  const char* path = *p == '\0' ? "/" : p;
  for (const char* c = path; *c != '\0'; ++c) {
    if (*c == ' ') {
      return UsageError();
    }
  }

  uint8_t ip[4];
  if (!ParseIp(host, ip)) {
    DnsResult result;
    const char* err = DnsResolve(host, result);
    if (err != nullptr) {
      return Failure(err);
    }
    NetCopy(ip, result.ip, 4);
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
  const char* err = HttpRequestTcp(ip, "GET", host, static_cast<uint16_t>(port),
                                   path, "", nullptr, 0, resp);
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
  out.Text("HTTP %d from %s\n%s\n%s%s\n", resp.status, ip_text, headers, preview,
           shown < resp.body_total ? "\n..." : "");
  out.Text("body %lu bytes crc32 %08x\n", resp.body_total, checksum);
  out.Str("ip", ip_text);
  out.Uint("status", static_cast<uint64_t>(resp.status));
  out.Str("headers", headers);
  out.Uint("body_bytes", resp.body_total);
  out.Hex("crc32", checksum);
  out.Str("body_preview", preview);
  return Ok();
}

const Command kCommands[] = {
    {"ifconfig", "show network interfaces", "ifconfig", CmdIfconfig},
    {"dhcp", "obtain the IPv4 configuration with DHCP", "dhcp", CmdDhcp},
    {"resolve", "look up an A record with DNS", "resolve <name>", CmdResolve},
    {"ping", "send ICMP echo requests", "ping <a.b.c.d> [count]", CmdPing},
    {"tcptest", "send text over TCP and print the reply",
     "tcptest <a.b.c.d> <port> <text>", CmdTcptest},
    {"http", "GET a http:// URL and print status, headers and body start",
     "http http://host[:port]/path", CmdHttp},
    {"arping", "resolve an IPv4 address with ARP", "arping <a.b.c.d>",
     CmdArping},
};

}  // namespace

const CommandTable kNetCommands = {kCommands,
                                   sizeof(kCommands) / sizeof(kCommands[0])};
