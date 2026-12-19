#pragma once

#include <cstddef>
#include <cstdint>

constexpr int kMaxNetIfs = 4;
constexpr size_t kEthMaxFrame = 1514;

struct NetIfStats {
  uint64_t rx_frames;
  uint64_t rx_bytes;
  uint64_t rx_dropped;
  uint64_t tx_frames;
  uint64_t tx_bytes;
  uint64_t tx_errors;
};

struct NetIf;

struct NetIfOps {
  // Sends one Ethernet frame (without FCS). Returns false if it was not queued.
  bool (*send)(NetIf& netif, const void* frame, size_t len);
  // Drains received frames into NetIfReceive().
  void (*poll)(NetIf& netif);
  bool (*link_up)(NetIf& netif);
};

struct NetIf {
  char name[8];
  uint8_t mac[6];
  const NetIfOps* ops;
  void* priv;
  NetIfStats stats;
};

using NetRxHandler = void (*)(NetIf& netif, const uint8_t* frame, size_t len);

// Registers `netif` (the registry stores the pointer). Returns false if full.
bool NetIfRegister(NetIf* netif);
int NetIfCount();
NetIf& NetIfAt(int index);

bool NetIfSend(NetIf& netif, const void* frame, size_t len);
void NetIfPoll();

// A single receive handler, called for every frame accepted by a driver.
void NetIfSetRxHandler(NetRxHandler handler);
// Called by drivers: counts the frame and passes it to the handler.
void NetIfReceive(NetIf& netif, const uint8_t* frame, size_t len);
