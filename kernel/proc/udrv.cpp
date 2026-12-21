#include "proc/udrv.hpp"

#include "cpu/interrupt_guard.hpp"
#include "interrupt/asmfunc.h"
#include "interrupt/interrupt.hpp"
#include "interrupt/timer.hpp"
#include "memory/frame.hpp"
#include "memory/heap.hpp"
#include "memory/memory.hpp"
#include "memory/paging.hpp"
#include "net/netif.hpp"
#include "net/unic.hpp"
#include "proc/process.hpp"
#include "proc/syscall_numbers.h"
#include "proc/udrv_abi.h"

extern "C" void* memset(void*, int, size_t);

struct UserDriver {
  const PciDevice* dev;
  uint64_t next_va;
  struct Mapping {
    uint64_t va;
    uint32_t pages;
  } bars[kPciMaxBars];
  struct Dma {
    uint64_t va;
    uint64_t phys;
    uint32_t pages;
  } dma[8];
  int dma_count;
  uint32_t dma_pages;
  int vector;
  uint32_t pending;
  Task* waiter;
};

namespace {

constexpr uint64_t kMapBase = 0x0000400000000000ull;
constexpr uint32_t kMaxBarPages = 16384;
constexpr uint32_t kMaxDmaPages = 64;
constexpr uint32_t kMaxDmaTotalPages = 256;
constexpr uint16_t kConfigSize = 256;
constexpr uint64_t kEthHeaderLen = 14;
constexpr uint16_t kBarRegsFirst = 0x10;
constexpr uint16_t kBarRegsEnd = 0x34;
constexpr uint16_t kMsiCapSize = 24;
constexpr uint16_t kMsixCapSize = 12;
constexpr uint64_t kMmioFlags =
    kPageWritable | kPageNoExecute | kPageCacheDisable | kPageWriteThrough;
constexpr uint64_t kDmaFlags = kPageWritable | kPageNoExecute;

bool Overlaps(uint64_t offset, uint64_t size, uint64_t first, uint64_t len) {
  return offset < first + len && first < offset + size;
}

bool MapRange(AddressSpace* as, uint64_t va, uint64_t phys, uint32_t pages,
              uint64_t flags) {
  for (uint32_t i = 0; i < pages; ++i) {
    if (!MapUserPage(as, va + i * kPageSize, phys + i * kPageSize, flags)) {
      for (uint32_t j = 0; j < i; ++j) {
        UnmapUserPage(as, va + j * kPageSize);
      }
      return false;
    }
  }
  return true;
}

void UnmapRange(AddressSpace* as, uint64_t va, uint32_t pages) {
  for (uint32_t i = 0; i < pages; ++i) {
    UnmapUserPage(as, va + i * kPageSize);
  }
}

uint64_t ReserveVa(UserDriver* d, uint32_t pages) {
  const uint64_t va = d->next_va;
  d->next_va += (pages + 1ull) * kPageSize;
  return va;
}

void IrqHandler(void* ctx) {
  UserDriver* d = static_cast<UserDriver*>(ctx);
  ++d->pending;
  if (d->waiter != nullptr) {
    Wake(d->waiter);
  }
}

int64_t CfgRead(UserDriver* d, uint64_t offset, uint64_t size) {
  if ((size != 1 && size != 2 && size != 4) || offset + size > kConfigSize ||
      offset % size != 0) {
    return -EINVAL;
  }
  const PciDevice& p = *d->dev;
  if (size == 1) {
    return PciRead8(p.segment, p.bus, p.device, p.function, offset);
  }
  if (size == 2) {
    return PciRead16(p.segment, p.bus, p.device, p.function, offset);
  }
  return PciRead32(p.segment, p.bus, p.device, p.function, offset);
}

int64_t CfgWrite(UserDriver* d, uint64_t offset, uint64_t size,
                 uint64_t value) {
  const PciDevice& p = *d->dev;
  if ((size != 2 && size != 4) || offset + size > kConfigSize ||
      offset % size != 0 || (size == 2 && value > 0xffff) ||
      value > 0xffffffffull) {
    return -EINVAL;
  }
  if (Overlaps(offset, size, kBarRegsFirst, kBarRegsEnd - kBarRegsFirst) ||
      (p.msi_offset != 0 && Overlaps(offset, size, p.msi_offset, kMsiCapSize)) ||
      (p.msix_offset != 0 &&
       Overlaps(offset, size, p.msix_offset, kMsixCapSize))) {
    return -EPERM;
  }
  if (size == 2) {
    PciWrite16(p.segment, p.bus, p.device, p.function, offset, value);
  } else {
    PciWrite32(p.segment, p.bus, p.device, p.function, offset, value);
  }
  return 0;
}

int64_t BarInfo(Process* proc, UserDriver* d, uint64_t bar, uint64_t out) {
  if (bar >= kPciMaxBars) {
    return -EINVAL;
  }
  const PciBar& b = d->dev->bars[bar];
  UdrvBarInfo info{};
  if (b.type == PciBarType::kMemory) {
    info.type = UDRV_BAR_MEMORY;
  } else if (b.type == PciBarType::kIo) {
    info.type = UDRV_BAR_IO;
  }
  info.base = b.base;
  info.size = b.size;
  return UserCopy(proc->as, out, &info, sizeof(info), true) ? 0 : -EFAULT;
}

int64_t MapBar(Process* proc, UserDriver* d, uint64_t bar) {
  if (bar >= kPciMaxBars) {
    return -EINVAL;
  }
  const PciBar& b = d->dev->bars[bar];
  if (b.type != PciBarType::kMemory) {
    return -EINVAL;
  }
  if (d->bars[bar].va != 0) {
    return -EBUSY;
  }
  const uint64_t offset = b.base & (kPageSize - 1);
  const uint64_t pages = (offset + b.size + kPageSize - 1) / kPageSize;
  if (pages > kMaxBarPages) {
    return -ENOMEM;
  }
  const uint64_t va = ReserveVa(d, pages);
  if (!MapRange(proc->as, va, b.base - offset, pages, kMmioFlags)) {
    return -ENOMEM;
  }
  d->bars[bar] = {va, static_cast<uint32_t>(pages)};
  return static_cast<int64_t>(va + offset);
}

int64_t IoAccess(UserDriver* d, uint64_t bar, uint64_t offset, uint64_t size,
                 bool write, uint64_t value) {
  if (bar >= kPciMaxBars || d->dev->bars[bar].type != PciBarType::kIo ||
      (size != 1 && size != 2 && size != 4) || offset % size != 0 ||
      offset + size > d->dev->bars[bar].size) {
    return -EINVAL;
  }
  if (write && size < 4 && (value >> (size * 8)) != 0) {
    return -EINVAL;
  }
  const uint16_t port = d->dev->bars[bar].base + offset;
  if (!write) {
    if (size == 1) {
      return IoIn8(port);
    }
    return size == 2 ? IoIn16(port) : IoIn32(port);
  }
  if (size == 1) {
    IoOut8(port, value);
  } else if (size == 2) {
    IoOut16(port, value);
  } else {
    IoOut32(port, value);
  }
  return 0;
}

int64_t DmaAlloc(Process* proc, UserDriver* d, uint64_t pages, uint64_t out) {
  if (pages == 0 || pages > kMaxDmaPages ||
      d->dma_pages + pages > kMaxDmaTotalPages ||
      d->dma_count == sizeof(d->dma) / sizeof(d->dma[0])) {
    return -EINVAL;
  }
  const uint64_t phys = AllocPages(pages);
  if (phys == 0) {
    return -ENOMEM;
  }
  const uint64_t va = ReserveVa(d, pages);
  memset(PhysToVirt(phys), 0, pages * kPageSize);
  UdrvDma result{va, phys};
  if (!MapRange(proc->as, va, phys, pages, kDmaFlags)) {
    for (uint64_t i = 0; i < pages; ++i) {
      FreePage(phys + i * kPageSize);
    }
    return -ENOMEM;
  }
  if (!UserCopy(proc->as, out, &result, sizeof(result), true)) {
    UnmapRange(proc->as, va, pages);
    for (uint64_t i = 0; i < pages; ++i) {
      FreePage(phys + i * kPageSize);
    }
    return -EFAULT;
  }
  d->dma[d->dma_count++] = {va, phys, static_cast<uint32_t>(pages)};
  d->dma_pages += pages;
  return 0;
}

int64_t IrqEnable(UserDriver* d) {
  if (d->vector >= 0) {
    return -EBUSY;
  }
  const int vector = AllocateInterruptVector(IrqHandler, d);
  if (vector < 0) {
    return -ENOMEM;
  }
  if (!PciEnableMsi(*d->dev, vector)) {
    FreeInterruptVector(vector);
    return -ENOSYS;
  }
  d->vector = vector;
  return 0;
}

int64_t IrqWait(UserDriver* d, uint64_t timeout_ms) {
  if (d->vector < 0) {
    return -EINVAL;
  }
  InterruptGuard guard;
  if (d->pending == 0 && timeout_ms > 0) {
    d->waiter = TaskCurrent();
    SleepTicks((timeout_ms * TimerFrequency() + 999) / 1000);
    d->waiter = nullptr;
  }
  const uint32_t count = d->pending;
  d->pending = 0;
  return count;
}

int64_t NetAttach(Process* proc, UserDriver* d, uint64_t mac_addr) {
  uint8_t mac[6];
  if (!UserCopy(proc->as, mac_addr, mac, sizeof(mac), false)) {
    return -EFAULT;
  }
  return UnicAttach(d, mac) ? 0 : -EBUSY;
}

int64_t NetRx(Process* proc, UserDriver* d, uint64_t frame, uint64_t len) {
  if (len < kEthHeaderLen || len > kEthMaxFrame) {
    return -EINVAL;
  }
  uint8_t* slot = UnicRxReserve(d);
  if (slot == nullptr) {
    return -EAGAIN;
  }
  if (!UserCopy(proc->as, frame, slot, len, false)) {
    return -EFAULT;
  }
  UnicRxCommit(d, len);
  return 0;
}

int64_t NetTx(Process* proc, UserDriver* d, uint64_t buf, uint64_t cap,
              uint64_t timeout_ms) {
  if (cap < kEthMaxFrame) {
    return -EINVAL;
  }
  const uint8_t* frame;
  size_t len;
  if (!UnicTxWait(d, timeout_ms) || !UnicTxPeek(d, &frame, &len)) {
    return 0;
  }
  if (!UserCopy(proc->as, buf, const_cast<uint8_t*>(frame), len, true)) {
    return -EFAULT;
  }
  UnicTxPop(d);
  return len;
}

}  // namespace

UserDriver* UdrvCreate(const PciDevice& dev) {
  if (!PciClaim(dev)) {
    return nullptr;
  }
  UserDriver* d = static_cast<UserDriver*>(KMalloc(sizeof(UserDriver)));
  if (d == nullptr) {
    PciRelease(dev);
    return nullptr;
  }
  memset(d, 0, sizeof(*d));
  d->dev = &dev;
  d->next_va = kMapBase;
  d->vector = -1;
  return d;
}

void UdrvRelease(Process* proc) {
  UserDriver* d = proc->drv;
  if (d == nullptr) {
    return;
  }
  proc->drv = nullptr;
  UnicDetach(d);
  PciDisableMsiAndBusMaster(*d->dev);
  if (d->vector >= 0) {
    InterruptGuard guard;
    FreeInterruptVector(d->vector);
  }
  for (const UserDriver::Mapping& m : d->bars) {
    UnmapRange(proc->as, m.va, m.pages);
  }
  for (int i = 0; i < d->dma_count; ++i) {
    UnmapRange(proc->as, d->dma[i].va, d->dma[i].pages);
    for (uint32_t j = 0; j < d->dma[i].pages; ++j) {
      FreePage(d->dma[i].phys + j * kPageSize);
    }
  }
  PciRelease(*d->dev);
  KFree(d);
}

int64_t UdrvSyscall(Process* proc, uint64_t number, uint64_t a1, uint64_t a2,
                    uint64_t a3, uint64_t a4) {
  if (number < SYS_DRV_CFG_READ || number > SYS_DRV_NET_TX) {
    return -ENOSYS;
  }
  UserDriver* d = proc->drv;
  if (d == nullptr) {
    return -EPERM;
  }
  switch (number) {
    case SYS_DRV_CFG_READ:
      return CfgRead(d, a1, a2);
    case SYS_DRV_CFG_WRITE:
      return CfgWrite(d, a1, a2, a3);
    case SYS_DRV_BAR_INFO:
      return BarInfo(proc, d, a1, a2);
    case SYS_DRV_MAP_BAR:
      return MapBar(proc, d, a1);
    case SYS_DRV_IO_IN:
      return IoAccess(d, a1, a2, a3, false, 0);
    case SYS_DRV_IO_OUT:
      return IoAccess(d, a1, a2, a3, true, a4);
    case SYS_DRV_DMA_ALLOC:
      return DmaAlloc(proc, d, a1, a2);
    case SYS_DRV_IRQ_ENABLE:
      return IrqEnable(d);
    case SYS_DRV_IRQ_WAIT:
      return IrqWait(d, a1);
    case SYS_DRV_NET_ATTACH:
      return NetAttach(proc, d, a1);
    case SYS_DRV_NET_LINK:
      UnicSetLink(d, a1 != 0);
      return 0;
    case SYS_DRV_NET_RX:
      return NetRx(proc, d, a1, a2);
    default:
      return NetTx(proc, d, a1, a2, a3);
  }
}
