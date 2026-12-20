#pragma once

#include <cstdint>

#include "block/block.hpp"

// All functions need a 512 to 4096 byte sector size and use a static buffer:
// they are not reentrant.

// Zeroes the protective MBR and both GPT copies.
bool GptWipe(BlockDevice* disk);

// Writes a protective MBR and primary and backup GPTs holding one EFI System
// Partition at [first_lba, first_lba + sectors).
bool GptWriteEsp(BlockDevice* disk, uint64_t first_lba, uint64_t sectors,
                 const uint8_t disk_guid[16], const uint8_t part_guid[16]);

// True if both headers and both entry arrays carry correct CRCs and point at
// each other.
bool GptVerify(BlockDevice* disk);
