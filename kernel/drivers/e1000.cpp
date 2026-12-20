#include "drivers/e1000.hpp"

#include "interrupt/interrupt.hpp"
#include "memory/frame.hpp"
#include "memory/memory.hpp"
#include "memory/paging.hpp"
#include "net/netif.hpp"
#include "pci/pci.hpp"
#include "shell/printk.hpp"

namespace {

struct DeviceId {
  uint16_t device_id;
  const char* name;
  bool eerd_e1000e;  // EERD layout: address at bit 2 / done at bit 1
};

constexpr uint16_t kVendorIntel = 0x8086;
constexpr DeviceId kDevices[] = {
    {0x100e, "82540EM", false},
    {0x10d3, "82574L", true},
};

constexpr uint32_t kRegCtrl = 0x0000;
constexpr uint32_t kRegStatus = 0x0008;
constexpr uint32_t kRegEerd = 0x0014;
constexpr uint32_t kRegIcr = 0x00c0;
constexpr uint32_t kRegIms = 0x00d0;
constexpr uint32_t kRegImc = 0x00d8;
constexpr uint32_t kRegRctl = 0x0100;
constexpr uint32_t kRegTctl = 0x0400;
constexpr uint32_t kRegTipg = 0x0410;
constexpr uint32_t kRegRdbal = 0x2800;
constexpr uint32_t kRegRdbah = 0x2804;
constexpr uint32_t kRegRdlen = 0x2808;
constexpr uint32_t kRegRdh = 0x2810;
constexpr uint32_t kRegRdt = 0x2818;
constexpr uint32_t kRegTdbal = 0x3800;
constexpr uint32_t kRegTdbah = 0x3804;
constexpr uint32_t kRegTdlen = 0x3808;
constexpr uint32_t kRegTdh = 0x3810;
constexpr uint32_t kRegTdt = 0x3818;
constexpr uint32_t kRegMta = 0x5200;
constexpr uint32_t kRegRal0 = 0x5400;
constexpr uint32_t kRegRah0 = 0x5404;
constexpr int kMtaEntries = 128;

constexpr uint32_t kCtrlSlu = 1u << 6;
constexpr uint32_t kCtrlRst = 1u << 26;
constexpr uint32_t kStatusLu = 1u << 1;
constexpr uint32_t kRctlEn = 1u << 1;
constexpr uint32_t kRctlBam = 1u << 15;
constexpr uint32_t kRctlSecrc = 1u << 26;
constexpr uint32_t kTctlEn = 1u << 1;
constexpr uint32_t kTctlPsp = 1u << 3;
constexpr uint32_t kTctlCt = 0x0fu << 4;
constexpr uint32_t kTctlColdFd = 0x40u << 12;
constexpr uint32_t kTipgDefault = 0x0060200a;
constexpr uint32_t kRahAv = 1u << 31;

constexpr uint32_t kIcrLsc = 1u << 2;
constexpr uint32_t kIcrRxdmt0 = 1u << 4;
constexpr uint32_t kIcrRxo = 1u << 6;
constexpr uint32_t kIcrRxt0 = 1u << 7;
constexpr uint32_t kIrqMask = kIcrLsc | kIcrRxdmt0 | kIcrRxo | kIcrRxt0;

constexpr uint8_t kTxCmdEop = 1u << 0;
constexpr uint8_t kTxCmdIfcs = 1u << 1;
constexpr uint8_t kTxCmdRs = 1u << 3;
constexpr uint8_t kDescDd = 1u << 0;
constexpr uint8_t kRxStatusEop = 1u << 1;

constexpr int kRxCount = 64;
constexpr int kTxCount = 16;
constexpr size_t kBufSize = 2048;
constexpr int kBufsPerPage = kPageSize / kBufSize;
constexpr int kResetSpin = 1000000;
constexpr int kEepromSpin = 100000;

struct RxDesc {
  uint64_t addr;
  uint16_t length;
  uint16_t checksum;
  uint8_t status;
  uint8_t errors;
  uint16_t special;
};

struct TxDesc {
  uint64_t addr;
  uint16_t length;
  uint8_t cso;
  uint8_t cmd;
  uint8_t status;
  uint8_t css;
  uint16_t special;
};

static_assert(sizeof(RxDesc) == 16 && sizeof(TxDesc) == 16);
static_assert(kRxCount * sizeof(RxDesc) <= kPageSize);
static_assert(kTxCount * sizeof(TxDesc) <= kPageSize);

struct E1000 {
  volatile uint32_t* regs;
  const DeviceId* id;
  volatile RxDesc* rx;
  volatile TxDesc* tx;
  uint8_t* rx_buf[kRxCount];
  uint8_t* tx_buf[kTxCount];
  uint32_t rx_next;
  uint32_t tx_tail;
  E1000Mode mode;
  volatile uint64_t irq_count;
};

E1000 g_nic;
NetIf g_netif;

uint32_t Read(uint32_t reg) { return g_nic.regs[reg / 4]; }
void Write(uint32_t reg, uint32_t value) { g_nic.regs[reg / 4] = value; }

const DeviceId* FindDeviceId(uint16_t device_id) {
  for (const DeviceId& d : kDevices) {
    if (d.device_id == device_id) {
      return &d;
    }
  }
  return nullptr;
}

bool Reset() {
  Write(kRegImc, 0xffffffffu);
  Write(kRegRctl, 0);
  Write(kRegTctl, 0);
  Write(kRegCtrl, Read(kRegCtrl) | kCtrlRst);
  for (int i = 0; i < kResetSpin; ++i) {
    if ((Read(kRegCtrl) & kCtrlRst) == 0) {
      Write(kRegImc, 0xffffffffu);
      (void)Read(kRegIcr);
      return true;
    }
  }
  return false;
}

bool ReadEeprom(uint8_t word, uint16_t* value) {
  const bool e = g_nic.id->eerd_e1000e;
  Write(kRegEerd, 1u | (static_cast<uint32_t>(word) << (e ? 2 : 8)));
  const uint32_t done = e ? 1u << 1 : 1u << 4;
  for (int i = 0; i < kEepromSpin; ++i) {
    const uint32_t v = Read(kRegEerd);
    if (v & done) {
      *value = static_cast<uint16_t>(v >> 16);
      return true;
    }
  }
  return false;
}

bool ReadMac(uint8_t mac[6]) {
  const uint32_t ral = Read(kRegRal0);
  const uint32_t rah = Read(kRegRah0);
  if (ral != 0 || (rah & 0xffff) != 0) {
    for (int i = 0; i < 4; ++i) {
      mac[i] = static_cast<uint8_t>(ral >> (8 * i));
    }
    mac[4] = static_cast<uint8_t>(rah);
    mac[5] = static_cast<uint8_t>(rah >> 8);
    return true;
  }
  for (int w = 0; w < 3; ++w) {
    uint16_t v;
    if (!ReadEeprom(static_cast<uint8_t>(w), &v)) {
      return false;
    }
    mac[2 * w] = static_cast<uint8_t>(v);
    mac[2 * w + 1] = static_cast<uint8_t>(v >> 8);
  }
  Write(kRegRal0, mac[0] | mac[1] << 8 | mac[2] << 16 |
                      static_cast<uint32_t>(mac[3]) << 24);
  Write(kRegRah0, mac[4] | mac[5] << 8 | kRahAv);
  return true;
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

bool SetupRx() {
  const uint64_t ring = AllocRing();
  if (ring == 0) {
    return false;
  }
  uint64_t phys[kRxCount];
  if (!AllocBuffers(kRxCount, g_nic.rx_buf, phys)) {
    return false;
  }
  g_nic.rx = static_cast<volatile RxDesc*>(PhysToVirt(ring));
  for (int i = 0; i < kRxCount; ++i) {
    g_nic.rx[i].addr = phys[i];
    g_nic.rx[i].status = 0;
  }
  Write(kRegRdbal, static_cast<uint32_t>(ring));
  Write(kRegRdbah, static_cast<uint32_t>(ring >> 32));
  Write(kRegRdlen, kRxCount * sizeof(RxDesc));
  Write(kRegRdh, 0);
  Write(kRegRdt, kRxCount - 1);
  g_nic.rx_next = 0;
  Write(kRegRctl, kRctlEn | kRctlBam | kRctlSecrc);
  return true;
}

bool SetupTx() {
  const uint64_t ring = AllocRing();
  if (ring == 0) {
    return false;
  }
  uint64_t phys[kTxCount];
  if (!AllocBuffers(kTxCount, g_nic.tx_buf, phys)) {
    return false;
  }
  g_nic.tx = static_cast<volatile TxDesc*>(PhysToVirt(ring));
  for (int i = 0; i < kTxCount; ++i) {
    g_nic.tx[i].addr = phys[i];
    g_nic.tx[i].cmd = 0;
    g_nic.tx[i].status = kDescDd;
  }
  Write(kRegTdbal, static_cast<uint32_t>(ring));
  Write(kRegTdbah, static_cast<uint32_t>(ring >> 32));
  Write(kRegTdlen, kTxCount * sizeof(TxDesc));
  Write(kRegTdh, 0);
  Write(kRegTdt, 0);
  g_nic.tx_tail = 0;
  Write(kRegTipg, kTipgDefault);
  Write(kRegTctl, kTctlEn | kTctlPsp | kTctlCt | kTctlColdFd);
  return true;
}

bool Send(NetIf& /*netif*/, const void* frame, size_t len) {
  volatile TxDesc& d = g_nic.tx[g_nic.tx_tail];
  if ((d.status & kDescDd) == 0) {
    return false;
  }
  const uint8_t* src = static_cast<const uint8_t*>(frame);
  uint8_t* dst = g_nic.tx_buf[g_nic.tx_tail];
  for (size_t i = 0; i < len; ++i) {
    dst[i] = src[i];
  }
  d.length = static_cast<uint16_t>(len);
  d.cmd = kTxCmdEop | kTxCmdIfcs | kTxCmdRs;
  d.status = 0;
  g_nic.tx_tail = (g_nic.tx_tail + 1) % kTxCount;
  Write(kRegTdt, g_nic.tx_tail);
  return true;
}

void Poll(NetIf& netif) {
  for (;;) {
    volatile RxDesc& d = g_nic.rx[g_nic.rx_next];
    if ((d.status & kDescDd) == 0) {
      return;
    }
    if ((d.status & kRxStatusEop) != 0 && d.errors == 0) {
      NetIfReceive(netif, g_nic.rx_buf[g_nic.rx_next], d.length);
    } else {
      ++netif.stats.rx_dropped;
    }
    d.status = 0;
    Write(kRegRdt, g_nic.rx_next);
    g_nic.rx_next = (g_nic.rx_next + 1) % kRxCount;
  }
}

bool LinkUp(NetIf& /*netif*/) { return (Read(kRegStatus) & kStatusLu) != 0; }

const NetIfOps kOps = {Send, Poll, LinkUp};

void IrqHandler(void* /*ctx*/) {
  (void)Read(kRegIcr);
  g_nic.irq_count = g_nic.irq_count + 1;
}

// MSI is used whenever the device has the capability. The legacy pc e1000 has
// none and PCI INTx routing would need ACPI _PRT, so it runs polled.
E1000Mode SetupInterrupts(const PciDevice& dev) {
  if (dev.msi_offset == 0) {
    return E1000Mode::kPolling;
  }
  const int vector = AllocateInterruptVector(IrqHandler, nullptr);
  if (vector < 0 || !PciEnableMsi(dev, static_cast<uint8_t>(vector))) {
    return E1000Mode::kPolling;
  }
  Write(kRegIms, kIrqMask);
  return E1000Mode::kMsi;
}

}  // namespace

E1000Mode E1000GetMode() { return g_nic.mode; }
uint64_t E1000IrqCount() { return g_nic.irq_count; }

void InitializeE1000() {
  const PciDevice* dev = nullptr;
  for (int i = 0; i < PciDeviceCount() && dev == nullptr; ++i) {
    const PciDevice& d = PciDeviceAt(i);
    if (d.vendor_id == kVendorIntel && FindDeviceId(d.device_id) != nullptr) {
      dev = &d;
    }
  }
  if (dev == nullptr || dev->bars[0].type != PciBarType::kMemory) {
    return;
  }
  g_nic.id = FindDeviceId(dev->device_id);
  g_nic.regs = static_cast<volatile uint32_t*>(
      MapMmio(dev->bars[0].base, dev->bars[0].size));
  if (g_nic.regs == nullptr) {
    printk("e1000: cannot map BAR0\n");
    return;
  }
  PciClaim(*dev);
  PciEnableMemoryAndBusMaster(*dev);

  if (!Reset()) {
    printk("e1000: reset timed out\n");
    return;
  }
  Write(kRegCtrl, Read(kRegCtrl) | kCtrlSlu);
  if (!ReadMac(g_netif.mac)) {
    printk("e1000: cannot read MAC\n");
    return;
  }
  for (int i = 0; i < kMtaEntries; ++i) {
    Write(kRegMta + 4 * i, 0);
  }
  if (!SetupRx() || !SetupTx()) {
    printk("e1000: out of memory\n");
    return;
  }

  g_nic.mode = SetupInterrupts(*dev);
  g_netif.name[0] = 'e';
  g_netif.name[1] = 't';
  g_netif.name[2] = 'h';
  g_netif.name[3] = '0';
  g_netif.name[4] = '\0';
  g_netif.ops = &kOps;
  NetIfRegister(&g_netif);
  printk("e1000: %s %s, %s\n", g_nic.id->name,
         g_nic.mode == E1000Mode::kMsi ? "MSI" : "polling",
         LinkUp(g_netif) ? "link up" : "link down");
}
