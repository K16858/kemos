#include "net/arp.hpp"
#include "net/bytes.hpp"
#include "net/icmp.hpp"
#include "net/ip.hpp"
#include "net/net.hpp"
#include "net/tcp.hpp"
#include "net/udp.hpp"

namespace {

constexpr uint16_t kEtherTypeArp = 0x0806;
constexpr uint16_t kEtherTypeIpv4 = 0x0800;
constexpr size_t kEthHeader = 14;

void OnFrame(NetIf& netif, const uint8_t* frame, size_t len) {
  if (len < kEthHeader) {
    return;
  }
  const uint8_t* payload = frame + kEthHeader;
  const size_t payload_len = len - kEthHeader;
  switch (NetGet16(frame + 12)) {
    case kEtherTypeArp:
      ArpReceive(netif, payload, payload_len);
      break;
    case kEtherTypeIpv4:
      IpReceive(netif, payload, payload_len);
      break;
    default:
      break;
  }
}

}  // namespace

void InitializeNet() {
  NetIfSetRxHandler(OnFrame);
  InitializeIcmp();
  InitializeUdp();
  InitializeTcp();
}
