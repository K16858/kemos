#include "drivers/ahci.hpp"

#include <cstdint>
#include <cstring>

#include "block/block.hpp"
#include "interrupt/timer.hpp"
#include "memory/frame.hpp"
#include "memory/memory.hpp"
#include "memory/paging.hpp"
#include "pci/pci.hpp"
#include "shell/printk.hpp"
#include "task/task.hpp"

namespace {

constexpr uint32_t kRegCap = 0x00;
constexpr uint32_t kRegGhc = 0x04;
constexpr uint32_t kRegPi = 0x0c;
constexpr uint32_t kRegCap2 = 0x24;
constexpr uint32_t kRegBohc = 0x28;
constexpr uint32_t kPortBase = 0x100;
constexpr uint32_t kPortStride = 0x80;

constexpr uint32_t kGhcAe = 1u << 31;
constexpr uint32_t kCap2Boh = 1u << 0;
constexpr uint32_t kBohcBos = 1u << 0;
constexpr uint32_t kBohcOos = 1u << 1;

constexpr uint32_t kPxClb = 0x00;
constexpr uint32_t kPxClbu = 0x04;
constexpr uint32_t kPxFb = 0x08;
constexpr uint32_t kPxFbu = 0x0c;
constexpr uint32_t kPxIs = 0x10;
constexpr uint32_t kPxIe = 0x14;
constexpr uint32_t kPxCmd = 0x18;
constexpr uint32_t kPxTfd = 0x20;
constexpr uint32_t kPxSig = 0x24;
constexpr uint32_t kPxSsts = 0x28;
constexpr uint32_t kPxSerr = 0x30;
constexpr uint32_t kPxCi = 0x38;

constexpr uint32_t kCmdSt = 1u << 0;
constexpr uint32_t kCmdFre = 1u << 4;
constexpr uint32_t kCmdFr = 1u << 14;
constexpr uint32_t kCmdCr = 1u << 15;
constexpr uint32_t kTfdErr = 1u << 0;
constexpr uint32_t kTfdDrq = 1u << 3;
constexpr uint32_t kTfdBsy = 1u << 7;
constexpr uint32_t kIsTfes = 1u << 30;
// SSTS: DET=3 (device present, link up), IPM=1 (active)
constexpr uint32_t kSstsPresent = 0x103;
constexpr uint32_t kSigAta = 0x00000101;

constexpr uint8_t kAtaIdentify = 0xec;
constexpr uint8_t kAtaReadDmaExt = 0x25;
constexpr uint8_t kAtaWriteDmaExt = 0x35;
constexpr uint8_t kAtaFlushCacheExt = 0xea;

constexpr uint32_t kCommandListOffset = 0;
constexpr uint32_t kFisOffset = 1024;
constexpr uint32_t kCommandTableOffset = 2048;
constexpr uint32_t kPrdtOffset = 128;
constexpr uint32_t kMaxPrdt = 16;
constexpr uint32_t kMaxTransfer = kMaxPrdt * kPageSize;

constexpr uint32_t kStopTimeoutMs = 500;
constexpr uint32_t kHandoffTimeoutMs = 2000;
constexpr uint32_t kCommandTimeoutMs = 5000;

struct Disk {
  volatile uint8_t* port;
  unsigned long long page_phys;
  uint8_t* page;
  unsigned long long data_phys[kMaxPrdt];
  uint8_t* data_virt[kMaxPrdt];
  char name[4];
  char model[41];
  BlockDevice device;
  // Execute とバウンスバッファは再入不可なので、転送全体を直列化する
  Mutex io_mutex;
};

constexpr int kMaxDisks = 8;
Disk g_disks[kMaxDisks];
int g_disk_count = 0;

uint32_t Read32(volatile uint8_t* base, uint32_t off) {
  return *reinterpret_cast<volatile uint32_t*>(base + off);
}

void Write32(volatile uint8_t* base, uint32_t off, uint32_t value) {
  *reinterpret_cast<volatile uint32_t*>(base + off) = value;
}

uint64_t MsToTicks(uint32_t ms) {
  return static_cast<uint64_t>(ms) * TimerFrequency() / 1000 + 1;
}

template <typename Done>
bool WaitFor(uint32_t timeout_ms, Done done) {
  const uint64_t start = TimerGetTicks();
  const uint64_t limit = MsToTicks(timeout_ms);
  while (!done()) {
    if (TimerGetTicks() - start > limit) {
      return false;
    }
    __asm__ volatile("pause");
  }
  return true;
}

unsigned long long AllocZeroedPage(uint8_t** virt) {
  const unsigned long long phys = AllocPage();
  if (phys == 0) {
    return 0;
  }
  uint8_t* p = static_cast<uint8_t*>(PhysToVirt(phys));
  for (unsigned i = 0; i < kPageSize; ++i) {
    p[i] = 0;
  }
  *virt = p;
  return phys;
}

bool StopPort(volatile uint8_t* port) {
  Write32(port, kPxCmd, Read32(port, kPxCmd) & ~kCmdSt);
  if (!WaitFor(kStopTimeoutMs,
               [&] { return (Read32(port, kPxCmd) & kCmdCr) == 0; })) {
    return false;
  }
  Write32(port, kPxCmd, Read32(port, kPxCmd) & ~kCmdFre);
  return WaitFor(kStopTimeoutMs,
                 [&] { return (Read32(port, kPxCmd) & kCmdFr) == 0; });
}

void StartPort(volatile uint8_t* port) {
  Write32(port, kPxCmd, Read32(port, kPxCmd) | kCmdFre);
  Write32(port, kPxCmd, Read32(port, kPxCmd) | kCmdSt);
}

// Issues one command through slot 0 and polls for completion (one command in
// flight per port). Data moves through the bounce pages, `bytes` of them.
bool Execute(Disk* d, uint8_t command, uint64_t lba, uint32_t sectors,
             uint32_t bytes, bool write) {
  volatile uint32_t* header =
      reinterpret_cast<volatile uint32_t*>(d->page + kCommandListOffset);
  volatile uint8_t* table = d->page + kCommandTableOffset;

  uint32_t prdtl = 0;
  for (uint32_t off = 0; off < bytes; off += kPageSize) {
    const uint32_t len = bytes - off < kPageSize ? bytes - off : kPageSize;
    volatile uint32_t* prd =
        reinterpret_cast<volatile uint32_t*>(table + kPrdtOffset + 16 * prdtl);
    prd[0] = static_cast<uint32_t>(d->data_phys[prdtl]);
    prd[1] = static_cast<uint32_t>(d->data_phys[prdtl] >> 32);
    prd[2] = 0;
    prd[3] = len - 1;
    ++prdtl;
  }

  volatile uint8_t* fis = table;
  for (int i = 0; i < 20; ++i) {
    fis[i] = 0;
  }
  fis[0] = 0x27;
  fis[1] = 0x80;
  fis[2] = command;
  fis[4] = static_cast<uint8_t>(lba);
  fis[5] = static_cast<uint8_t>(lba >> 8);
  fis[6] = static_cast<uint8_t>(lba >> 16);
  fis[7] = 0x40;
  fis[8] = static_cast<uint8_t>(lba >> 24);
  fis[9] = static_cast<uint8_t>(lba >> 32);
  fis[10] = static_cast<uint8_t>(lba >> 40);
  fis[12] = static_cast<uint8_t>(sectors);
  fis[13] = static_cast<uint8_t>(sectors >> 8);

  header[0] = 5u | (write ? 1u << 6 : 0u) | prdtl << 16;
  header[1] = 0;
  const unsigned long long ctba = d->page_phys + kCommandTableOffset;
  header[2] = static_cast<uint32_t>(ctba);
  header[3] = static_cast<uint32_t>(ctba >> 32);

  volatile uint8_t* port = d->port;
  if (!WaitFor(kCommandTimeoutMs, [&] {
        return (Read32(port, kPxTfd) & (kTfdBsy | kTfdDrq)) == 0;
      })) {
    printk("ahci: %s busy before command\n", d->name);
    return false;
  }
  Write32(port, kPxIs, 0xffffffffu);
  Write32(port, kPxSerr, 0xffffffffu);
  __sync_synchronize();
  Write32(port, kPxCi, 1);

  if (!WaitFor(kCommandTimeoutMs, [&] {
        return (Read32(port, kPxCi) & 1) == 0 ||
               (Read32(port, kPxIs) & kIsTfes) != 0;
      })) {
    printk("ahci: %s command 0x%x timed out\n", d->name, command);
    return false;
  }
  if ((Read32(port, kPxIs) & kIsTfes) != 0 ||
      (Read32(port, kPxTfd) & (kTfdErr | kTfdBsy | kTfdDrq)) != 0) {
    printk("ahci: %s command 0x%x failed (tfd=0x%x)\n", d->name, command,
           Read32(port, kPxTfd));
    return false;
  }
  return true;
}

// Copies between buf and the bounce pages, which are not contiguous.
void CopyBounce(Disk* d, uint8_t* buf, uint32_t bytes, bool to_bounce) {
  for (uint32_t off = 0; off < bytes; off += kPageSize) {
    const uint32_t len = bytes - off < kPageSize ? bytes - off : kPageSize;
    uint8_t* page = d->data_virt[off / kPageSize];
    if (to_bounce) {
      memcpy(page, buf + off, len);
    } else {
      memcpy(buf + off, page, len);
    }
  }
}

// Data moves through driver-owned bounce pages, so callers may pass any
// buffer; larger requests are split into chunks of at most kMaxTransfer.
bool Transfer(Disk* d, uint64_t lba, uint32_t count, uint8_t* buf,
              bool write) {
  const uint32_t ss = d->device.sector_size;
  if (lba >= d->device.sector_count || count > d->device.sector_count - lba) {
    return false;
  }
  const uint32_t max_sectors = kMaxTransfer / ss;
  while (count > 0) {
    const uint32_t n = count < max_sectors ? count : max_sectors;
    const uint32_t bytes = n * ss;
    if (write) {
      CopyBounce(d, buf, bytes, true);
    }
    if (!Execute(d, write ? kAtaWriteDmaExt : kAtaReadDmaExt, lba, n, bytes,
                 write)) {
      return false;
    }
    if (!write) {
      CopyBounce(d, buf, bytes, false);
    }
    lba += n;
    count -= n;
    buf += bytes;
  }
  return true;
}

bool BlockRead(BlockDevice* dev, uint64_t lba, uint32_t count, void* buf) {
  Disk* d = static_cast<Disk*>(dev->ctx);
  MutexLock lock(d->io_mutex);
  return Transfer(d, lba, count, static_cast<uint8_t*>(buf), false);
}

bool BlockWrite(BlockDevice* dev, uint64_t lba, uint32_t count,
                const void* buf) {
  Disk* d = static_cast<Disk*>(dev->ctx);
  MutexLock lock(d->io_mutex);
  return Transfer(d, lba, count,
                  const_cast<uint8_t*>(static_cast<const uint8_t*>(buf)),
                  true);
}

bool BlockFlush(BlockDevice* dev) {
  Disk* d = static_cast<Disk*>(dev->ctx);
  MutexLock lock(d->io_mutex);
  return Execute(d, kAtaFlushCacheExt, 0, 0, 0, false);
}

void CopyModel(const uint16_t* words, char* model) {
  int n = 0;
  for (int i = 0; i < 20; ++i) {
    model[n++] = static_cast<char>(words[27 + i] >> 8);
    model[n++] = static_cast<char>(words[27 + i] & 0xff);
  }
  while (n > 0 && (model[n - 1] == ' ' || model[n - 1] == '\0')) {
    --n;
  }
  model[n] = '\0';
}

bool InitDisk(volatile uint8_t* port) {
  Disk* d = &g_disks[g_disk_count];
  d->name[0] = 's';
  d->name[1] = 'd';
  d->name[2] = static_cast<char>('a' + g_disk_count);
  d->name[3] = '\0';
  d->port = port;

  if (!StopPort(port)) {
    printk("ahci: %s port did not stop\n", d->name);
    return false;
  }
  d->page_phys = AllocZeroedPage(&d->page);
  for (uint32_t i = 0; i < kMaxPrdt; ++i) {
    d->data_phys[i] = AllocZeroedPage(&d->data_virt[i]);
    if (d->data_phys[i] == 0) {
      d->page_phys = 0;
    }
  }
  if (d->page_phys == 0) {
    printk("ahci: %s out of memory\n", d->name);
    return false;
  }
  Write32(port, kPxClb, static_cast<uint32_t>(d->page_phys));
  Write32(port, kPxClbu, static_cast<uint32_t>(d->page_phys >> 32));
  const unsigned long long fb = d->page_phys + kFisOffset;
  Write32(port, kPxFb, static_cast<uint32_t>(fb));
  Write32(port, kPxFbu, static_cast<uint32_t>(fb >> 32));
  Write32(port, kPxIe, 0);
  Write32(port, kPxSerr, 0xffffffffu);
  Write32(port, kPxIs, 0xffffffffu);
  StartPort(port);

  d->device = {d->name, 512, 0, BlockRead, BlockWrite, d, BlockFlush, d->model};
  if (!Execute(d, kAtaIdentify, 0, 0, 512, false)) {
    printk("ahci: %s identify failed\n", d->name);
    return false;
  }
  const uint16_t* id = reinterpret_cast<const uint16_t*>(d->data_virt[0]);
  if ((id[83] & (1u << 10)) == 0) {
    printk("ahci: %s has no LBA48\n", d->name);
    return false;
  }
  uint32_t sector_size = 512;
  if ((id[106] & 0xc000) == 0x4000 && (id[106] & (1u << 12)) != 0) {
    sector_size = (id[117] | static_cast<uint32_t>(id[118]) << 16) * 2;
  }
  if (sector_size != 512 && sector_size != 4096) {
    printk("ahci: %s unsupported sector size %u\n", d->name, sector_size);
    return false;
  }
  const uint64_t sectors = id[100] | static_cast<uint64_t>(id[101]) << 16 |
                           static_cast<uint64_t>(id[102]) << 32 |
                           static_cast<uint64_t>(id[103]) << 48;
  CopyModel(id, d->model);
  d->device.sector_size = sector_size;
  d->device.sector_count = sectors;
  RegisterBlockDevice(&d->device);
  const uint64_t mb = sectors * sector_size / 1000000;
  if (mb >= 1000) {
    printk("ahci: %s %lu GB", d->name, mb / 1000);
  } else {
    printk("ahci: %s %lu MB", d->name, mb);
  }
  printk(" model \"%s\" (%lu sectors x %u B)\n", d->model, sectors, sector_size);
  return true;
}

bool InitController(const PciDevice& dev) {
  const PciBar& bar = dev.bars[5];
  if (bar.type != PciBarType::kMemory || bar.size == 0) {
    printk("ahci: ABAR is not memory\n");
    return false;
  }
  PciClaim(dev);
  PciEnableMemoryAndBusMaster(dev);
  volatile uint8_t* regs =
      static_cast<volatile uint8_t*>(MapMmio(bar.base, bar.size));

  if ((Read32(regs, kRegCap2) & kCap2Boh) != 0) {
    Write32(regs, kRegBohc, Read32(regs, kRegBohc) | kBohcOos);
    if (!WaitFor(kHandoffTimeoutMs,
                 [&] { return (Read32(regs, kRegBohc) & kBohcBos) == 0; })) {
      printk("ahci: BIOS did not release the controller\n");
      return false;
    }
  }
  Write32(regs, kRegGhc, Read32(regs, kRegGhc) | kGhcAe);

  bool found = false;
  const uint32_t pi = Read32(regs, kRegPi);
  for (uint32_t i = 0; i < 32 && g_disk_count < kMaxDisks; ++i) {
    if ((pi & (1u << i)) == 0) {
      continue;
    }
    volatile uint8_t* port = regs + kPortBase + kPortStride * i;
    if ((Read32(port, kPxSsts) & 0xf0f) != kSstsPresent ||
        Read32(port, kPxSig) != kSigAta) {
      continue;
    }
    if (InitDisk(port)) {
      ++g_disk_count;
      found = true;
    }
  }
  return found;
}

}  // namespace

bool InitializeAhci() {
  bool found = false;
  for (int i = 0; i < PciDeviceCount(); ++i) {
    const PciDevice& dev = PciDeviceAt(i);
    if (dev.class_code == 0x01 && dev.subclass == 0x06 && dev.prog_if == 0x01) {
      found = InitController(dev) || found;
    }
  }
  return found;
}
