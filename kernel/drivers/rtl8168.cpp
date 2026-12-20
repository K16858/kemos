#include "drivers/rtl8168.hpp"

#include "memory/frame.hpp"
#include "memory/memory.hpp"
#include "memory/paging.hpp"
#include "net/netif.hpp"
#include "pci/pci.hpp"
#include "shell/printk.hpp"

namespace {

constexpr uint16_t kVendorRealtek = 0x10ec;
constexpr uint16_t kDeviceRtl8168 = 0x8168;

constexpr uint32_t kRegIdr0 = 0x00;
constexpr uint32_t kRegTnpds = 0x20;
constexpr uint32_t kRegCr = 0x37;
constexpr uint32_t kRegTxPoll = 0x38;
constexpr uint32_t kRegImr = 0x3c;
constexpr uint32_t kRegIsr = 0x3e;
constexpr uint32_t kRegTcr = 0x40;
constexpr uint32_t kRegRcr = 0x44;
constexpr uint32_t kReg9346Cr = 0x50;
constexpr uint32_t kRegPhyar = 0x60;
constexpr uint32_t kRegPhyStatus = 0x6c;
constexpr uint32_t kRegRms = 0xda;
constexpr uint32_t kRegCpCmd = 0xe0;
constexpr uint32_t kRegRdsar = 0xe4;
constexpr uint32_t kRegMtps = 0xec;

constexpr uint8_t kCrRst = 1u << 4;
constexpr uint8_t kCrRe = 1u << 3;
constexpr uint8_t kCrTe = 1u << 2;
constexpr uint8_t kTxPollNpq = 1u << 6;
constexpr uint8_t k9346Unlock = 0xc0;
constexpr uint8_t k9346Lock = 0x00;
constexpr uint8_t kPhyStatusLink = 1u << 1;

constexpr uint32_t kTcrXidMask = 0x7cf00000;
constexpr uint32_t kTcrIfg = 3u << 24;
constexpr uint32_t kTcrMxdmaUnlimited = 7u << 8;
constexpr uint32_t kRcrAcceptPhys = 1u << 1;
constexpr uint32_t kRcrAcceptBroadcast = 1u << 3;
constexpr uint32_t kRcrRxFifoNoThresh = 7u << 13;
constexpr uint32_t kRcrMxdmaUnlimited = 7u << 8;

constexpr uint16_t kCpCmdPciDac = 1u << 4;
constexpr uint16_t kCpCmdRxChkSum = 1u << 5;
constexpr uint16_t kCpCmdRxVlan = 1u << 6;
constexpr uint8_t kMtpsMax = 0x3b;

constexpr uint32_t kPhyarFlag = 1u << 31;
constexpr uint32_t kPhyBmcr = 0;
constexpr uint16_t kBmcrPowerDown = 1u << 11;
constexpr uint16_t kBmcrAutoNeg = 1u << 12;
constexpr uint16_t kBmcrRestartAutoNeg = 1u << 9;

constexpr uint32_t kDescOwn = 1u << 31;
constexpr uint32_t kDescEor = 1u << 30;
constexpr uint32_t kDescFs = 1u << 29;
constexpr uint32_t kDescLs = 1u << 28;
constexpr uint32_t kRxErrorSummary = 1u << 21;
constexpr uint32_t kRxLengthMask = 0x3fff;
constexpr size_t kFcsLen = 4;
constexpr size_t kMinFrame = 60;

constexpr int kRxCount = 64;
constexpr int kTxCount = 16;
constexpr size_t kBufSize = 2048;
constexpr int kBufsPerPage = kPageSize / kBufSize;
constexpr int kSpin = 1000000;

struct Desc {
  uint32_t opts1;
  uint32_t opts2;
  uint64_t addr;
};

static_assert(sizeof(Desc) == 16);
static_assert(kRxCount * sizeof(Desc) <= kPageSize);
static_assert(kTxCount * sizeof(Desc) <= kPageSize);

struct Rtl8168 {
  volatile uint8_t* regs;
  volatile Desc* rx;
  volatile Desc* tx;
  uint8_t* rx_buf[kRxCount];
  uint8_t* tx_buf[kTxCount];
  uint32_t rx_next;
  uint32_t tx_tail;
};

Rtl8168 g_nic;
NetIf g_netif;

uint8_t Read8(uint32_t reg) { return g_nic.regs[reg]; }
uint16_t Read16(uint32_t reg) {
  return *reinterpret_cast<volatile uint16_t*>(g_nic.regs + reg);
}
uint32_t Read32(uint32_t reg) {
  return *reinterpret_cast<volatile uint32_t*>(g_nic.regs + reg);
}
void Write8(uint32_t reg, uint8_t v) { g_nic.regs[reg] = v; }
void Write16(uint32_t reg, uint16_t v) {
  *reinterpret_cast<volatile uint16_t*>(g_nic.regs + reg) = v;
}
void Write32(uint32_t reg, uint32_t v) {
  *reinterpret_cast<volatile uint32_t*>(g_nic.regs + reg) = v;
}

bool Reset() {
  Write16(kRegImr, 0);
  Write8(kRegCr, kCrRst);
  for (int i = 0; i < kSpin; ++i) {
    if ((Read8(kRegCr) & kCrRst) == 0) {
      return true;
    }
  }
  return false;
}

bool PhyRead(uint32_t reg, uint16_t* value) {
  Write32(kRegPhyar, reg << 16);
  for (int i = 0; i < kSpin; ++i) {
    const uint32_t v = Read32(kRegPhyar);
    if (v & kPhyarFlag) {
      *value = static_cast<uint16_t>(v);
      return true;
    }
  }
  return false;
}

bool PhyWrite(uint32_t reg, uint16_t value) {
  Write32(kRegPhyar, kPhyarFlag | (reg << 16) | value);
  for (int i = 0; i < kSpin; ++i) {
    if ((Read32(kRegPhyar) & kPhyarFlag) == 0) {
      return true;
    }
  }
  return false;
}

// Allocates `count` 2 KiB DMA buffers; stores the CPU pointers in `bufs` and
// the physical addresses in `phys`.
bool AllocBuffers(int count, uint8_t** bufs, uint64_t* phys) {
  for (int i = 0; i < count; i += kBufsPerPage) {
    const uint64_t page = AllocPage();
    if (page == 0) {
      return false;
    }
    for (int j = 0; j < kBufsPerPage && i + j < count; ++j) {
      phys[i + j] = page + j * kBufSize;
      bufs[i + j] = static_cast<uint8_t*>(PhysToVirt(phys[i + j]));
    }
  }
  return true;
}

uint64_t AllocRing() {
  const uint64_t page = AllocPage();
  if (page != 0) {
    volatile uint64_t* p = static_cast<volatile uint64_t*>(PhysToVirt(page));
    for (size_t i = 0; i < kPageSize / sizeof(uint64_t); ++i) {
      p[i] = 0;
    }
  }
  return page;
}

bool SetupRings() {
  const uint64_t rx_ring = AllocRing();
  const uint64_t tx_ring = AllocRing();
  if (rx_ring == 0 || tx_ring == 0) {
    return false;
  }
  uint64_t rx_phys[kRxCount];
  uint64_t tx_phys[kTxCount];
  if (!AllocBuffers(kRxCount, g_nic.rx_buf, rx_phys) ||
      !AllocBuffers(kTxCount, g_nic.tx_buf, tx_phys)) {
    return false;
  }
  g_nic.rx = static_cast<volatile Desc*>(PhysToVirt(rx_ring));
  g_nic.tx = static_cast<volatile Desc*>(PhysToVirt(tx_ring));
  for (int i = 0; i < kRxCount; ++i) {
    g_nic.rx[i].addr = rx_phys[i];
    g_nic.rx[i].opts2 = 0;
    g_nic.rx[i].opts1 =
        kDescOwn | (i == kRxCount - 1 ? kDescEor : 0) | kBufSize;
  }
  for (int i = 0; i < kTxCount; ++i) {
    g_nic.tx[i].addr = tx_phys[i];
    g_nic.tx[i].opts2 = 0;
    g_nic.tx[i].opts1 = i == kTxCount - 1 ? kDescEor : 0;
  }
  g_nic.rx_next = 0;
  g_nic.tx_tail = 0;
  Write32(kRegTnpds + 4, static_cast<uint32_t>(tx_ring >> 32));
  Write32(kRegTnpds, static_cast<uint32_t>(tx_ring));
  Write32(kRegRdsar + 4, static_cast<uint32_t>(rx_ring >> 32));
  Write32(kRegRdsar, static_cast<uint32_t>(rx_ring));
  return true;
}

bool Send(NetIf& /*netif*/, const void* frame, size_t len) {
  volatile Desc& d = g_nic.tx[g_nic.tx_tail];
  if ((d.opts1 & kDescOwn) != 0 || len > kBufSize) {
    return false;
  }
  const uint8_t* src = static_cast<const uint8_t*>(frame);
  uint8_t* dst = g_nic.tx_buf[g_nic.tx_tail];
  for (size_t i = 0; i < len; ++i) {
    dst[i] = src[i];
  }
  for (size_t i = len; i < kMinFrame; ++i) {
    dst[i] = 0;
  }
  const size_t total = len < kMinFrame ? kMinFrame : len;
  const bool last = g_nic.tx_tail == kTxCount - 1;
  d.opts1 = kDescOwn | kDescFs | kDescLs | (last ? kDescEor : 0) |
            static_cast<uint32_t>(total);
  g_nic.tx_tail = (g_nic.tx_tail + 1) % kTxCount;
  Write8(kRegTxPoll, kTxPollNpq);
  return true;
}

void Poll(NetIf& netif) {
  for (;;) {
    volatile Desc& d = g_nic.rx[g_nic.rx_next];
    const uint32_t opts1 = d.opts1;
    if (opts1 & kDescOwn) {
      return;
    }
    const size_t len = opts1 & kRxLengthMask;
    if ((opts1 & kDescFs) && (opts1 & kDescLs) &&
        (opts1 & kRxErrorSummary) == 0 && len > kFcsLen) {
      NetIfReceive(netif, g_nic.rx_buf[g_nic.rx_next], len - kFcsLen);
    } else {
      ++netif.stats.rx_dropped;
    }
    const bool last = g_nic.rx_next == kRxCount - 1;
    d.opts1 = kDescOwn | (last ? kDescEor : 0) | kBufSize;
    g_nic.rx_next = (g_nic.rx_next + 1) % kRxCount;
  }
}

bool LinkUp(NetIf& /*netif*/) {
  return (Read8(kRegPhyStatus) & kPhyStatusLink) != 0;
}

const NetIfOps kOps = {Send, Poll, LinkUp};

}  // namespace

void InitializeRtl8168() {
  const PciDevice* dev = nullptr;
  for (int i = 0; i < PciDeviceCount() && dev == nullptr; ++i) {
    const PciDevice& d = PciDeviceAt(i);
    if (d.vendor_id == kVendorRealtek && d.device_id == kDeviceRtl8168) {
      dev = &d;
    }
  }
  if (dev == nullptr) {
    return;
  }
  const PciBar* bar = nullptr;
  for (const PciBar& b : dev->bars) {
    if (b.type == PciBarType::kMemory && bar == nullptr) {
      bar = &b;
    }
  }
  if (bar == nullptr) {
    printk("rtl8168: no memory BAR\n");
    return;
  }
  g_nic.regs =
      static_cast<volatile uint8_t*>(MapMmio(bar->base, bar->size));
  if (g_nic.regs == nullptr) {
    printk("rtl8168: cannot map BAR\n");
    return;
  }
  PciEnableMemoryAndBusMaster(*dev);
  printk("rtl8168: found %02x:%02x.%x rev %02x bar %lx size %lx\n", dev->bus,
         dev->device, dev->function, dev->revision, bar->base, bar->size);

  if (!Reset()) {
    printk("rtl8168: reset timed out\n");
    return;
  }
  printk("rtl8168: reset ok, XID %x\n",
         (Read32(kRegTcr) & kTcrXidMask) >> 20);

  for (int i = 0; i < 6; ++i) {
    g_netif.mac[i] = Read8(kRegIdr0 + i);
  }
  printk("rtl8168: mac %02x:%02x:%02x:%02x:%02x:%02x\n", g_netif.mac[0],
         g_netif.mac[1], g_netif.mac[2], g_netif.mac[3], g_netif.mac[4],
         g_netif.mac[5]);

  uint16_t bmcr;
  if (!PhyRead(kPhyBmcr, &bmcr)) {
    printk("rtl8168: PHY read timed out\n");
    return;
  }
  // Firmware may have left the PHY powered down or without autonegotiation.
  if ((bmcr & kBmcrPowerDown) != 0 || (bmcr & kBmcrAutoNeg) == 0) {
    if (!PhyWrite(kPhyBmcr, kBmcrAutoNeg | kBmcrRestartAutoNeg)) {
      printk("rtl8168: PHY write timed out\n");
      return;
    }
  }
  printk("rtl8168: phy bmcr %04x\n", bmcr);

  if (!SetupRings()) {
    printk("rtl8168: out of memory\n");
    return;
  }

  Write8(kReg9346Cr, k9346Unlock);
  Write16(kRegRms, kBufSize);
  Write8(kRegMtps, kMtpsMax);
  // DAC for rings above 4 GiB; checksum offload and VLAN stripping stay off.
  Write16(kRegCpCmd,
          (Read16(kRegCpCmd) | kCpCmdPciDac) &
              ~(kCpCmdRxChkSum | kCpCmdRxVlan));
  Write8(kRegCr, kCrRe | kCrTe);
  Write32(kRegTcr, kTcrIfg | kTcrMxdmaUnlimited);
  Write32(kRegRcr, kRcrAcceptPhys | kRcrAcceptBroadcast |
                       kRcrRxFifoNoThresh | kRcrMxdmaUnlimited);
  Write8(kReg9346Cr, k9346Lock);
  Write16(kRegImr, 0);
  Write16(kRegIsr, 0xffff);

  g_netif.name[0] = 'e';
  g_netif.name[1] = 't';
  g_netif.name[2] = 'h';
  g_netif.name[3] = '0';
  g_netif.name[4] = '\0';
  g_netif.ops = &kOps;
  NetIfRegister(&g_netif);
  printk("rtl8168: ready, link %s\n", LinkUp(g_netif) ? "up" : "down");
}
