#pragma once

#include <cstdint>

#include "block/block.hpp"
#include "boot_info.hpp"
#include "shell/output.hpp"

struct InstallReport {
  const char* partition;
  const char* data_partition;
  uint64_t esp_first_lba;
  uint64_t esp_sectors;
  uint64_t data_first_lba;
  uint64_t data_sectors;
  uint32_t files;
  uint64_t bytes;
  bool mounted_root;
};

// Remembers the file images the loader left in memory and whether it booted
// from live media.
void InstallSetBoot(const BootInfo& boot_info);

// True when the loader found \kemos-live on the boot volume: the live USB
// image, as opposed to an installed disk.
bool BootedLive();

// Prints the live-media hint that points at `setup`; does nothing otherwise.
void PrintLiveBanner();

// Wipes `disk` and makes it a KEMOS-only boot disk: GPT with a 512 MiB EFI
// System Partition at 1 MiB (FAT32, label kSystemLabel) holding
// \kernel.elf, \EFI\BOOT\BOOTX64.EFI, /bin/<program>, \sdk.tar itself (the
// loader needs it) and its files (the toolchain; its directories include
// /bin), plus a data partition (FAT32, label kDataLabel) over the rest of the
// disk, up to the 2^32 - 1 sectors FAT32 can address. `config`, if not null,
// becomes /etc/kemos.conf on the ESP. Returns nullptr on success, otherwise an
// error message and its kind; the disk may already be wiped then. Task
// context only.
const char* Install(BlockDevice* disk, const char* config,
                    InstallReport* report, ErrorKind* kind);

// Replaces the system files (kernel, loader, sdk.tar and toolchain, /bin
// programs) on the KEMOS system partition of `disk`; /etc/kemos.conf, other
// files and the data partition stay untouched. Fails with kNotFound if the
// disk holds no KEMOS system partition. Only partition, files and bytes of
// the report are filled in. Task context only.
const char* Upgrade(BlockDevice* disk, InstallReport* report, ErrorKind* kind);
