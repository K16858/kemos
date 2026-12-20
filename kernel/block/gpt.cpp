#include "block/gpt.hpp"

#include <cstring>

#include "lib/crc32.hpp"

namespace {

constexpr uint32_t kEntriesBytes = 128 * 128;
constexpr uint32_t kHeaderBytes = 92;
constexpr uint32_t kMaxSector = 4096;

const uint8_t kEspType[16] = {0x28, 0x73, 0x2a, 0xc1, 0x1f, 0xf8, 0xd2, 0x11,
                              0xba, 0x4b, 0x00, 0xa0, 0xc9, 0x3e, 0xc9, 0x3b};
const char kName[] = "EFI System";

uint8_t g_entries[kEntriesBytes];
uint8_t g_sector[kMaxSector];

void Put16(uint8_t* p, uint32_t v) {
  p[0] = static_cast<uint8_t>(v);
  p[1] = static_cast<uint8_t>(v >> 8);
}

void Put32(uint8_t* p, uint32_t v) {
  Put16(p, v);
  Put16(p + 2, v >> 16);
}

void Put64(uint8_t* p, uint64_t v) {
  Put32(p, static_cast<uint32_t>(v));
  Put32(p + 4, static_cast<uint32_t>(v >> 32));
}

uint32_t Get32(const uint8_t* p) {
  return p[0] | p[1] << 8 | p[2] << 16 | static_cast<uint32_t>(p[3]) << 24;
}

uint64_t Get64(const uint8_t* p) {
  return Get32(p) | static_cast<uint64_t>(Get32(p + 4)) << 32;
}

bool ValidSector(const BlockDevice* disk) {
  return disk->sector_size >= 512 && disk->sector_size <= kMaxSector &&
         disk->sector_count >= 3 + 2 * (kEntriesBytes / disk->sector_size);
}

uint64_t EntrySectors(const BlockDevice* disk) {
  return kEntriesBytes / disk->sector_size;
}

uint64_t BackupEntriesLba(const BlockDevice* disk) {
  return disk->sector_count - 1 - EntrySectors(disk);
}

bool WriteHeader(BlockDevice* disk, uint64_t my, uint64_t other,
                 uint64_t entries_lba, const uint8_t disk_guid[16]) {
  const uint64_t es = EntrySectors(disk);
  memset(g_sector, 0, disk->sector_size);
  memcpy(g_sector, "EFI PART", 8);
  Put32(g_sector + 8, 0x00010000);
  Put32(g_sector + 12, kHeaderBytes);
  Put64(g_sector + 24, my);
  Put64(g_sector + 32, other);
  Put64(g_sector + 40, 2 + es);
  Put64(g_sector + 48, disk->sector_count - 2 - es);
  memcpy(g_sector + 56, disk_guid, 16);
  Put64(g_sector + 72, entries_lba);
  Put32(g_sector + 80, 128);
  Put32(g_sector + 84, 128);
  Put32(g_sector + 88, Crc32(g_entries, kEntriesBytes));
  Put32(g_sector + 16, Crc32(g_sector, kHeaderBytes));
  return disk->write(disk, my, 1, g_sector);
}

bool CheckHeader(BlockDevice* disk, uint64_t my, uint64_t other,
                 uint64_t entries_lba) {
  if (!disk->read(disk, my, 1, g_sector) ||
      memcmp(g_sector, "EFI PART", 8) != 0 ||
      Get32(g_sector + 12) != kHeaderBytes ||
      Get64(g_sector + 24) != my || Get64(g_sector + 32) != other ||
      Get64(g_sector + 72) != entries_lba || Get32(g_sector + 80) != 128 ||
      Get32(g_sector + 84) != 128) {
    return false;
  }
  const uint32_t header_crc = Get32(g_sector + 16);
  const uint32_t entries_crc = Get32(g_sector + 88);
  Put32(g_sector + 16, 0);
  if (Crc32(g_sector, kHeaderBytes) != header_crc) {
    return false;
  }
  return disk->read(disk, entries_lba, static_cast<uint32_t>(EntrySectors(disk)),
                    g_entries) &&
         Crc32(g_entries, kEntriesBytes) == entries_crc;
}

bool WriteZeros(BlockDevice* disk, uint64_t lba, uint64_t sectors) {
  memset(g_sector, 0, disk->sector_size);
  for (uint64_t i = 0; i < sectors; ++i) {
    if (!disk->write(disk, lba + i, 1, g_sector)) {
      return false;
    }
  }
  return true;
}

}  // namespace

bool GptWipe(BlockDevice* disk) {
  if (!ValidSector(disk)) {
    return false;
  }
  const uint64_t es = EntrySectors(disk);
  return WriteZeros(disk, 0, 2 + es) &&
         WriteZeros(disk, BackupEntriesLba(disk), 1 + es) &&
         FlushBlockDevice(disk);
}

bool GptWriteEsp(BlockDevice* disk, uint64_t first_lba, uint64_t sectors,
                 const uint8_t disk_guid[16], const uint8_t part_guid[16]) {
  if (!ValidSector(disk)) {
    return false;
  }
  const uint64_t es = EntrySectors(disk);
  if (sectors == 0 || first_lba < 2 + es ||
      first_lba + sectors > disk->sector_count - 1 - es) {
    return false;
  }

  memset(g_entries, 0, kEntriesBytes);
  memcpy(g_entries, kEspType, 16);
  memcpy(g_entries + 16, part_guid, 16);
  Put64(g_entries + 32, first_lba);
  Put64(g_entries + 40, first_lba + sectors - 1);
  for (uint32_t i = 0; i < sizeof(kName) - 1; ++i) {
    Put16(g_entries + 56 + 2 * i, static_cast<uint8_t>(kName[i]));
  }

  memset(g_sector, 0, disk->sector_size);
  uint8_t* mbr = g_sector + 446;
  mbr[2] = 0x02;
  mbr[4] = 0xee;
  mbr[5] = mbr[6] = mbr[7] = 0xff;
  Put32(mbr + 8, 1);
  const uint64_t span = disk->sector_count - 1;
  Put32(mbr + 12, span > 0xffffffffull ? 0xffffffffu
                                       : static_cast<uint32_t>(span));
  g_sector[510] = 0x55;
  g_sector[511] = 0xaa;
  return disk->write(disk, 0, 1, g_sector) &&
         disk->write(disk, 2, static_cast<uint32_t>(es), g_entries) &&
         WriteHeader(disk, 1, disk->sector_count - 1, 2, disk_guid) &&
         disk->write(disk, BackupEntriesLba(disk), static_cast<uint32_t>(es),
                     g_entries) &&
         WriteHeader(disk, disk->sector_count - 1, 1, BackupEntriesLba(disk),
                     disk_guid) &&
         FlushBlockDevice(disk);
}

bool GptVerify(BlockDevice* disk) {
  return ValidSector(disk) &&
         CheckHeader(disk, 1, disk->sector_count - 1, 2) &&
         CheckHeader(disk, disk->sector_count - 1, 1, BackupEntriesLba(disk));
}
