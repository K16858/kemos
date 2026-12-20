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
void InstallSetImages(const BootFile& kernel, const BootFile& loader,
                      const BootFile& sdk);

// Wipes `disk` and makes it a KEMOS-only boot disk: GPT with one 512 MiB EFI
// System Partition at 1 MiB, FAT32, \kernel.elf, \EFI\BOOT\BOOTX64.EFI,
// /bin/<program>, \sdk.tar itself (the loader needs it) and its files (the
// toolchain; its directories include /bin). The rest of the disk stays
// unpartitioned. Returns nullptr on success, otherwise an error message and
// its kind; the disk may already be wiped then. Task context only.
const char* Install(BlockDevice* disk, InstallReport* report, ErrorKind* kind);
