#pragma once

#include <cstdint>

#include "block/block.hpp"

// Formats the whole device as FAT32 with 4 KiB clusters (one cluster per
// sector on 4 KiB-sector devices). hidden_sectors is the device's first LBA on
// its parent disk. Returns false if the geometry does not fit FAT32 or an
// I/O error occurs. Uses a static buffer: not reentrant.
bool FatFormat(BlockDevice* dev, uint32_t hidden_sectors, const char* label,
               uint32_t serial);
