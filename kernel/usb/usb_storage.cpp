#include "usb/usb_storage.hpp"

#include <cstring>

#include "block/block.hpp"
#include "interrupt/timer.hpp"
#include "memory/memory.hpp"
#include "shell/printk.hpp"
#include "task/task.hpp"

namespace {

constexpr int kMaxStorage = 4;
constexpr uint32_t kBouncePages = 16;
constexpr uint32_t kPageBytes = 4096;
constexpr uint32_t kCswOffset = 64;
constexpr uint32_t kCbwSize = 31;
constexpr uint32_t kCswSize = 13;
constexpr uint32_t kCbwSignature = 0x43425355;
constexpr uint32_t kCswSignature = 0x53425355;
constexpr uint32_t kTransferTimeoutMs = 5000;
constexpr int kReadyAttempts = 20;
constexpr uint32_t kReadyWaitMs = 500;
constexpr uint32_t kMinBlockSize = 512;
constexpr uint32_t kInquiryLength = 36;
constexpr uint8_t kScsiTestUnitReady = 0x00;
constexpr uint8_t kScsiRequestSense = 0x03;
constexpr uint8_t kScsiInquiry = 0x12;
constexpr uint8_t kScsiReadCapacity10 = 0x25;
constexpr uint8_t kScsiRead10 = 0x28;
constexpr uint8_t kScsiWrite10 = 0x2a;
constexpr uint8_t kScsiSynchronizeCache10 = 0x35;
constexpr uint8_t kPeripheralDirectAccess = 0;

enum class Result { kOk, kCommandFailed, kBroken };

struct Storage {
  bool used;
  bool broken;
  XhciBulkDevice* dev;
  char name[8];
  char model[33];
  uint32_t block_size;
  uint64_t blocks;
  uint32_t tag;
  uint64_t cmd_phys;
  uint8_t* cmd;
  uint64_t data_phys[kBouncePages];
  uint8_t* data[kBouncePages];
  BlockDevice block;
};

Storage g_storage[kMaxStorage];
Mutex g_lock;

uint32_t Be32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

void PutBe32(uint8_t* p, uint32_t v) {
  p[0] = static_cast<uint8_t>(v >> 24);
  p[1] = static_cast<uint8_t>(v >> 16);
  p[2] = static_cast<uint8_t>(v >> 8);
  p[3] = static_cast<uint8_t>(v);
}

void ToPages(Storage* s, const uint8_t* linear, uint32_t length) {
  for (uint32_t off = 0, i = 0; off < length; off += kPageBytes, ++i) {
    memcpy(s->data[i], linear + off,
           length - off < kPageBytes ? length - off : kPageBytes);
  }
}

void FromPages(Storage* s, uint8_t* linear, uint32_t length) {
  for (uint32_t off = 0, i = 0; off < length; off += kPageBytes, ++i) {
    memcpy(linear + off, s->data[i],
           length - off < kPageBytes ? length - off : kPageBytes);
  }
}

// Bulk-only transport: CBW, optional data stage through the bounce pages, CSW.
Result Transport(Storage* s, const uint8_t* cdb, uint8_t cdb_length, bool in,
                 uint32_t length) {
  uint8_t* cbw = s->cmd;
  memset(cbw, 0, kCbwSize);
  const uint32_t tag = ++s->tag;
  memcpy(cbw, &kCbwSignature, 4);
  memcpy(cbw + 4, &tag, 4);
  memcpy(cbw + 8, &length, 4);
  cbw[12] = in ? 0x80 : 0;
  cbw[14] = cdb_length;
  memcpy(cbw + 15, cdb, cdb_length);
  const uint64_t csw_phys = s->cmd_phys + kCswOffset;
  if (!XhciBulkTransfer(s->dev, false, &s->cmd_phys, kCbwSize,
                        kTransferTimeoutMs) ||
      (length != 0 && !XhciBulkTransfer(s->dev, in, s->data_phys, length,
                                        kTransferTimeoutMs)) ||
      !XhciBulkTransfer(s->dev, true, &csw_phys, kCswSize,
                        kTransferTimeoutMs)) {
    return Result::kBroken;
  }
  const uint8_t* csw = s->cmd + kCswOffset;
  uint32_t signature;
  uint32_t csw_tag;
  memcpy(&signature, csw, 4);
  memcpy(&csw_tag, csw + 4, 4);
  if (signature != kCswSignature || csw_tag != tag || csw[12] > 1) {
    return Result::kBroken;
  }
  return csw[12] == 0 ? Result::kOk : Result::kCommandFailed;
}

bool Scsi(Storage* s, const uint8_t* cdb, uint8_t cdb_length, bool in,
          uint32_t length) {
  Result r = Transport(s, cdb, cdb_length, in, length);
  if (r == Result::kCommandFailed) {
    const uint8_t sense[6] = {kScsiRequestSense, 0, 0, 0, 18, 0};
    Transport(s, sense, sizeof(sense), true, 18);
    return false;
  }
  if (r == Result::kBroken) {
    s->broken = !XhciBulkRecover(s->dev);
    return false;
  }
  return true;
}

bool Read(BlockDevice* dev, uint64_t lba, uint32_t count, void* buf) {
  Storage* s = static_cast<Storage*>(dev->ctx);
  MutexLock lock(g_lock);
  const uint32_t per_command = kBouncePages * kPageBytes / s->block_size;
  uint8_t* out = static_cast<uint8_t*>(buf);
  while (count != 0 && !s->broken) {
    const uint32_t n = count < per_command ? count : per_command;
    uint8_t cdb[10] = {kScsiRead10};
    PutBe32(cdb + 2, static_cast<uint32_t>(lba));
    cdb[7] = static_cast<uint8_t>(n >> 8);
    cdb[8] = static_cast<uint8_t>(n);
    if (!Scsi(s, cdb, sizeof(cdb), true, n * s->block_size)) {
      return false;
    }
    FromPages(s, out, n * s->block_size);
    out += n * s->block_size;
    lba += n;
    count -= n;
  }
  return count == 0;
}

bool Write(BlockDevice* dev, uint64_t lba, uint32_t count, const void* buf) {
  Storage* s = static_cast<Storage*>(dev->ctx);
  MutexLock lock(g_lock);
  const uint32_t per_command = kBouncePages * kPageBytes / s->block_size;
  const uint8_t* in = static_cast<const uint8_t*>(buf);
  while (count != 0 && !s->broken) {
    const uint32_t n = count < per_command ? count : per_command;
    uint8_t cdb[10] = {kScsiWrite10};
    PutBe32(cdb + 2, static_cast<uint32_t>(lba));
    cdb[7] = static_cast<uint8_t>(n >> 8);
    cdb[8] = static_cast<uint8_t>(n);
    ToPages(s, in, n * s->block_size);
    if (!Scsi(s, cdb, sizeof(cdb), false, n * s->block_size)) {
      return false;
    }
    in += n * s->block_size;
    lba += n;
    count -= n;
  }
  return count == 0;
}

bool Flush(BlockDevice* dev) {
  Storage* s = static_cast<Storage*>(dev->ctx);
  MutexLock lock(g_lock);
  const uint8_t cdb[10] = {kScsiSynchronizeCache10};
  return !s->broken && Scsi(s, cdb, sizeof(cdb), false, 0);
}

bool AllocBuffers(Storage* s) {
  void* virt;
  if (!XhciAllocDmaPage(&s->cmd_phys, &virt)) {
    return false;
  }
  s->cmd = static_cast<uint8_t*>(virt);
  for (uint32_t i = 0; i < kBouncePages; ++i) {
    if (!XhciAllocDmaPage(&s->data_phys[i], &virt)) {
      return false;
    }
    s->data[i] = static_cast<uint8_t*>(virt);
  }
  return true;
}

bool ReadModel(Storage* s) {
  const uint8_t cdb[6] = {kScsiInquiry, 0, 0, 0, kInquiryLength, 0};
  if (!Scsi(s, cdb, sizeof(cdb), true, kInquiryLength)) {
    return false;
  }
  const uint8_t* inquiry = s->data[0];
  if ((inquiry[0] & 0x1f) != kPeripheralDirectAccess) {
    printk("usb: %s is not a disk (SCSI type %u)\n", s->name, inquiry[0] & 0x1f);
    return false;
  }
  int n = 0;
  for (int i = 8; i < 32; ++i) {
    const char c = static_cast<char>(inquiry[i]);
    const bool blank = c < ' ' || c > '~' || c == ' ';
    if (!(blank && (n == 0 || s->model[n - 1] == ' '))) {
      s->model[n++] = blank ? ' ' : c;
    }
  }
  while (n > 0 && s->model[n - 1] == ' ') {
    --n;
  }
  s->model[n] = '\0';
  return true;
}

bool WaitReady(Storage* s) {
  const uint8_t cdb[6] = {kScsiTestUnitReady};
  for (int i = 0; i < kReadyAttempts; ++i) {
    if (Scsi(s, cdb, sizeof(cdb), false, 0)) {
      return true;
    }
    if (s->broken) {
      return false;
    }
    SleepMs(kReadyWaitMs);
  }
  return false;
}

bool ReadCapacity(Storage* s) {
  const uint8_t cdb[10] = {kScsiReadCapacity10};
  if (!Scsi(s, cdb, sizeof(cdb), true, 8)) {
    return false;
  }
  const uint32_t last = Be32(s->data[0]);
  s->block_size = Be32(s->data[0] + 4);
  if (last == 0xffffffffu) {
    printk("usb: %s is larger than 2 TiB, unsupported\n", s->name);
    return false;
  }
  if (s->block_size < kMinBlockSize || s->block_size > kPageBytes ||
      (s->block_size & (s->block_size - 1)) != 0) {
    printk("usb: %s has an unsupported block size %u\n", s->name,
           s->block_size);
    return false;
  }
  s->blocks = static_cast<uint64_t>(last) + 1;
  return true;
}

}  // namespace

bool UsbStorageAttach(XhciBulkDevice* dev) {
  Storage* s = nullptr;
  int index = 0;
  for (; index < kMaxStorage; ++index) {
    if (!g_storage[index].used) {
      s = &g_storage[index];
      break;
    }
  }
  if (s == nullptr) {
    printk("usb: storage table full\n");
    return false;
  }
  s->dev = dev;
  s->broken = false;
  snprintk(s->name, sizeof(s->name), "usb%d", index);
  MutexLock lock(g_lock);
  if (!AllocBuffers(s)) {
    printk("usb: out of memory for %s\n", s->name);
    return false;
  }
  if (!ReadModel(s) || !WaitReady(s) || !ReadCapacity(s)) {
    printk("usb: %s did not become a usable disk\n", s->name);
    return false;
  }
  const uint8_t cdb[10] = {kScsiSynchronizeCache10};
  const bool cache = Scsi(s, cdb, sizeof(cdb), false, 0);
  s->block = {s->name, s->block_size, s->blocks, Read, Write, s,
              cache ? Flush : nullptr, s->model};
  if (!RegisterBlockDevice(&s->block)) {
    printk("usb: block device table full\n");
    return false;
  }
  s->used = true;
  printk("usb: %s \"%s\" %lu MB (%lu sectors x %u B)%s\n", s->name, s->model,
         s->blocks * s->block_size >> 20, s->blocks, s->block_size,
         cache ? "" : ", no cache flush");
  return true;
}
