#include "net/udp.hpp"

#include "cpu/interrupt_guard.hpp"
#include "interrupt/timer.hpp"
#include "net/bytes.hpp"
#include "net/ip.hpp"
#include "task/task.hpp"

namespace {

constexpr size_t kUdpHeader = 8;
constexpr int kMaxSockets = 8;
constexpr int kQueueDepth = 4;
constexpr uint16_t kEphemeralFirst = 49152;

struct Datagram {
  uint8_t src_ip[4];
  uint16_t src_port;
  uint16_t len;
  uint8_t data[kUdpMaxPayload];
};

}  // namespace

struct UdpSocket {
  bool in_use;
  uint16_t port;
  int head;
  int count;
  Datagram queue[kQueueDepth];
};

namespace {

UdpSocket g_sockets[kMaxSockets];
uint16_t g_next_ephemeral = kEphemeralFirst;

bool PortInUse(uint16_t port) {
  for (const UdpSocket& s : g_sockets) {
    if (s.in_use && s.port == port) {
      return true;
    }
  }
  return false;
}

uint32_t PseudoHeaderSum(const uint8_t src[4], const uint8_t dst[4],
                         size_t udp_len) {
  uint8_t ph[12];
  NetCopy(ph, src, 4);
  NetCopy(ph + 4, dst, 4);
  ph[8] = 0;
  ph[9] = kIpProtoUdp;
  NetPut16(ph + 10, static_cast<uint16_t>(udp_len));
  return NetChecksumAdd(0, ph, sizeof(ph));
}

void OnUdp(NetIf& /*netif*/, const uint8_t* src, const uint8_t* dst,
           const uint8_t* p, size_t len) {
  if (len < kUdpHeader) {
    return;
  }
  const size_t udp_len = NetGet16(p + 4);
  if (udp_len < kUdpHeader || udp_len > len) {
    return;
  }
  if (NetGet16(p + 6) != 0 &&
      NetChecksumFinish(NetChecksumAdd(PseudoHeaderSum(src, dst, udp_len), p,
                                       udp_len)) != 0) {
    return;
  }
  const uint16_t dst_port = NetGet16(p + 2);
  const size_t payload = udp_len - kUdpHeader;
  InterruptGuard guard;
  for (UdpSocket& s : g_sockets) {
    if (!s.in_use || s.port != dst_port) {
      continue;
    }
    if (s.count == kQueueDepth) {
      return;
    }
    Datagram& d = s.queue[(s.head + s.count) % kQueueDepth];
    NetCopy(d.src_ip, src, 4);
    d.src_port = NetGet16(p);
    d.len = static_cast<uint16_t>(payload);
    NetCopy(d.data, p + kUdpHeader, payload);
    ++s.count;
    return;
  }
}

}  // namespace

void InitializeUdp() { IpRegisterProtocol(kIpProtoUdp, OnUdp); }

UdpSocket* UdpOpen(uint16_t local_port) {
  InterruptGuard guard;
  if (local_port != 0 && PortInUse(local_port)) {
    return nullptr;
  }
  UdpSocket* socket = nullptr;
  for (UdpSocket& s : g_sockets) {
    if (!s.in_use) {
      socket = &s;
      break;
    }
  }
  if (socket == nullptr) {
    return nullptr;
  }
  if (local_port == 0) {
    do {
      local_port = g_next_ephemeral;
      g_next_ephemeral = g_next_ephemeral == 65535 ? kEphemeralFirst
                                                   : g_next_ephemeral + 1;
    } while (PortInUse(local_port));
  }
  socket->in_use = true;
  socket->port = local_port;
  socket->head = 0;
  socket->count = 0;
  return socket;
}

void UdpClose(UdpSocket* socket) {
  InterruptGuard guard;
  socket->in_use = false;
}

uint16_t UdpLocalPort(const UdpSocket* socket) { return socket->port; }

bool UdpSendTo(UdpSocket* socket, const uint8_t dst_ip[4], uint16_t dst_port,
               const uint8_t* data, size_t len) {
  if (len > kUdpMaxPayload) {
    return false;
  }
  uint8_t packet[kIpMaxPayload];
  const size_t udp_len = kUdpHeader + len;
  NetPut16(packet, socket->port);
  NetPut16(packet + 2, dst_port);
  NetPut16(packet + 4, static_cast<uint16_t>(udp_len));
  NetPut16(packet + 6, 0);
  NetCopy(packet + kUdpHeader, data, len);
  uint16_t sum = NetChecksumFinish(NetChecksumAdd(
      PseudoHeaderSum(IpConfig().ip, dst_ip, udp_len), packet, udp_len));
  NetPut16(packet + 6, sum == 0 ? 0xffff : sum);
  return IpSend(kIpProtoUdp, dst_ip, packet, udp_len);
}

int UdpRecvFrom(UdpSocket* socket, uint8_t* buf, size_t cap, uint8_t src_ip[4],
                uint16_t* src_port, uint32_t timeout_ms) {
  const uint32_t hz = TimerFrequency();
  const uint64_t start = TimerGetTicks();
  const uint64_t deadline =
      (static_cast<uint64_t>(timeout_ms) * hz + 999) / 1000;
  for (;;) {
    {
      InterruptGuard guard;
      if (socket->count > 0) {
        const Datagram& d = socket->queue[socket->head];
        const size_t n = d.len < cap ? d.len : cap;
        NetCopy(buf, d.data, n);
        NetCopy(src_ip, d.src_ip, 4);
        *src_port = d.src_port;
        socket->head = (socket->head + 1) % kQueueDepth;
        --socket->count;
        return static_cast<int>(n);
      }
    }
    if (TimerGetTicks() - start >= deadline) {
      return -1;
    }
    SleepTicks(1);
  }
}
