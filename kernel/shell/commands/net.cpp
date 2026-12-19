#include "drivers/e1000.hpp"
#include "interrupt/timer.hpp"
#include "net/arp.hpp"
#include "net/ip.hpp"
#include "net/netif.hpp"
#include "shell/command.hpp"

namespace {

constexpr uint32_t kArpTimeoutMs = 2000;
constexpr uint32_t kArpPollMs = 10;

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
    return Failure("no network interface");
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
    return Failure("no network interface");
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
    return Failure("no reply");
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

const Command kCommands[] = {
    {"ifconfig", "show network interfaces", "ifconfig", CmdIfconfig},
    {"arping", "resolve an IPv4 address with ARP", "arping <a.b.c.d>",
     CmdArping},
};

}  // namespace

const CommandTable kNetCommands = {kCommands,
                                   sizeof(kCommands) / sizeof(kCommands[0])};
