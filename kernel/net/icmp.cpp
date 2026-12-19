#include "net/icmp.hpp"

#include "cpu/interrupt_guard.hpp"
#include "interrupt/timer.hpp"
#include "net/bytes.hpp"
#include "net/ip.hpp"
#include "task/task.hpp"

namespace {

constexpr uint8_t kTypeEchoReply = 0;
constexpr uint8_t kTypeEchoRequest = 8;
constexpr size_t kIcmpHeader = 8;
constexpr size_t kPingPayload = 32;
constexpr uint16_t kPingId = 0x4b45;

struct PendingEcho {
  bool active;
  bool done;
  uint16_t seq;
  uint64_t reply_tick;
};

PendingEcho g_pending;

void Finalize(uint8_t* msg, size_t len) {
  NetPut16(msg + 2, 0);
  NetPut16(msg + 2, NetChecksumFinish(NetChecksumAdd(0, msg, len)));
}

void OnIcmp(NetIf& /*netif*/, const uint8_t* src, const uint8_t* /*dst*/,
            const uint8_t* p, size_t len) {
  if (len < kIcmpHeader || NetChecksumFinish(NetChecksumAdd(0, p, len)) != 0) {
    return;
  }
  if (p[0] == kTypeEchoRequest) {
    uint8_t reply[kIpMaxPayload];
    if (len > sizeof(reply)) {
      return;
    }
    NetCopy(reply, p, len);
    reply[0] = kTypeEchoReply;
    Finalize(reply, len);
    IpSendNoBlock(kIpProtoIcmp, src, reply, len);
  } else if (p[0] == kTypeEchoReply && NetGet16(p + 4) == kPingId) {
    InterruptGuard guard;
    if (g_pending.active && NetGet16(p + 6) == g_pending.seq) {
      g_pending.reply_tick = TimerGetTicks();
      g_pending.done = true;
    }
  }
}

}  // namespace

void InitializeIcmp() { IpRegisterProtocol(kIpProtoIcmp, OnIcmp); }

PingResult IcmpEcho(const uint8_t dst[4], uint16_t seq, uint32_t timeout_ms,
                    uint32_t* rtt_ms) {
  uint8_t msg[kIcmpHeader + kPingPayload];
  msg[0] = kTypeEchoRequest;
  msg[1] = 0;
  NetPut16(msg + 4, kPingId);
  NetPut16(msg + 6, seq);
  for (size_t i = 0; i < kPingPayload; ++i) {
    msg[kIcmpHeader + i] = static_cast<uint8_t>('a' + i % 26);
  }
  Finalize(msg, sizeof(msg));

  const uint32_t hz = TimerFrequency();
  const uint64_t deadline_ticks =
      (static_cast<uint64_t>(timeout_ms) * hz + 999) / 1000;
  {
    InterruptGuard guard;
    g_pending = {true, false, seq, 0};
  }
  PingResult result = PingResult::kTimeout;
  if (!IpSend(kIpProtoIcmp, dst, msg, sizeof(msg))) {
    result = PingResult::kSendFailed;
  } else {
    const uint64_t start = TimerGetTicks();
    while (TimerGetTicks() - start < deadline_ticks) {
      PendingEcho snapshot;
      {
        InterruptGuard guard;
        snapshot = g_pending;
      }
      if (snapshot.done) {
        const uint64_t elapsed =
            snapshot.reply_tick > start ? snapshot.reply_tick - start : 0;
        *rtt_ms = static_cast<uint32_t>(elapsed * 1000 / hz);
        result = PingResult::kReply;
        break;
      }
      SleepTicks(1);
    }
  }
  InterruptGuard guard;
  g_pending.active = false;
  return result;
}
