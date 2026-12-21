#include "block/partition.hpp"

#include <cstdint>
#include <cstring>

#include "block/block.hpp"
#include "lib/crc32.hpp"
#include "shell/printk.hpp"

namespace {

constexpr int kMaxPartitions = 24;
constexpr uint32_t kChunkBytes = 4096;
constexpr uint32_t kGptHeaderMin = 92;
constexpr uint32_t kGptEntryMin = 128;
constexpr uint8_t kMbrTypeProtective = 0xee;

struct Partition {
  bool used;
  char name[24];
  BlockDevice dev;
  BlockDevice* parent;
  uint64_t first_lba;
  uint8_t guid[16];  // GPT unique GUID, zero for MBR
};

Partition g_partitions[kMaxPartitions];

uint8_t g_buf[kChunkBytes];

uint16_t Le16(const uint8_t* p) { return p[0] | p[1] << 8; }

uint32_t Le32(const uint8_t* p) {
  return Le16(p) | static_cast<uint32_t>(Le16(p + 2)) << 16;
}

uint64_t Le64(const uint8_t* p) {
  return Le32(p) | static_cast<uint64_t>(Le32(p + 4)) << 32;
}

bool PartRead(BlockDevice* dev, uint64_t lba, uint32_t count, void* buf) {
  const Partition* p = static_cast<Partition*>(dev->ctx);
  if (lba >= dev->sector_count || count > dev->sector_count - lba) {
    return false;
  }
  return p->parent->read(p->parent, p->first_lba + lba, count, buf);
}

bool PartWrite(BlockDevice* dev, uint64_t lba, uint32_t count,
               const void* buf) {
  const Partition* p = static_cast<Partition*>(dev->ctx);
  if (lba >= dev->sector_count || count > dev->sector_count - lba) {
    return false;
  }
  return p->parent->write(p->parent, p->first_lba + lba, count, buf);
}

bool PartFlush(BlockDevice* dev) {
  const Partition* p = static_cast<Partition*>(dev->ctx);
  return FlushBlockDevice(p->parent);
}

void AppendUint(char* out, int* n, unsigned v) {
  char tmp[10];
  int len = 0;
  do {
    tmp[len++] = static_cast<char>('0' + v % 10);
    v /= 10;
  } while (v != 0);
  while (len > 0) {
    out[(*n)++] = tmp[--len];
  }
}

void AddPartition(BlockDevice* disk, unsigned slot, uint64_t first,
                  uint64_t sectors, const uint8_t* guid) {
  if (sectors == 0 || first >= disk->sector_count ||
      sectors > disk->sector_count - first) {
    printk("part: %s slot %u ignored (bad range)\n", disk->name, slot);
    return;
  }
  Partition* p = nullptr;
  for (Partition& c : g_partitions) {
    if (!c.used) {
      p = &c;
      break;
    }
  }
  if (p == nullptr) {
    printk("part: partition table full\n");
    return;
  }
  int n = 0;
  for (const char* s = disk->name; *s != '\0' && n < 16; ++s) {
    p->name[n++] = *s;
  }
  p->name[n++] = 'p';
  AppendUint(p->name, &n, slot);
  p->name[n] = '\0';
  p->parent = disk;
  p->first_lba = first;
  if (guid != nullptr) {
    memcpy(p->guid, guid, sizeof(p->guid));
  } else {
    memset(p->guid, 0, sizeof(p->guid));
  }
  p->dev = {p->name, disk->sector_size, sectors, PartRead, PartWrite, p,
            PartFlush};
  if (!RegisterBlockDevice(&p->dev)) {
    printk("part: block device table full\n");
    return;
  }
  p->used = true;
  printk("%s: lba %lu + %lu sectors\n", p->name, first, sectors);
}

bool ReadChunk(BlockDevice* disk, uint64_t lba) {
  return disk->read(disk, lba, kChunkBytes / disk->sector_size, g_buf);
}

// Returns false if the disk has no valid GPT header and entry array.
bool ScanGpt(BlockDevice* disk) {
  const uint32_t ss = disk->sector_size;
  if (!disk->read(disk, 1, 1, g_buf)) {
    return false;
  }
  static const char kSig[8] = {'E', 'F', 'I', ' ', 'P', 'A', 'R', 'T'};
  if (memcmp(g_buf, kSig, 8) != 0) {
    return false;
  }
  const uint32_t header_size = Le32(g_buf + 12);
  if (header_size < kGptHeaderMin || header_size > ss) {
    return false;
  }
  const uint32_t header_crc = Le32(g_buf + 16);
  memset(g_buf + 16, 0, 4);
  if (Crc32(g_buf, header_size) != header_crc ||
      Le64(g_buf + 24) != 1) {
    return false;
  }
  const uint64_t first_usable = Le64(g_buf + 40);
  const uint64_t last_usable = Le64(g_buf + 48);
  const uint64_t entries_lba = Le64(g_buf + 72);
  const uint32_t entry_count = Le32(g_buf + 80);
  const uint32_t entry_size = Le32(g_buf + 84);
  const uint32_t entries_crc = Le32(g_buf + 88);
  if (entry_size < kGptEntryMin || kChunkBytes % entry_size != 0 ||
      entry_count == 0 || entry_count > 1024 || entries_lba < 2 ||
      first_usable > last_usable || last_usable >= disk->sector_count) {
    return false;
  }
  const uint64_t total = static_cast<uint64_t>(entry_count) * entry_size;
  if (entries_lba + (total + ss - 1) / ss > disk->sector_count) {
    return false;
  }

  uint32_t crc = ~0u;
  for (uint64_t off = 0; off < total; off += kChunkBytes) {
    if (!ReadChunk(disk, entries_lba + off / ss)) {
      return false;
    }
    const uint64_t left = total - off;
    crc = Crc32Update(crc, g_buf, left < kChunkBytes ? left : kChunkBytes);
  }
  if (~crc != entries_crc) {
    return false;
  }

  for (uint64_t off = 0; off < total; off += kChunkBytes) {
    if (!ReadChunk(disk, entries_lba + off / ss)) {
      return false;
    }
    for (uint32_t i = 0; i < kChunkBytes && off + i < total; i += entry_size) {
      const uint8_t* e = g_buf + i;
      bool used = false;
      for (int k = 0; k < 16; ++k) {
        used = used || e[k] != 0;
      }
      if (!used) {
        continue;
      }
      const uint64_t first = Le64(e + 32);
      const uint64_t last = Le64(e + 40);
      if (first < first_usable || last > last_usable || last < first) {
        printk("part: %s slot %lu ignored (bad range)\n", disk->name,
               (off + i) / entry_size + 1);
        continue;
      }
      AddPartition(disk, static_cast<unsigned>((off + i) / entry_size + 1),
                   first, last - first + 1, e + 16);
    }
  }
  return true;
}

void ScanMbr(BlockDevice* disk) {
  if (!disk->read(disk, 0, 1, g_buf) || g_buf[510] != 0x55 ||
      g_buf[511] != 0xaa) {
    return;
  }
  uint8_t table[64];
  memcpy(table, g_buf + 446, sizeof(table));
  for (int i = 0; i < 4; ++i) {
    if ((table[16 * i] & 0x7f) != 0) {
      return;
    }
  }
  for (int i = 0; i < 4; ++i) {
    const uint8_t* e = table + 16 * i;
    const uint8_t type = e[4];
    if (type == 0 || type == 0x05 || type == 0x0f || type == 0x85) {
      continue;
    }
    AddPartition(disk, i + 1, Le32(e + 8), Le32(e + 12), nullptr);
  }
}

bool HasProtectiveMbr(BlockDevice* disk) {
  if (!disk->read(disk, 0, 1, g_buf) || g_buf[510] != 0x55 ||
      g_buf[511] != 0xaa) {
    return false;
  }
  for (int i = 0; i < 4; ++i) {
    if (g_buf[446 + 16 * i + 4] == kMbrTypeProtective) {
      return true;
    }
  }
  return false;
}

void ScanDisk(BlockDevice* disk) {
  if (disk->sector_count < 3) {
    return;
  }
  if (HasProtectiveMbr(disk)) {
    if (!ScanGpt(disk)) {
      printk("part: %s has an invalid GPT\n", disk->name);
    }
  } else {
    ScanMbr(disk);
  }
}

}  // namespace

void InitializePartitions() {
  const int disks = BlockDeviceCount();
  for (int i = 0; i < disks; ++i) {
    ScanDisk(BlockDeviceAt(i));
  }
}

void RescanPartitions(BlockDevice* disk) {
  for (Partition& p : g_partitions) {
    if (p.used && p.parent == disk) {
      UnregisterBlockDevice(&p.dev);
      p.used = false;
    }
  }
  ScanDisk(disk);
}

const BlockDevice* PartitionParent(const BlockDevice* dev) {
  for (const Partition& p : g_partitions) {
    if (p.used && &p.dev == dev) {
      return p.parent;
    }
  }
  return nullptr;
}

bool PartitionGuid(const BlockDevice* dev, uint8_t guid[16]) {
  for (const Partition& p : g_partitions) {
    if (p.used && &p.dev == dev) {
      memcpy(guid, p.guid, sizeof(p.guid));
      return true;
    }
  }
  return false;
}
