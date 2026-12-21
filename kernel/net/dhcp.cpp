#include "net/dhcp.hpp"

#include "cpu/interrupt_guard.hpp"
#include "interrupt/timer.hpp"
#include "net/bytes.hpp"
#include "net/ip.hpp"
#include "net/netif.hpp"
#include "net/unic.hpp"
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
constexpr uint32_t kLeasePollMs = 500;
constexpr uint32_t kRetryMinMs = 1000;
constexpr uint32_t kInfiniteLease = 0xffffffff;

constexpr uint8_t kOptMask = 1;
constexpr uint8_t kOptRouter = 3;
constexpr uint8_t kOptDns = 6;
constexpr uint8_t kOptNtp = 42;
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

// 現在のリース。g_run を持つ側が更新し、更新時は割り込みを止める
struct Lease {
  bool active;
  uint8_t server[4];
  uint32_t secs;
  uint64_t start;
};
Lease g_lease;

struct Reply {
  uint8_t type;
  uint8_t yiaddr[4];
  uint8_t server[4];
  uint8_t mask[4];
  uint8_t router[4];
  uint8_t dns[4];
  uint8_t ntp[4];
  uint32_t lease;
  bool has_mask;
  bool has_server;
  bool has_lease;
};

size_t Build(uint8_t* p, uint8_t type, uint32_t xid, const uint8_t mac[6],
             const uint8_t* requested_ip, const uint8_t* server,
             const uint8_t* ciaddr) {
  for (size_t i = 0; i < kFixedLen; ++i) {
    p[i] = 0;
  }
  p[0] = 1;
  p[1] = 1;
  p[2] = 6;
  NetPut32(p + 4, xid);
  if (ciaddr == nullptr) {
    NetPut16(p + 10, kFlagBroadcast);
  } else {
    NetCopy(p + 12, ciaddr, 4);
  }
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
  *o++ = 5;
  *o++ = kOptMask;
  *o++ = kOptRouter;
  *o++ = kOptDns;
  *o++ = kOptLease;
  *o++ = kOptNtp;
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
    } else if (code == kOptNtp && n >= 4) {
      NetCopy(r.ntp, v, 4);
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
const char* Exchange(UdpSocket* socket, const uint8_t dst[4],
                     const uint8_t* msg, size_t len, uint32_t xid,
                     const uint8_t mac[6], uint8_t want, Reply& reply,
                     int attempts) {
  for (int attempt = 0; attempt < attempts; ++attempt) {
    if (!UdpSendTo(socket, dst, kServerPort, msg, len)) {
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

const uint8_t kBroadcast[4] = {255, 255, 255, 255};

const char* ApplyAck(const Reply& ack, const uint8_t server[4]) {
  if (!ack.has_mask) {
    return "incomplete ack";
  }
  Ipv4Config config = {};
  NetCopy(config.ip, ack.yiaddr, 4);
  NetCopy(config.mask, ack.mask, 4);
  NetCopy(config.gateway, ack.router, 4);
  NetCopy(config.dns, ack.dns, 4);
  NetCopy(config.ntp, ack.ntp, 4);
  config.lease_secs = ack.has_lease ? ack.lease : 0;
  InterruptGuard guard;
  IpSetConfig(config);
  g_lease.active = config.lease_secs != 0 && config.lease_secs != kInfiniteLease;
  NetCopy(g_lease.server, server, 4);
  g_lease.secs = config.lease_secs;
  g_lease.start = TimerGetTicks();
  return nullptr;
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

  size_t len = Build(msg, kDiscover, xid, mac, nullptr, nullptr, nullptr);
  err = Exchange(socket, kBroadcast, msg, len, xid, mac, kOffer, offer,
                 kAttempts);
  if (err == nullptr && !(offer.has_mask && offer.has_server)) {
    err = "incomplete offer";
  }
  if (err == nullptr) {
    len = Build(msg, kRequest, xid, mac, offer.yiaddr, offer.server, nullptr);
    err = Exchange(socket, kBroadcast, msg, len, xid, mac, kAck, ack,
                   kAttempts);
  }
  UdpClose(socket);
  if (err != nullptr) {
    return err;
  }
  return ApplyAck(ack, offer.server);
}

// 手持ちのアドレスをREQUESTで延長する。T1ならサーバへユニキャスト、T2以降はブロードキャスト
const char* Renew(const Lease& lease, bool broadcast) {
  MutexLock lock(g_run);
  if (NetIfCount() == 0) {
    return "no network interface";
  }
  UdpSocket* socket = UdpOpen(kClientPort);
  if (socket == nullptr) {
    return "port 68 busy";
  }
  const uint32_t xid = static_cast<uint32_t>(TimerGetTicks()) ^ 0x4b454d4f;
  const uint8_t* mac = NetIfAt(0).mac;
  const Ipv4Config current = IpConfig();
  uint8_t msg[kFixedLen + 4 + 32];
  const size_t len = Build(msg, kRequest, xid, mac, nullptr, nullptr, current.ip);
  Reply ack;
  const char* err = Exchange(socket, broadcast ? kBroadcast : lease.server, msg,
                             len, xid, mac, kAck, ack, 1);
  UdpClose(socket);
  return err != nullptr ? err : ApplyAck(ack, lease.server);
}

void Deconfigure() {
  MutexLock lock(g_run);
  InterruptGuard guard;
  IpSetConfig(Ipv4Config{});
  g_lease.active = false;
}

uint64_t MsToTicks(uint64_t ms) { return ms * TimerFrequency() / 1000; }

// T1(リースの1/2)でユニキャスト、T2(7/8)でブロードキャストして更新し、期限が来たら設定を捨てる
void LeaseLoop() {
  uint64_t retry_at = 0;
  for (;;) {
    SleepMs(kLeasePollMs);
    Lease lease;
    {
      InterruptGuard guard;
      lease = g_lease;
    }
    if (!lease.active) {
      continue;
    }
    const uint64_t now = TimerGetTicks();
    const uint64_t lease_ms = static_cast<uint64_t>(lease.secs) * 1000;
    const uint64_t elapsed_ms = (now - lease.start) * 1000 / TimerFrequency();
    if (elapsed_ms >= lease_ms) {
      Deconfigure();
      printk("dhcp: lease expired\n");
    } else if (elapsed_ms >= lease_ms / 2 && now >= retry_at) {
      const bool broadcast = elapsed_ms >= lease_ms / 8 * 7;
      const char* err = Renew(lease, broadcast);
      if (err == nullptr) {
        printk("dhcp: lease renewed (%s)\n", broadcast ? "rebind" : "renew");
        retry_at = 0;
      } else {
        const uint64_t wait_ms = (lease_ms - elapsed_ms) / 2;
        retry_at = TimerGetTicks() +
                   MsToTicks(wait_ms > kRetryMinMs ? wait_ms : kRetryMinMs);
        printk("dhcp: renew failed: %s\n", err);
      }
    }
  }
}

void BootMain(void* arg) {
  if (arg != nullptr) {
    UnicWaitLinkUp();
  }
  const char* err = DhcpAcquire();
  if (err != nullptr) {
    printk("dhcp: %s\n", err);
  }
  LeaseLoop();
}

}  // namespace

const char* DhcpAcquire() {
  MutexLock lock(g_run);
  return Acquire();
}

void StartDhcp(bool wait_user_nic) {
  static int marker;
  TaskCreate("dhcp", BootMain, wait_user_nic ? &marker : nullptr);
}
