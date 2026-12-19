#include "net/netif.hpp"

namespace {

NetIf* g_netifs[kMaxNetIfs];
int g_count = 0;
NetRxHandler g_rx_handler = nullptr;

}  // namespace

bool NetIfRegister(NetIf* netif) {
  if (g_count >= kMaxNetIfs) {
    return false;
  }
  g_netifs[g_count++] = netif;
  return true;
}

int NetIfCount() { return g_count; }

NetIf& NetIfAt(int index) { return *g_netifs[index]; }

bool NetIfSend(NetIf& netif, const void* frame, size_t len) {
  if (len > kEthMaxFrame || !netif.ops->send(netif, frame, len)) {
    ++netif.stats.tx_errors;
    return false;
  }
  ++netif.stats.tx_frames;
  netif.stats.tx_bytes += len;
  return true;
}

void NetIfPoll() {
  for (int i = 0; i < g_count; ++i) {
    g_netifs[i]->ops->poll(*g_netifs[i]);
  }
}

void NetIfSetRxHandler(NetRxHandler handler) { g_rx_handler = handler; }

void NetIfReceive(NetIf& netif, const uint8_t* frame, size_t len) {
  ++netif.stats.rx_frames;
  netif.stats.rx_bytes += len;
  if (g_rx_handler != nullptr) {
    g_rx_handler(netif, frame, len);
  }
}
