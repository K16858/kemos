#include "net/sntp.hpp"

#include "crypto/random.hpp"
#include "net/bytes.hpp"
#include "net/dns.hpp"
#include "net/ip.hpp"
#include "net/udp.hpp"

namespace {

constexpr uint16_t kNtpPort = 123;
constexpr size_t kPacketLen = 48;
constexpr uint32_t kTimeoutMs = 3000;
constexpr uint64_t kNtpToUnix = 2208988800ull;
constexpr uint64_t kEra1Start = 1ull << 32;
constexpr size_t kOriginOffset = 24;
constexpr size_t kTransmitOffset = 40;
constexpr uint8_t kLeapUnsynchronized = 3;
constexpr uint8_t kModeClient = 3;
constexpr uint8_t kModeServer = 4;
constexpr uint8_t kVersion = 4;

bool IsZero(const uint8_t ip[4]) {
  return (ip[0] | ip[1] | ip[2] | ip[3]) == 0;
}

}  // namespace

const char* SntpQuery(SntpResult& result) {
  const Ipv4Config config = IpConfig();
  if (!IsZero(config.ntp)) {
    NetCopy(result.server, config.ntp, 4);
  } else {
    DnsResult dns;
    const char* err = DnsResolve("pool.ntp.org", dns);
    if (err != nullptr) {
      return err;
    }
    NetCopy(result.server, dns.ip, 4);
  }

  uint8_t request[kPacketLen] = {};
  request[0] = kVersion << 3 | kModeClient;
  if (!RandomBytes(request + kTransmitOffset, 8)) {
    return "entropy pool not seeded";
  }
  UdpSocket* socket = UdpOpen(0);
  if (socket == nullptr) {
    return "no free UDP socket";
  }
  const char* err = nullptr;
  uint8_t response[kUdpMaxPayload];
  int n = -1;
  if (!UdpSendTo(socket, result.server, kNtpPort, request, kPacketLen)) {
    err = "send failed";
  } else {
    uint8_t src[4];
    uint16_t src_port;
    do {
      n = UdpRecvFrom(socket, response, sizeof(response), src, &src_port,
                      kTimeoutMs);
    } while (n >= 0 && !(NetEqual(src, result.server, 4) && src_port == kNtpPort &&
                         static_cast<size_t>(n) >= kPacketLen &&
                         NetEqual(response + kOriginOffset,
                                  request + kTransmitOffset, 8)));
    if (n < 0) {
      err = "no response";
    }
  }
  UdpClose(socket);
  if (err != nullptr) {
    return err;
  }
  if ((response[0] & 7) != kModeServer || response[0] >> 6 == kLeapUnsynchronized ||
      response[1] == 0) {
    return "server not synchronized";
  }
  uint64_t seconds = NetGet32(response + kTransmitOffset);
  if (seconds == 0) {
    return "invalid timestamp";
  }
  if (seconds < kNtpToUnix) {
    seconds += kEra1Start;
  }
  result.unix_seconds = seconds - kNtpToUnix;
  return nullptr;
}
