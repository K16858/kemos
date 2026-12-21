#include "net/unic.hpp"

#include <cstring>

#include "cpu/interrupt_guard.hpp"
#include "interrupt/timer.hpp"
#include "lib/config.hpp"
#include "net/netif.hpp"
#include "shell/printk.hpp"
#include "task/task.hpp"

namespace {

constexpr int kRxSlots = 64;
constexpr int kTxSlots = 32;

template <int N>
struct Ring {
  uint8_t frames[N][kEthMaxFrame];
  uint16_t lens[N];
  volatile uint32_t head;
  volatile uint32_t tail;
};

Ring<kRxSlots> g_rx;
Ring<kTxSlots> g_tx;
NetIf g_netif;
const void* g_owner;
bool g_link;
Task* g_waiter;
WaitQueue g_link_wait;
bool g_registered;

bool Send(NetIf& /*netif*/, const void* frame, size_t len) {
  InterruptGuard guard;
  if (g_owner == nullptr || g_tx.head - g_tx.tail == kTxSlots) {
    return false;
  }
  const uint32_t slot = g_tx.head % kTxSlots;
  memcpy(g_tx.frames[slot], frame, len);
  g_tx.lens[slot] = static_cast<uint16_t>(len);
  g_tx.head = g_tx.head + 1;
  if (g_waiter != nullptr) {
    Wake(g_waiter);
  }
  return true;
}

void Poll(NetIf& netif) {
  while (g_rx.tail != g_rx.head) {
    const uint32_t slot = g_rx.tail % kRxSlots;
    NetIfReceive(netif, g_rx.frames[slot], g_rx.lens[slot]);
    g_rx.tail = g_rx.tail + 1;
  }
}

bool LinkUp(NetIf& /*netif*/) { return g_owner != nullptr && g_link; }

const NetIfOps kOps = {Send, Poll, LinkUp};

}  // namespace

bool UnicConfigured() {
  char value[8];
  const ConfigStatus status = ConfigGet("nic_driver", value, sizeof(value));
  if (status == ConfigStatus::kOk) {
    return strcmp(value, "user") == 0;
  }
  if (status != ConfigStatus::kMissing && status != ConfigStatus::kNoFile) {
    printk("nic_driver: %s\n", ConfigStatusMessage(status));
  }
  return false;
}

bool UnicAttach(const void* owner, const uint8_t mac[6]) {
  InterruptGuard guard;
  if (g_owner != nullptr) {
    return false;
  }
  if (!g_registered) {
    strcpy(g_netif.name, "eth0");
    g_netif.ops = &kOps;
    if (!NetIfRegister(&g_netif)) {
      return false;
    }
    g_registered = true;
  }
  memcpy(g_netif.mac, mac, 6);
  g_rx.head = g_rx.tail = 0;
  g_tx.head = g_tx.tail = 0;
  g_link = false;
  g_owner = owner;
  return true;
}

void UnicDetach(const void* owner) {
  InterruptGuard guard;
  if (g_owner == owner) {
    g_owner = nullptr;
  }
}

void UnicSetLink(const void* owner, bool up) {
  InterruptGuard guard;
  if (g_owner == owner) {
    g_link = up;
    if (up) {
      g_link_wait.WakeAll();
    }
  }
}

void UnicWaitLinkUp() {
  InterruptGuard guard;
  while (g_owner == nullptr || !g_link) {
    g_link_wait.Wait(false);
  }
}

uint8_t* UnicRxReserve(const void* owner) {
  if (g_owner != owner || g_rx.head - g_rx.tail == kRxSlots) {
    return nullptr;
  }
  return g_rx.frames[g_rx.head % kRxSlots];
}

void UnicRxCommit(const void* owner, size_t len) {
  if (g_owner == owner) {
    g_rx.lens[g_rx.head % kRxSlots] = static_cast<uint16_t>(len);
    g_rx.head = g_rx.head + 1;
  }
}

bool UnicTxPeek(const void* owner, const uint8_t** frame, size_t* len) {
  if (g_owner != owner || g_tx.head == g_tx.tail) {
    return false;
  }
  const uint32_t slot = g_tx.tail % kTxSlots;
  *frame = g_tx.frames[slot];
  *len = g_tx.lens[slot];
  return true;
}

void UnicTxPop(const void* owner) {
  if (g_owner == owner) {
    g_tx.tail = g_tx.tail + 1;
  }
}

bool UnicTxWait(const void* owner, uint64_t timeout_ms) {
  InterruptGuard guard;
  if (g_owner == owner && g_tx.head == g_tx.tail && timeout_ms > 0) {
    g_waiter = TaskCurrent();
    SleepTicks((timeout_ms * TimerFrequency() + 999) / 1000);
    g_waiter = nullptr;
  }
  return g_tx.head != g_tx.tail;
}
