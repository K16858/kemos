#pragma once

#include <cstdint>

#include "block/block.hpp"

// Formats the whole device as FAT32 (4 KiB clusters, growing to 32 KiB on
// large devices; at most 2^32 - 1 sectors). hidden_sectors is the device's first LBA on
// its parent disk. Returns false if the geometry does not fit FAT32 or an
// I/O error occurs. Uses a static buffer: not reentrant.
bool FatFormat(BlockDevice* dev, uint32_t hidden_sectors, const char* label,
               uint32_t serial);
