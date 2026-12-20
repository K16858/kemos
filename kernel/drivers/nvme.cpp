#include "drivers/nvme.hpp"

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

constexpr uint32_t kRegCc = 0x14;
constexpr uint32_t kRegIntms = 0x0c;
constexpr uint32_t kRegCsts = 0x1c;
constexpr uint32_t kRegAqa = 0x24;
constexpr uint32_t kRegAsq = 0x28;
constexpr uint32_t kRegAcq = 0x30;
constexpr uint32_t kRegDoorbell = 0x1000;

constexpr uint32_t kCcEn = 1u << 0;
constexpr uint32_t kCcIosqes = 6u << 16;
constexpr uint32_t kCcIocqes = 4u << 20;
constexpr uint32_t kCstsRdy = 1u << 0;
constexpr uint32_t kCstsCfs = 1u << 1;

constexpr uint8_t kAdminCreateSq = 0x01;
constexpr uint8_t kAdminCreateCq = 0x05;
constexpr uint8_t kAdminIdentify = 0x06;
constexpr uint8_t kIoFlush = 0x00;
constexpr uint8_t kIoWrite = 0x01;
constexpr uint8_t kIoRead = 0x02;

constexpr uint16_t kAdminQueueId = 0;
constexpr uint16_t kIoQueueId = 1;
constexpr uint32_t kAdminQueueSize = 16;
constexpr uint32_t kIoQueueSize = 64;
constexpr uint32_t kSqeSize = 64;
constexpr uint32_t kCqeSize = 16;
constexpr uint32_t kBouncePages = 16;
constexpr uint32_t kMaxTransfer = kBouncePages * kPageSize;

struct Command {
  uint32_t dw[16];
};

struct Queue {
  volatile uint32_t* sq;
  volatile uint32_t* cq;
  volatile uint32_t* sq_doorbell;
  volatile uint32_t* cq_doorbell;
  uint32_t size;
  uint32_t sq_tail;
  uint32_t cq_head;
  uint32_t phase;
  uint16_t next_cid;
};

struct Controller {
  volatile uint8_t* regs;
  uint32_t doorbell_stride;
  uint64_t timeout_ticks;
  Queue admin;
  Queue io;
  uint32_t nsid;
  uint32_t max_transfer;
  unsigned long long data_phys[kBouncePages];
  uint8_t* data_virt[kBouncePages];
  unsigned long long prp_list_phys;  // addresses of data pages 1 and up
  char name[8];
  char model[41];
  BlockDevice device;
  // Execute とバウンスバッファは再入不可なので、転送全体を直列化する
  Mutex io_mutex;
};

constexpr int kMaxControllers = 4;
Controller g_controllers[kMaxControllers];
int g_controller_count = 0;

uint32_t Read32(Controller* c, uint32_t off) {
  return *reinterpret_cast<volatile uint32_t*>(c->regs + off);
}

void Write32(Controller* c, uint32_t off, uint32_t value) {
  *reinterpret_cast<volatile uint32_t*>(c->regs + off) = value;
}

uint64_t Read64(Controller* c, uint32_t off) {
  return Read32(c, off) | static_cast<uint64_t>(Read32(c, off + 4)) << 32;
}

void Write64(Controller* c, uint32_t off, uint64_t value) {
  Write32(c, off, static_cast<uint32_t>(value));
  Write32(c, off + 4, static_cast<uint32_t>(value >> 32));
}

bool WaitReady(Controller* c, bool ready) {
  const uint64_t start = TimerGetTicks();
  while (((Read32(c, kRegCsts) & kCstsRdy) != 0) != ready) {
    if ((Read32(c, kRegCsts) & kCstsCfs) != 0 ||
        TimerGetTicks() - start > c->timeout_ticks) {
      return false;
    }
    __asm__ volatile("pause");
  }
  return true;
}

unsigned long long AllocZeroedPage(volatile uint32_t** virt) {
  const unsigned long long phys = AllocPage();
  if (phys == 0) {
    return 0;
  }
  uint8_t* p = static_cast<uint8_t*>(PhysToVirt(phys));
  for (unsigned i = 0; i < kPageSize; ++i) {
    p[i] = 0;
  }
  if (virt != nullptr) {
    *virt = reinterpret_cast<volatile uint32_t*>(p);
  }
  return phys;
}

void InitQueue(Controller* c, Queue* q, uint16_t id, uint32_t size) {
  const uint32_t stride = c->doorbell_stride;
  q->size = size;
  q->sq_tail = 0;
  q->cq_head = 0;
  q->phase = 1;
  q->next_cid = 1;
  q->sq_doorbell = reinterpret_cast<volatile uint32_t*>(
      c->regs + kRegDoorbell + (2u * id) * stride);
  q->cq_doorbell = reinterpret_cast<volatile uint32_t*>(
      c->regs + kRegDoorbell + (2u * id + 1) * stride);
}

// Submits one command and polls for its completion (one command in flight per
// queue). Returns the completion status field (0 = success), or -1 on timeout.
int Execute(Controller* c, Queue* q, Command* cmd) {
  const uint16_t cid = q->next_cid++;
  cmd->dw[0] = (cmd->dw[0] & 0xffffu) | static_cast<uint32_t>(cid) << 16;
  volatile uint32_t* slot = q->sq + q->sq_tail * (kSqeSize / 4);
  for (int i = 0; i < 16; ++i) {
    slot[i] = cmd->dw[i];
  }
  q->sq_tail = (q->sq_tail + 1) % q->size;
  __sync_synchronize();
  *q->sq_doorbell = q->sq_tail;

  const uint64_t start = TimerGetTicks();
  volatile uint32_t* cqe = q->cq + q->cq_head * (kCqeSize / 4);
  while (((cqe[3] >> 16) & 1u) != q->phase) {
    if ((Read32(c, kRegCsts) & kCstsCfs) != 0 ||
        TimerGetTicks() - start > c->timeout_ticks) {
      return -1;
    }
    __asm__ volatile("pause");
  }
  const uint32_t dw3 = cqe[3];
  q->cq_head = (q->cq_head + 1) % q->size;
  if (q->cq_head == 0) {
    q->phase ^= 1u;
  }
  *q->cq_doorbell = q->cq_head;
  if ((dw3 & 0xffffu) != cid) {
    return -1;
  }
  return static_cast<int>(dw3 >> 17);
}

Command MakeCommand(uint8_t opcode, uint32_t nsid, unsigned long long prp1,
                    unsigned long long prp2) {
  Command c = {};
  c.dw[0] = opcode;
  c.dw[1] = nsid;
  c.dw[6] = static_cast<uint32_t>(prp1);
  c.dw[7] = static_cast<uint32_t>(prp1 >> 32);
  c.dw[8] = static_cast<uint32_t>(prp2);
  c.dw[9] = static_cast<uint32_t>(prp2 >> 32);
  return c;
}

bool Identify(Controller* c, uint32_t cns, uint32_t nsid,
              unsigned long long phys) {
  Command cmd = MakeCommand(kAdminIdentify, nsid, phys, 0);
  cmd.dw[10] = cns;
  return Execute(c, &c->admin, &cmd) == 0;
}

bool DoTransfer(Controller* c, uint64_t lba, uint32_t sectors, bool write) {
  const uint32_t bytes = sectors * c->device.sector_size;
  const unsigned long long prp2 = bytes <= kPageSize ? 0
                                  : bytes <= 2 * kPageSize ? c->data_phys[1]
                                                           : c->prp_list_phys;
  Command cmd = MakeCommand(write ? kIoWrite : kIoRead, c->nsid,
                            c->data_phys[0], prp2);
  cmd.dw[10] = static_cast<uint32_t>(lba);
  cmd.dw[11] = static_cast<uint32_t>(lba >> 32);
  cmd.dw[12] = sectors - 1;
  return Execute(c, &c->io, &cmd) == 0;
}

// Copies between buf and the bounce pages, which are not contiguous.
void CopyBounce(Controller* c, uint8_t* buf, uint32_t bytes, bool to_bounce) {
  for (uint32_t off = 0; off < bytes; off += kPageSize) {
    const uint32_t len = bytes - off < kPageSize ? bytes - off : kPageSize;
    uint8_t* page = c->data_virt[off / kPageSize];
    if (to_bounce) {
      memcpy(page, buf + off, len);
    } else {
      memcpy(buf + off, page, len);
    }
  }
}

// Data moves through driver-owned bounce pages, so callers may pass any
// buffer; larger requests are split into chunks of at most max_transfer.
bool Transfer(Controller* c, uint64_t lba, uint32_t count, uint8_t* buf, bool write) {
  const uint32_t ss = c->device.sector_size;
  if (lba >= c->device.sector_count || count > c->device.sector_count - lba) {
    return false;
  }
  const uint32_t max_sectors = c->max_transfer / ss;
  while (count > 0) {
    const uint32_t n = count < max_sectors ? count : max_sectors;
    const uint32_t bytes = n * ss;
    if (write) {
      CopyBounce(c, buf, bytes, true);
    }
    if (!DoTransfer(c, lba, n, write)) {
      return false;
    }
    if (!write) {
      CopyBounce(c, buf, bytes, false);
    }
    lba += n;
    count -= n;
    buf += bytes;
  }
  return true;
}

bool BlockRead(BlockDevice* dev, uint64_t lba, uint32_t count, void* buf) {
  Controller* c = static_cast<Controller*>(dev->ctx);
  MutexLock lock(c->io_mutex);
  return Transfer(c, lba, count, static_cast<uint8_t*>(buf), false);
}

bool BlockWrite(BlockDevice* dev, uint64_t lba, uint32_t count,
                const void* buf) {
  Controller* c = static_cast<Controller*>(dev->ctx);
  MutexLock lock(c->io_mutex);
  return Transfer(c, lba, count,
                  const_cast<uint8_t*>(static_cast<const uint8_t*>(buf)),
                  true);
}

bool BlockFlush(BlockDevice* dev) {
  Controller* c = static_cast<Controller*>(dev->ctx);
  MutexLock lock(c->io_mutex);
  Command cmd = MakeCommand(kIoFlush, c->nsid, 0, 0);
  return Execute(c, &c->io, &cmd) == 0;
}

bool ResetAndEnable(Controller* c) {
  if ((Read32(c, kRegCc) & kCcEn) != 0) {
    Write32(c, kRegCc, 0);
  }
  if (!WaitReady(c, false)) {
    return false;
  }
  Write32(c, kRegIntms, 0xffffffffu);

  volatile uint32_t* asq;
  volatile uint32_t* acq;
  const unsigned long long asq_phys = AllocZeroedPage(&asq);
  const unsigned long long acq_phys = AllocZeroedPage(&acq);
  if (asq_phys == 0 || acq_phys == 0) {
    return false;
  }
  InitQueue(c, &c->admin, kAdminQueueId, kAdminQueueSize);
  c->admin.sq = asq;
  c->admin.cq = acq;
  Write32(c, kRegAqa, (kAdminQueueSize - 1) << 16 | (kAdminQueueSize - 1));
  Write64(c, kRegAsq, asq_phys);
  Write64(c, kRegAcq, acq_phys);
  Write32(c, kRegCc, kCcEn | kCcIosqes | kCcIocqes);
  return WaitReady(c, true);
}

bool CreateIoQueues(Controller* c, uint32_t entries) {
  volatile uint32_t* sq;
  volatile uint32_t* cq;
  const unsigned long long sq_phys = AllocZeroedPage(&sq);
  const unsigned long long cq_phys = AllocZeroedPage(&cq);
  if (sq_phys == 0 || cq_phys == 0) {
    return false;
  }
  InitQueue(c, &c->io, kIoQueueId, entries);
  c->io.sq = sq;
  c->io.cq = cq;

  const uint32_t qdw10 = (entries - 1) << 16 | kIoQueueId;
  Command cmd = MakeCommand(kAdminCreateCq, 0, cq_phys, 0);
  cmd.dw[10] = qdw10;
  cmd.dw[11] = 1;  // physically contiguous, interrupts disabled
  if (Execute(c, &c->admin, &cmd) != 0) {
    return false;
  }
  cmd = MakeCommand(kAdminCreateSq, 0, sq_phys, 0);
  cmd.dw[10] = qdw10;
  cmd.dw[11] = static_cast<uint32_t>(kIoQueueId) << 16 | 1;
  return Execute(c, &c->admin, &cmd) == 0;
}

bool InitController(const PciDevice* dev, Controller* c) {
  const PciBar& bar = dev->bars[0];
  if (bar.type != PciBarType::kMemory || bar.size == 0) {
    printk("nvme: BAR0 is not memory\n");
    return false;
  }
  PciClaim(*dev);
  PciEnableMemoryAndBusMaster(*dev);
  c->regs = static_cast<volatile uint8_t*>(MapMmio(bar.base, bar.size));

  const uint64_t cap = Read64(c, 0x00);
  const uint32_t mqes = (cap & 0xffff) + 1;
  const uint32_t cap_to = (cap >> 24) & 0xff;
  c->doorbell_stride = 4u << ((cap >> 32) & 0xf);
  if (((cap >> 48) & 0xf) != 0) {
    printk("nvme: 4 KiB pages unsupported\n");
    return false;
  }
  // CAP.TO is in 500 ms units
  c->timeout_ticks =
      static_cast<uint64_t>(cap_to ? cap_to : 1) * TimerFrequency() / 2 + 1;

  if (!ResetAndEnable(c)) {
    printk("nvme: controller enable failed (csts=0x%x)\n", Read32(c, kRegCsts));
    return false;
  }

  volatile uint32_t* idv;
  const unsigned long long id_phys = AllocZeroedPage(&idv);
  volatile uint32_t* prp_list;
  c->prp_list_phys = AllocZeroedPage(&prp_list);
  bool bounce_ok = id_phys != 0 && c->prp_list_phys != 0;
  for (uint32_t i = 0; bounce_ok && i < kBouncePages; ++i) {
    c->data_phys[i] = AllocZeroedPage(nullptr);
    bounce_ok = c->data_phys[i] != 0;
    if (bounce_ok) {
      c->data_virt[i] = static_cast<uint8_t*>(PhysToVirt(c->data_phys[i]));
    }
  }
  if (!bounce_ok) {
    printk("nvme: out of memory\n");
    return false;
  }
  for (uint32_t i = 1; i < kBouncePages; ++i) {
    reinterpret_cast<volatile uint64_t*>(prp_list)[i - 1] = c->data_phys[i];
  }
  const uint8_t* id = static_cast<const uint8_t*>(PhysToVirt(id_phys));

  if (!Identify(c, 1, 0, id_phys)) {
    printk("nvme: identify controller failed\n");
    return false;
  }
  memcpy(c->model, id + 24, 40);
  c->model[40] = '\0';
  for (int i = 39; i >= 0 && (c->model[i] == ' ' || c->model[i] == '\0'); --i) {
    c->model[i] = '\0';
  }
  const uint8_t mdts = id[77];
  c->max_transfer = kMaxTransfer;
  if (mdts != 0 && (kPageSize << mdts) < kMaxTransfer) {
    c->max_transfer = kPageSize << mdts;
  }

  if (!Identify(c, 2, 0, id_phys)) {
    printk("nvme: identify namespace list failed\n");
    return false;
  }
  c->nsid = idv[0];
  if (c->nsid == 0) {
    printk("nvme: no active namespace\n");
    return false;
  }
  if (!Identify(c, 0, c->nsid, id_phys)) {
    printk("nvme: identify namespace failed\n");
    return false;
  }
  const uint64_t nsze = idv[0] | static_cast<uint64_t>(idv[1]) << 32;
  const uint8_t flbas = id[26];
  const uint32_t lbaf = idv[(128 + 4 * (flbas & 0xf)) / 4];
  const uint32_t lbads = (lbaf >> 16) & 0xff;
  if ((flbas & 0x10) != 0 || (lbaf & 0xffff) != 0 || lbads < 9 ||
      (1u << lbads) > kPageSize) {
    printk("nvme: unsupported LBA format\n");
    return false;
  }

  if (!CreateIoQueues(c, mqes < kIoQueueSize ? mqes : kIoQueueSize)) {
    printk("nvme: I/O queue creation failed\n");
    return false;
  }

  c->name[0] = 'n';
  c->name[1] = 'v';
  c->name[2] = 'm';
  c->name[3] = 'e';
  c->name[4] = static_cast<char>('0' + (c - g_controllers));
  c->name[5] = 'n';
  c->name[6] = '1';
  c->name[7] = '\0';
  c->device = {c->name,  1u << lbads, nsze,        BlockRead,
               BlockWrite, c,          BlockFlush, c->model};
  RegisterBlockDevice(&c->device);
  printk("%s: nsid=%u %lu sectors x %u B, mqes=%u\n", c->name, c->nsid,
         nsze, c->device.sector_size, mqes);
  return true;
}

}  // namespace

bool InitializeNvme() {
  bool found = false;
  for (int i = 0; i < PciDeviceCount() && g_controller_count < kMaxControllers;
       ++i) {
    const PciDevice& dev = PciDeviceAt(i);
    if (dev.class_code != 0x01 || dev.subclass != 0x08 || dev.prog_if != 0x02) {
      continue;
    }
    if (InitController(&dev, &g_controllers[g_controller_count])) {
      ++g_controller_count;
      found = true;
    }
  }
  return found;
}
