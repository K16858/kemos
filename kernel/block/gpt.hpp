#pragma once

#include <cstdint>

#include "block/block.hpp"

// All functions need a 512 to 4096 byte sector size and use a static buffer:
// they are not reentrant.

// Zeroes the protective MBR and both GPT copies.
bool GptWipe(BlockDevice* disk);

enum class GptKind { kEsp, kData };

struct GptPartition {
  GptKind kind;
  uint64_t first_lba;
  uint64_t sectors;
  uint8_t guid[16];
};

// Writes a protective MBR and primary and backup GPTs holding `count`
// partitions in ascending, non-overlapping order (an EFI System Partition
// or a basic data partition each).
bool GptWrite(BlockDevice* disk, const uint8_t disk_guid[16],
              const GptPartition* parts, int count);

// True if both headers and both entry arrays carry correct CRCs and point at
// each other.
bool GptVerify(BlockDevice* disk);
