#include "net/dhcp.hpp"

#include "interrupt/timer.hpp"
#include "net/bytes.hpp"
#include "net/ip.hpp"
#include "net/netif.hpp"
#include "net/udp.hpp"
#include "shell/printk.hpp"
#include "task/task.hpp"

namespace {

constexpr uint16_t kServerPort = 67;
constexpr uint16_t kClientPort = 68;
constexpr size_t kFixedLen = 236;
constexpr uint32_t kMagic = 0x63825363;
constexpr uint32_t kFlagBroadcast = 0x8000;
constexpr uint32_t kWaitMs = 2000;
constexpr int kAttempts = 3;

constexpr uint8_t kOptMask = 1;
constexpr uint8_t kOptRouter = 3;
constexpr uint8_t kOptDns = 6;
constexpr uint8_t kOptRequestedIp = 50;
constexpr uint8_t kOptLease = 51;
constexpr uint8_t kOptMessageType = 53;
constexpr uint8_t kOptServerId = 54;
constexpr uint8_t kOptParamList = 55;
constexpr uint8_t kOptEnd = 255;

constexpr uint8_t kDiscover = 1;
constexpr uint8_t kOffer = 2;
constexpr uint8_t kRequest = 3;
constexpr uint8_t kAck = 5;
constexpr uint8_t kNak = 6;

Mutex g_run;

struct Reply {
  uint8_t type;
  uint8_t yiaddr[4];
  uint8_t server[4];
  uint8_t mask[4];
  uint8_t router[4];
  uint8_t dns[4];
  uint32_t lease;
  bool has_mask;
  bool has_server;
  bool has_lease;
};

size_t Build(uint8_t* p, uint8_t type, uint32_t xid, const uint8_t mac[6],
             const uint8_t* requested_ip, const uint8_t* server) {
  for (size_t i = 0; i < kFixedLen; ++i) {
    p[i] = 0;
  }
  p[0] = 1;
  p[1] = 1;
  p[2] = 6;
  NetPut32(p + 4, xid);
  NetPut16(p + 10, kFlagBroadcast);
  NetCopy(p + 28, mac, 6);
  NetPut32(p + kFixedLen, kMagic);
  uint8_t* o = p + kFixedLen + 4;
  *o++ = kOptMessageType;
  *o++ = 1;
  *o++ = type;
  if (requested_ip != nullptr) {
    *o++ = kOptRequestedIp;
    *o++ = 4;
    NetCopy(o, requested_ip, 4);
    o += 4;
    *o++ = kOptServerId;
    *o++ = 4;
    NetCopy(o, server, 4);
    o += 4;
  }
  *o++ = kOptParamList;
  *o++ = 4;
  *o++ = kOptMask;
  *o++ = kOptRouter;
  *o++ = kOptDns;
  *o++ = kOptLease;
  *o++ = kOptEnd;
  return static_cast<size_t>(o - p);
}

bool Parse(const uint8_t* p, size_t len, uint32_t xid, const uint8_t mac[6],
           Reply& r) {
  if (len < kFixedLen + 4 || p[0] != 2 || NetGet32(p + 4) != xid ||
      !NetEqual(p + 28, mac, 6) || NetGet32(p + kFixedLen) != kMagic) {
    return false;
  }
  r = {};
  NetCopy(r.yiaddr, p + 16, 4);
  size_t i = kFixedLen + 4;
  while (i < len && p[i] != kOptEnd) {
    if (p[i] == 0) {
      ++i;
      continue;
    }
    if (i + 1 >= len || i + 2 + p[i + 1] > len) {
      return false;
    }
    const uint8_t code = p[i];
    const uint8_t n = p[i + 1];
    const uint8_t* v = p + i + 2;
    if (code == kOptMessageType && n == 1) {
      r.type = v[0];
    } else if (code == kOptMask && n == 4) {
      NetCopy(r.mask, v, 4);
      r.has_mask = true;
    } else if (code == kOptRouter && n >= 4) {
      NetCopy(r.router, v, 4);
    } else if (code == kOptDns && n >= 4) {
      NetCopy(r.dns, v, 4);
    } else if (code == kOptServerId && n == 4) {
      NetCopy(r.server, v, 4);
      r.has_server = true;
    } else if (code == kOptLease && n == 4) {
      r.lease = NetGet32(v);
      r.has_lease = true;
    }
    i += 2 + n;
  }
  return r.type != 0;
}

// Sends `msg` and waits for a reply of type `want` (or a NAK) for this xid.
const char* Exchange(UdpSocket* socket, const uint8_t* msg, size_t len,
                     uint32_t xid, const uint8_t mac[6], uint8_t want,
                     Reply& reply) {
  static const uint8_t kBroadcast[4] = {255, 255, 255, 255};
  for (int attempt = 0; attempt < kAttempts; ++attempt) {
    if (!UdpSendTo(socket, kBroadcast, kServerPort, msg, len)) {
      return "send failed";
    }
    const uint64_t start = TimerGetTicks();
    const uint64_t window = static_cast<uint64_t>(kWaitMs) *
                            TimerFrequency() / 1000;
    for (;;) {
      const uint64_t elapsed = TimerGetTicks() - start;
      if (elapsed >= window) {
        break;
      }
      uint8_t buf[kUdpMaxPayload];
      uint8_t src[4];
      uint16_t src_port;
      const int n = UdpRecvFrom(socket, buf, sizeof(buf), src, &src_port,
                                static_cast<uint32_t>((window - elapsed) *
                                                      1000 / TimerFrequency()));
      if (n < 0) {
        break;
      }
      if (Parse(buf, static_cast<size_t>(n), xid, mac, reply)) {
        if (reply.type == kNak) {
          return "server sent NAK";
        }
        if (reply.type == want) {
          return nullptr;
        }
      }
    }
  }
  return "no response";
}

const char* Acquire() {
  if (NetIfCount() == 0) {
    return "no network interface";
  }
  const uint8_t* mac = NetIfAt(0).mac;
  UdpSocket* socket = UdpOpen(kClientPort);
  if (socket == nullptr) {
    return "port 68 busy";
  }
  const uint32_t xid = static_cast<uint32_t>(TimerGetTicks()) ^ 0x4b454d4f;
  uint8_t msg[kFixedLen + 4 + 32];
  Reply offer;
  Reply ack;
  const char* err = nullptr;

  size_t len = Build(msg, kDiscover, xid, mac, nullptr, nullptr);
  err = Exchange(socket, msg, len, xid, mac, kOffer, offer);
  if (err == nullptr && !(offer.has_mask && offer.has_server)) {
    err = "incomplete offer";
  }
  if (err == nullptr) {
    len = Build(msg, kRequest, xid, mac, offer.yiaddr, offer.server);
    err = Exchange(socket, msg, len, xid, mac, kAck, ack);
  }
  UdpClose(socket);
  if (err != nullptr) {
    return err;
  }
  if (!ack.has_mask) {
    return "incomplete ack";
  }
  Ipv4Config config = {};
  NetCopy(config.ip, ack.yiaddr, 4);
  NetCopy(config.mask, ack.mask, 4);
  NetCopy(config.gateway, ack.router, 4);
  NetCopy(config.dns, ack.dns, 4);
  config.lease_secs = ack.has_lease ? ack.lease : 0;
  IpSetConfig(config);
  return nullptr;
}

void BootMain(void* /*arg*/) {
  const char* err = DhcpAcquire();
  if (err != nullptr) {
    printk("dhcp: %s\n", err);
  }
}

}  // namespace

const char* DhcpAcquire() {
  MutexLock lock(g_run);
  return Acquire();
}

void StartDhcp() { TaskCreate("dhcp", BootMain, nullptr); }
