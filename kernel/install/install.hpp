#pragma once

#include <cstdint>

#include "block/block.hpp"
#include "boot_info.hpp"
#include "shell/output.hpp"

struct InstallReport {
  const char* partition;
  uint64_t esp_first_lba;
  uint64_t esp_sectors;
  uint32_t files;
  uint64_t bytes;
  bool mounted_root;
};

// Remembers the file images the loader left in memory.
void InstallSetImages(const BootFile& kernel, const BootFile& loader);

// Wipes `disk` and makes it a KEMOS-only boot disk: GPT with one 512 MiB EFI
// System Partition at 1 MiB, FAT32, \kernel.elf, \EFI\BOOT\BOOTX64.EFI and
// /bin/<program>. The rest of the disk stays unpartitioned. Returns nullptr
// on success, otherwise an error message and its kind; the disk may already
// be wiped then. Task context only.
const char* Install(BlockDevice* disk, InstallReport* report, ErrorKind* kind);
