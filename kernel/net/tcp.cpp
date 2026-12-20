#include "net/tcp.hpp"

#include <cstring>

#include "cpu/interrupt_guard.hpp"
#include "crypto/random.hpp"
#include "interrupt/timer.hpp"
#include "net/bytes.hpp"
#include "net/ip.hpp"
#include "task/task.hpp"

namespace {

constexpr int kMaxConns = 8;
constexpr size_t kSendBuf = 16384;
constexpr size_t kRecvBuf = 32768;
constexpr size_t kTcpHeader = 20;
constexpr uint16_t kMss = 1460;
constexpr uint16_t kEphemeralFirst = 49152;
constexpr uint32_t kInitialRtoMs = 1000;
constexpr uint32_t kMinRtoMs = 200;
constexpr uint32_t kMaxRtoMs = 60000;
constexpr int kMaxRetries = 5;
constexpr uint32_t kTimeWaitMs = 2000;
constexpr uint32_t kFinWait2Ms = 5000;
constexpr int kDupAckThreshold = 3;
constexpr int kMaxOooRanges = 4;

constexpr uint8_t kFin = 0x01;
constexpr uint8_t kSyn = 0x02;
constexpr uint8_t kRst = 0x04;
constexpr uint8_t kPsh = 0x08;
constexpr uint8_t kAck = 0x10;

enum class State : uint8_t {
  kClosed,
  kSynSent,
  kEstablished,
  kFinWait1,
  kFinWait2,
  kClosing,
  kCloseWait,
  kLastAck,
  kTimeWait,
};

// Received bytes beyond rcv_nxt, [start, end) in sequence space. Their data
// already sits in rbuf at the position it will have once the gap is filled.
struct OooRange {
  uint32_t start;
  uint32_t end;
};

struct Conn {
  bool owned;
  State state;
  int error;
  uint16_t local_port;
  uint16_t remote_port;
  uint8_t remote_ip[4];
  uint16_t mss;
  uint32_t iss;
  uint32_t snd_una;
  uint32_t snd_nxt;
  uint32_t snd_wnd;
  uint32_t rcv_nxt;
  bool fin_wanted;
  bool fin_sent;
  bool peer_fin;
  int dup_acks;
  int retries;
  // RFC 6298。srttは8倍、rttvarは4倍のミリ秒で持つ
  bool rtt_valid;
  int32_t srtt;
  int32_t rttvar;
  uint32_t rto_ms;
  bool rtt_timing;
  uint32_t rtt_seq;
  uint64_t rtt_start;
  uint32_t snd_max;
  bool timer_armed;
  uint64_t deadline;
  size_t s_head;
  size_t s_len;
  size_t r_head;
  size_t r_len;
  int ooo_count;
  OooRange ooo[kMaxOooRanges];
  uint8_t sbuf[kSendBuf];
  uint8_t rbuf[kRecvBuf];
};

Conn g_conns[kMaxConns];
uint16_t g_next_port = kEphemeralFirst;

uint64_t MsToTicks(uint32_t ms) {
  return (static_cast<uint64_t>(ms) * TimerFrequency() + 999) / 1000;
}

bool NewIsn(uint32_t& isn) {
  uint8_t bytes[4];
  if (!RandomBytes(bytes, sizeof(bytes))) {
    return false;
  }
  isn = NetGet32(bytes);
  return true;
}

bool SeqLt(uint32_t a, uint32_t b) { return static_cast<int32_t>(a - b) < 0; }
bool SeqLe(uint32_t a, uint32_t b) { return static_cast<int32_t>(a - b) <= 0; }

void OooRemove(Conn& c, int index) {
  for (int i = index; i + 1 < c.ooo_count; ++i) {
    c.ooo[i] = c.ooo[i + 1];
  }
  --c.ooo_count;
}

// Stores a segment that starts after rcv_nxt inside the free part of rbuf.
// Dropped when it starts beyond the window or the range list is full.
void OooStore(Conn& c, uint32_t seq, const uint8_t* data, size_t len) {
  const size_t offset = seq - c.rcv_nxt;
  const size_t space = kRecvBuf - c.r_len;
  if (offset >= space) {
    return;
  }
  if (len > space - offset) {
    len = space - offset;
  }
  uint32_t start = seq;
  uint32_t end = seq + static_cast<uint32_t>(len);
  int merged = 0;
  int at = 0;
  for (int i = 0; i < c.ooo_count;) {
    const OooRange r = c.ooo[i];
    if (SeqLt(end, r.start)) {
      break;
    }
    if (SeqLt(r.end, start)) {
      ++at;
      ++i;
      continue;
    }
    if (SeqLt(r.start, start)) {
      start = r.start;
    }
    if (SeqLt(end, r.end)) {
      end = r.end;
    }
    OooRemove(c, i);
    ++merged;
  }
  if (merged == 0 && c.ooo_count == kMaxOooRanges) {
    return;
  }
  for (size_t i = 0; i < len; ++i) {
    c.rbuf[(c.r_head + c.r_len + offset + i) % kRecvBuf] = data[i];
  }
  for (int i = c.ooo_count; i > at; --i) {
    c.ooo[i] = c.ooo[i - 1];
  }
  c.ooo[at] = {start, end};
  ++c.ooo_count;
}

// Moves ranges that rcv_nxt has reached into the readable part of rbuf.
void OooDeliver(Conn& c) {
  while (c.ooo_count > 0 && SeqLe(c.ooo[0].start, c.rcv_nxt)) {
    if (SeqLt(c.rcv_nxt, c.ooo[0].end)) {
      const uint32_t n = c.ooo[0].end - c.rcv_nxt;
      c.r_len += n;
      c.rcv_nxt += n;
    }
    OooRemove(c, 0);
  }
}

uint32_t RecvFree(const Conn& c) {
  const size_t free_bytes = kRecvBuf - c.r_len;
  return free_bytes > 65535 ? 65535 : static_cast<uint32_t>(free_bytes);
}

bool Transmit(const uint8_t dst[4], uint16_t src_port, uint16_t dst_port,
              uint32_t seq, uint32_t ack, uint8_t flags, uint16_t window,
              bool mss_option, const uint8_t* data, size_t len,
              bool may_block) {
  uint8_t packet[kIpMaxPayload];
  const size_t header = kTcpHeader + (mss_option ? 4 : 0);
  NetPut16(packet, src_port);
  NetPut16(packet + 2, dst_port);
  NetPut32(packet + 4, seq);
  NetPut32(packet + 8, ack);
  packet[12] = static_cast<uint8_t>(header / 4 << 4);
  packet[13] = flags;
  NetPut16(packet + 14, window);
  NetPut16(packet + 16, 0);
  NetPut16(packet + 18, 0);
  if (mss_option) {
    packet[20] = 2;
    packet[21] = 4;
    NetPut16(packet + 22, kMss);
  }
  NetCopy(packet + header, data, len);
  const size_t total = header + len;
  uint8_t ph[12];
  NetCopy(ph, IpConfig().ip, 4);
  NetCopy(ph + 4, dst, 4);
  ph[8] = 0;
  ph[9] = kIpProtoTcp;
  NetPut16(ph + 10, static_cast<uint16_t>(total));
  NetPut16(packet + 16,
           NetChecksumFinish(NetChecksumAdd(
               NetChecksumAdd(0, ph, sizeof(ph)), packet, total)));
  return may_block ? IpSend(kIpProtoTcp, dst, packet, total)
                   : IpSendNoBlock(kIpProtoTcp, dst, packet, total);
}

void SendFlags(const Conn& c, uint32_t seq, uint8_t flags) {
  Transmit(c.remote_ip, c.local_port, c.remote_port, seq, c.rcv_nxt, flags,
           static_cast<uint16_t>(RecvFree(c)), false, nullptr, 0, false);
}

void SendAck(const Conn& c) { SendFlags(c, c.snd_nxt, kAck); }

uint32_t TicksToMs(uint64_t ticks) {
  return static_cast<uint32_t>(ticks * 1000 / TimerFrequency());
}

void StartRttTiming(Conn& c, uint32_t seq) {
  if (!c.rtt_timing) {
    c.rtt_timing = true;
    c.rtt_seq = seq;
    c.rtt_start = TimerGetTicks();
  }
}

void UpdateRto(Conn& c, uint32_t rtt_ms) {
  if (!c.rtt_valid) {
    c.srtt = static_cast<int32_t>(rtt_ms) * 8;
    c.rttvar = static_cast<int32_t>(rtt_ms) * 2;
    c.rtt_valid = true;
  } else {
    int32_t err = static_cast<int32_t>(rtt_ms) - (c.srtt >> 3);
    c.srtt += err;
    if (err < 0) {
      err = -err;
    }
    c.rttvar += err - (c.rttvar >> 2);
  }
  const int32_t granularity = static_cast<int32_t>(TicksToMs(1));
  const int32_t var = c.rttvar > granularity ? c.rttvar : granularity;
  uint32_t rto = static_cast<uint32_t>((c.srtt >> 3) + var);
  rto = rto < kMinRtoMs ? kMinRtoMs : rto;
  c.rto_ms = rto > kMaxRtoMs ? kMaxRtoMs : rto;
}

// 再送したセグメントのRTTは測らない(Karn)
void SampleRtt(Conn& c, uint32_t ack) {
  if (c.rtt_timing && SeqLe(c.rtt_seq, ack)) {
    UpdateRto(c, TicksToMs(TimerGetTicks() - c.rtt_start));
    c.rtt_timing = false;
  }
}

void Arm(Conn& c) {
  uint32_t ms = c.rto_ms << (c.retries < 6 ? c.retries : 6);
  ms = ms > kMaxRtoMs ? kMaxRtoMs : ms;
  c.deadline = TimerGetTicks() + MsToTicks(ms);
  c.timer_armed = true;
}

void Abort(Conn& c, int error) {
  c.state = State::kClosed;
  c.error = error;
  c.timer_armed = false;
}

// Sends as much queued data (and finally the FIN) as the peer's window allows.
void Output(Conn& c) {
  if (c.state != State::kEstablished && c.state != State::kCloseWait &&
      c.state != State::kFinWait1 && c.state != State::kLastAck &&
      c.state != State::kClosing) {
    return;
  }
  size_t data_flight = c.snd_nxt - c.snd_una - (c.fin_sent ? 1 : 0);
  for (;;) {
    const uint32_t flight = c.snd_nxt - c.snd_una;
    const size_t pending = c.s_len - data_flight;
    uint32_t room = c.snd_wnd > flight ? c.snd_wnd - flight : 0;
    if (pending == 0) {
      break;
    }
    size_t n = pending < c.mss ? pending : c.mss;
    if (room == 0 && c.snd_wnd == 0 && data_flight == 0) {
      n = 1;
    } else if (n > room) {
      n = room;
    }
    if (n == 0) {
      break;
    }
    uint8_t seg[kMss];
    for (size_t i = 0; i < n; ++i) {
      seg[i] = c.sbuf[(c.s_head + data_flight + i) % kSendBuf];
    }
    Transmit(c.remote_ip, c.local_port, c.remote_port, c.snd_nxt, c.rcv_nxt,
             kAck | kPsh, static_cast<uint16_t>(RecvFree(c)), false, seg, n,
             false);
    if (!SeqLt(c.snd_nxt, c.snd_max)) {
      StartRttTiming(c, c.snd_nxt + static_cast<uint32_t>(n));
    }
    c.snd_nxt += static_cast<uint32_t>(n);
    if (SeqLt(c.snd_max, c.snd_nxt)) {
      c.snd_max = c.snd_nxt;
    }
    data_flight += n;
    if (!c.timer_armed) {
      Arm(c);
    }
    if (c.snd_wnd == 0) {
      break;
    }
  }
  if (c.fin_wanted && !c.fin_sent && data_flight == c.s_len) {
    SendFlags(c, c.snd_nxt, kFin | kAck);
    c.fin_sent = true;
    ++c.snd_nxt;
    if (c.state == State::kEstablished) {
      c.state = State::kFinWait1;
    } else if (c.state == State::kCloseWait) {
      c.state = State::kLastAck;
    }
    if (!c.timer_armed) {
      Arm(c);
    }
  }
}

void StartTimeWait(Conn& c) {
  c.state = State::kTimeWait;
  c.deadline = TimerGetTicks() + MsToTicks(kTimeWaitMs);
  c.timer_armed = true;
}

Conn* Find(const uint8_t ip[4], uint16_t remote_port, uint16_t local_port) {
  for (Conn& c : g_conns) {
    if ((c.owned || c.state != State::kClosed) && c.local_port == local_port &&
        c.remote_port == remote_port && NetEqual(c.remote_ip, ip, 4)) {
      return &c;
    }
  }
  return nullptr;
}

void SendReset(const uint8_t src[4], const uint8_t* p, size_t seg_len) {
  if (p[13] & kRst) {
    return;
  }
  const uint16_t dst_port = NetGet16(p);
  const uint16_t src_port = NetGet16(p + 2);
  if (p[13] & kAck) {
    Transmit(src, src_port, dst_port, NetGet32(p + 8), 0, kRst, 0, false,
             nullptr, 0, false);
  } else {
    Transmit(src, src_port, dst_port, 0,
             NetGet32(p + 4) + static_cast<uint32_t>(seg_len), kRst | kAck, 0,
             false, nullptr, 0, false);
  }
}

void HandleAck(Conn& c, uint32_t ack, uint32_t window, bool pure) {
  c.snd_wnd = window;
  if (SeqLt(c.snd_nxt, ack)) {
    SendAck(c);
    return;
  }
  if (SeqLe(ack, c.snd_una)) {
    if (pure && ack == c.snd_una && c.snd_nxt != c.snd_una &&
        ++c.dup_acks == kDupAckThreshold) {
      c.snd_nxt = c.snd_una;
      c.fin_sent = false;
      c.rtt_timing = false;
    }
    return;
  }
  uint32_t acked = ack - c.snd_una;
  const bool fin_acked = c.fin_sent && ack == c.snd_nxt;
  if (fin_acked) {
    --acked;
  }
  c.s_head = (c.s_head + acked) % kSendBuf;
  c.s_len -= acked;
  SampleRtt(c, ack);
  c.snd_una = ack;
  c.dup_acks = 0;
  c.retries = 0;
  if (c.snd_una == c.snd_nxt) {
    c.timer_armed = false;
  } else {
    Arm(c);
  }
  if (fin_acked) {
    if (c.state == State::kFinWait1) {
      c.state = State::kFinWait2;
      c.deadline = TimerGetTicks() + MsToTicks(kFinWait2Ms);
      c.timer_armed = true;
    } else if (c.state == State::kClosing) {
      StartTimeWait(c);
    } else if (c.state == State::kLastAck) {
      Abort(c, 0);
    }
  }
}

void OnSynSent(Conn& c, const uint8_t* p) {
  const uint8_t flags = p[13];
  if ((flags & kAck) && NetGet32(p + 8) != c.iss + 1) {
    return;
  }
  if (flags & kRst) {
    if (flags & kAck) {
      Abort(c, kTcpErrReset);
    }
    return;
  }
  if (!(flags & kSyn) || !(flags & kAck)) {
    return;
  }
  const size_t header = static_cast<size_t>(p[12] >> 4) * 4;
  for (size_t i = kTcpHeader; i + 1 < header;) {
    const uint8_t kind = p[i];
    if (kind == 0) {
      break;
    }
    if (kind == 1) {
      ++i;
      continue;
    }
    if (p[i + 1] < 2 || i + p[i + 1] > header) {
      break;
    }
    if (kind == 2 && p[i + 1] == 4) {
      const uint16_t peer_mss = NetGet16(p + i + 2);
      if (peer_mss < c.mss) {
        c.mss = peer_mss;
      }
    }
    i += p[i + 1];
  }
  if (c.retries == 0) {
    UpdateRto(c, TicksToMs(TimerGetTicks() - c.rtt_start));
  }
  c.rcv_nxt = NetGet32(p + 4) + 1;
  c.snd_una = c.iss + 1;
  c.snd_max = c.snd_una;
  c.snd_wnd = NetGet16(p + 14);
  c.state = State::kEstablished;
  c.timer_armed = false;
  c.retries = 0;
  SendAck(c);
}

void OnTcp(NetIf& /*netif*/, const uint8_t* src, const uint8_t* dst,
           const uint8_t* p, size_t len) {
  if (len < kTcpHeader) {
    return;
  }
  const size_t header = static_cast<size_t>(p[12] >> 4) * 4;
  if (header < kTcpHeader || header > len) {
    return;
  }
  uint8_t ph[12];
  NetCopy(ph, src, 4);
  NetCopy(ph + 4, dst, 4);
  ph[8] = 0;
  ph[9] = kIpProtoTcp;
  NetPut16(ph + 10, static_cast<uint16_t>(len));
  if (NetChecksumFinish(NetChecksumAdd(NetChecksumAdd(0, ph, sizeof(ph)), p,
                                       len)) != 0) {
    return;
  }
  const uint8_t flags = p[13];
  const uint32_t seq = NetGet32(p + 4);
  const uint8_t* data = p + header;
  size_t data_len = len - header;
  const size_t seg_len =
      data_len + ((flags & kSyn) ? 1 : 0) + ((flags & kFin) ? 1 : 0);

  InterruptGuard guard;
  Conn* conn = Find(src, NetGet16(p), NetGet16(p + 2));
  if (conn == nullptr) {
    SendReset(src, p, seg_len);
    return;
  }
  Conn& c = *conn;
  if (c.state == State::kClosed) {
    return;
  }
  if (c.state == State::kSynSent) {
    OnSynSent(c, p);
    return;
  }
  if (flags & kRst) {
    if (seq == c.rcv_nxt) {
      Abort(c, c.state == State::kTimeWait ? 0 : kTcpErrReset);
    }
    return;
  }
  if (flags & kSyn) {
    return;
  }
  if (!(flags & kAck)) {
    return;
  }
  const uint32_t ack = NetGet32(p + 8);
  HandleAck(c, ack, NetGet16(p + 14), seg_len == 0);
  if (c.state == State::kClosed) {
    return;
  }

  const bool accepts_data = c.state == State::kEstablished ||
                            c.state == State::kFinWait1 ||
                            c.state == State::kFinWait2;
  if (accepts_data && seg_len > 0) {
    if (SeqLt(seq, c.rcv_nxt)) {
      const uint32_t skip = c.rcv_nxt - seq;
      if (skip >= seg_len) {
        SendAck(c);
        return;
      }
      data += skip;
      data_len -= skip;
    }
    if (SeqLt(c.rcv_nxt, seq)) {
      if (c.owned && data_len > 0) {
        OooStore(c, seq, data, data_len);
      }
    } else {
      size_t take = data_len;
      if (c.owned) {
        const size_t space = kRecvBuf - c.r_len;
        if (take > space) {
          take = space;
        }
        for (size_t i = 0; i < take; ++i) {
          c.rbuf[(c.r_head + c.r_len + i) % kRecvBuf] = data[i];
        }
        c.r_len += take;
      }
      c.rcv_nxt += static_cast<uint32_t>(take);
      if (c.owned) {
        OooDeliver(c);
      }
      if ((flags & kFin) && take == data_len && !c.peer_fin) {
        c.peer_fin = true;
        ++c.rcv_nxt;
        if (c.state == State::kEstablished) {
          c.state = State::kCloseWait;
        } else if (c.state == State::kFinWait1) {
          c.state = State::kClosing;
        } else {
          StartTimeWait(c);
        }
      }
    }
  }
  if (seg_len > 0) {
    SendAck(c);
  }
  Output(c);
}

Conn* Lookup(int handle) {
  if (handle < 0 || handle >= kMaxConns || !g_conns[handle].owned) {
    return nullptr;
  }
  return &g_conns[handle];
}

}  // namespace

void InitializeTcp() { IpRegisterProtocol(kIpProtoTcp, OnTcp); }

void TcpPoll() {
  InterruptGuard guard;
  const uint64_t now = TimerGetTicks();
  for (Conn& c : g_conns) {
    if (!c.timer_armed || now < c.deadline) {
      continue;
    }
    if (c.state == State::kTimeWait || c.state == State::kFinWait2) {
      Abort(c, 0);
      continue;
    }
    if (++c.retries > kMaxRetries) {
      Abort(c, kTcpErrTimeout);
      continue;
    }
    if (c.state == State::kSynSent) {
      Transmit(c.remote_ip, c.local_port, c.remote_port, c.iss, 0, kSyn, 65535,
               true, nullptr, 0, false);
      Arm(c);
      continue;
    }
    c.snd_nxt = c.snd_una;
    c.fin_sent = false;
    c.rtt_timing = false;
    c.timer_armed = false;
    Output(c);
  }
}

int TcpConnect(const uint8_t ip[4], uint16_t port, uint32_t timeout_ms) {
  uint32_t iss;
  if (!NewIsn(iss)) {
    return kTcpErrNoEntropy;
  }
  int handle = -1;
  {
    InterruptGuard guard;
    for (int i = 0; i < kMaxConns; ++i) {
      if (!g_conns[i].owned && g_conns[i].state == State::kClosed) {
        handle = i;
        break;
      }
    }
    if (handle < 0) {
      return kTcpErrNoResource;
    }
    Conn& c = g_conns[handle];
    uint16_t local;
    bool taken;
    do {
      local = g_next_port;
      g_next_port = g_next_port == 65535 ? kEphemeralFirst : g_next_port + 1;
      taken = false;
      for (const Conn& o : g_conns) {
        taken |= (o.owned || o.state != State::kClosed) && o.local_port == local;
      }
    } while (taken);
    memset(&c, 0, sizeof(c));
    c.owned = true;
    c.state = State::kSynSent;
    c.local_port = local;
    c.remote_port = port;
    NetCopy(c.remote_ip, ip, 4);
    c.mss = kMss;
    c.iss = iss;
    c.snd_una = c.iss;
    c.snd_nxt = c.iss + 1;
    c.rto_ms = kInitialRtoMs;
    c.rtt_start = TimerGetTicks();
    Arm(c);
  }
  Conn& c = g_conns[handle];
  if (!Transmit(ip, c.local_port, port, c.iss, 0, kSyn, 65535, true, nullptr, 0,
                true)) {
    InterruptGuard guard;
    c.owned = false;
    Abort(c, kTcpErrUnreachable);
    return kTcpErrUnreachable;
  }
  const uint64_t deadline = TimerGetTicks() + MsToTicks(timeout_ms);
  for (;;) {
    {
      InterruptGuard guard;
      if (c.state == State::kEstablished) {
        return handle;
      }
      if (c.state == State::kClosed) {
        c.owned = false;
        return c.error;
      }
      if (TimerGetTicks() >= deadline) {
        c.owned = false;
        Abort(c, kTcpErrTimeout);
        return kTcpErrTimeout;
      }
    }
    SleepTicks(1);
  }
}

int TcpSend(int handle, const uint8_t* buf, size_t len) {
  Conn* c = Lookup(handle);
  if (c == nullptr) {
    return kTcpErrBadHandle;
  }
  size_t done = 0;
  while (done < len) {
    {
      InterruptGuard guard;
      if (c->state != State::kEstablished && c->state != State::kCloseWait) {
        return c->error != 0 ? c->error : kTcpErrClosed;
      }
      if (c->fin_wanted) {
        return kTcpErrClosed;
      }
      size_t n = kSendBuf - c->s_len;
      if (n > len - done) {
        n = len - done;
      }
      for (size_t i = 0; i < n; ++i) {
        c->sbuf[(c->s_head + c->s_len + i) % kSendBuf] = buf[done + i];
      }
      c->s_len += n;
      done += n;
      Output(*c);
      if (n > 0) {
        continue;
      }
    }
    SleepTicks(1);
  }
  return static_cast<int>(len);
}

int TcpRecv(int handle, uint8_t* buf, size_t max, uint32_t timeout_ms) {
  Conn* c = Lookup(handle);
  if (c == nullptr) {
    return kTcpErrBadHandle;
  }
  const uint64_t deadline = TimerGetTicks() + MsToTicks(timeout_ms);
  for (;;) {
    {
      InterruptGuard guard;
      if (c->r_len > 0) {
        const uint32_t before = RecvFree(*c);
        size_t n = c->r_len < max ? c->r_len : max;
        for (size_t i = 0; i < n; ++i) {
          buf[i] = c->rbuf[(c->r_head + i) % kRecvBuf];
        }
        c->r_head = (c->r_head + n) % kRecvBuf;
        c->r_len -= n;
        if (before < c->mss && RecvFree(*c) >= c->mss) {
          SendAck(*c);
        }
        return static_cast<int>(n);
      }
      if (c->peer_fin) {
        return 0;
      }
      if (c->state == State::kClosed) {
        return c->error != 0 ? c->error : 0;
      }
      if (TimerGetTicks() >= deadline) {
        return kTcpErrTimeout;
      }
    }
    SleepTicks(1);
  }
}

void TcpClose(int handle) {
  Conn* c = Lookup(handle);
  if (c == nullptr) {
    return;
  }
  InterruptGuard guard;
  c->owned = false;
  c->r_len = 0;
  if (c->state == State::kSynSent) {
    Abort(*c, 0);
    return;
  }
  c->fin_wanted = true;
  Output(*c);
}

const char* TcpErrorName(int error) {
  switch (error) {
    case kTcpErrTimeout:
      return "timed out";
    case kTcpErrReset:
      return "connection reset or refused";
    case kTcpErrNoResource:
      return "no free connection";
    case kTcpErrClosed:
      return "connection closed";
    case kTcpErrUnreachable:
      return "host unreachable (ARP failed)";
    case kTcpErrNoEntropy:
      return "entropy pool not seeded";
    default:
      return "bad handle";
  }
}
