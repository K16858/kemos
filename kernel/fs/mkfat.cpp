#include "fs/mkfat.hpp"

#include <cstring>

namespace {

constexpr uint64_t kGiB = 1024ull * 1024 * 1024;
constexpr uint32_t kReserved = 32;
constexpr uint32_t kFsInfoSector = 1;
constexpr uint32_t kBackupSector = 6;
constexpr uint32_t kMinClusters = 65525;
constexpr uint32_t kMaxClusters = 0x0ffffff5;
constexpr uint32_t kChunkBytes = 65536;
constexpr uint8_t kAttrVolumeId = 0x08;

uint8_t g_buf[kChunkBytes];

void Put16(uint8_t* p, uint32_t v) {
  p[0] = static_cast<uint8_t>(v);
  p[1] = static_cast<uint8_t>(v >> 8);
}

void Put32(uint8_t* p, uint32_t v) {
  Put16(p, v);
  Put16(p + 2, v >> 16);
}

// Keeps the FAT small: 4 KiB clusters up to 32 GiB, then doubling per
// doubling of the device up to 32 KiB. The 28-bit cluster limit then holds up
// to the 2 TiB a 32-bit sector count addresses.
uint32_t ClusterBytes(uint64_t device_bytes) {
  uint32_t bytes = 4096;
  for (uint64_t limit = 32 * kGiB; device_bytes > limit && bytes < 32768;
       limit *= 2) {
    bytes *= 2;
  }
  return bytes;
}

bool WriteZeros(BlockDevice* dev, uint64_t lba, uint64_t sectors) {
  const uint32_t chunk = kChunkBytes / dev->sector_size;
  memset(g_buf, 0, kChunkBytes);
  while (sectors > 0) {
    const uint32_t n = sectors < chunk ? static_cast<uint32_t>(sectors) : chunk;
    if (!dev->write(dev, lba, n, g_buf)) {
      return false;
    }
    lba += n;
    sectors -= n;
  }
  return true;
}

}  // namespace

bool FatFormat(BlockDevice* dev, uint32_t hidden_sectors, const char* label,
               uint32_t serial) {
  const uint32_t ss = dev->sector_size;
  if (ss < 512 || ss > 4096 || dev->sector_count > 0xffffffffull) {
    return false;
  }
  const uint32_t total = static_cast<uint32_t>(dev->sector_count);
  const uint32_t spc = ClusterBytes(dev->sector_count * ss) / ss;

  uint32_t fat_sectors = 1;
  uint32_t clusters;
  for (;;) {
    if (total <= kReserved + 2 * fat_sectors) {
      return false;
    }
    clusters = (total - kReserved - 2 * fat_sectors) / spc;
    const uint32_t need = ((clusters + 2) * 4 + ss - 1) / ss;
    if (need <= fat_sectors) {
      break;
    }
    fat_sectors = need;
  }
  if (clusters < kMinClusters || clusters > kMaxClusters) {
    return false;
  }
  const uint32_t data_start = kReserved + 2 * fat_sectors;

  if (!WriteZeros(dev, 0, data_start + spc)) {
    return false;
  }

  uint8_t* bs = g_buf;
  memset(bs, 0, ss);
  bs[0] = 0xeb;
  bs[1] = 0x58;
  bs[2] = 0x90;
  memcpy(bs + 3, "KEMOS   ", 8);
  Put16(bs + 11, ss);
  bs[13] = static_cast<uint8_t>(spc);
  Put16(bs + 14, kReserved);
  bs[16] = 2;
  bs[21] = 0xf8;
  Put16(bs + 24, 32);
  Put16(bs + 26, 64);
  Put32(bs + 28, hidden_sectors);
  Put32(bs + 32, total);
  Put32(bs + 36, fat_sectors);
  Put32(bs + 44, 2);
  Put16(bs + 48, kFsInfoSector);
  Put16(bs + 50, kBackupSector);
  bs[64] = 0x80;
  bs[66] = 0x29;
  Put32(bs + 67, serial);
  memset(bs + 71, ' ', 11);
  char padded[11];
  memset(padded, ' ', sizeof(padded));
  const size_t label_len = strlen(label);
  memcpy(padded, label, label_len < 11 ? label_len : 11);
  memcpy(bs + 71, padded, sizeof(padded));
  memcpy(bs + 82, "FAT32   ", 8);
  bs[510] = 0x55;
  bs[511] = 0xaa;
  if (!dev->write(dev, 0, 1, bs) || !dev->write(dev, kBackupSector, 1, bs)) {
    return false;
  }

  uint8_t* info = g_buf;
  memset(info, 0, ss);
  Put32(info, 0x41615252);
  Put32(info + 484, 0x61417272);
  Put32(info + 488, clusters - 1);
  Put32(info + 492, 3);
  Put32(info + 508, 0xaa550000);
  if (!dev->write(dev, kFsInfoSector, 1, info) ||
      !dev->write(dev, kBackupSector + kFsInfoSector, 1, info)) {
    return false;
  }

  uint8_t* fat = g_buf;
  memset(fat, 0, ss);
  Put32(fat, 0x0ffffff8);
  Put32(fat + 4, 0x0fffffff);
  Put32(fat + 8, 0x0fffffff);
  if (!dev->write(dev, kReserved, 1, fat) ||
      !dev->write(dev, kReserved + fat_sectors, 1, fat)) {
    return false;
  }

  uint8_t* root = g_buf;
  memset(root, 0, ss);
  memcpy(root, padded, sizeof(padded));
  root[11] = kAttrVolumeId;
  return dev->write(dev, data_start, 1, root) && FlushBlockDevice(dev);
}
