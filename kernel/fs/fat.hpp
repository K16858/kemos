#pragma once

#include <cstdint>

#include "block/block.hpp"
#include "fs/fs_error.hpp"

// FAT16/FAT32 driver (no FAT12, no exFAT). Not thread safe: callers serialize access to one volume (the
// VFS does). Writes go through to the device immediately; there is no
// write-back cache. Paths are absolute, '/'-separated, without "." or ".."
// components. Names are matched case-insensitively (ASCII); new names must be
// printable ASCII.

constexpr uint32_t kFatNameMax = 255;

struct FatVolume;

// Position of a 32-byte directory slot: cluster of the directory and the slot
// index inside that cluster.
struct FatDirLoc {
  uint32_t cluster;
  uint32_t pos;
};

constexpr uint8_t kFatAttrReadOnly = 0x01;
constexpr uint8_t kFatAttrHidden = 0x02;
constexpr uint8_t kFatAttrSystem = 0x04;
constexpr uint8_t kFatAttrDirectory = 0x10;
constexpr uint8_t kFatAttrArchive = 0x20;

struct FatEntry {
  char name[kFatNameMax + 1];  // UTF-8; empty for the root directory
  uint8_t attr;
  uint8_t sfn[11];
  uint32_t first_cluster;  // 0 for an empty file
  uint32_t size;           // 0 for directories
  uint16_t wdate;          // FAT date/time of the last modification
  uint16_t wtime;
  FatDirLoc loc;    // short-name slot; cluster 0 for the root directory
  FatDirLoc start;  // first slot (long-name slots precede the short name)
  uint8_t slots;
};

// Remembers the cluster at a file position so that sequential access does not
// walk the chain from the start. Zero-initialized means "no position"; it is
// ignored after any cluster has been freed on the volume.
struct FatCursor {
  uint32_t index;  // cluster index within the file
  uint32_t cluster;
  uint32_t epoch;
};

struct FatInfo {
  char label[12];
  uint32_t cluster_bytes;
  uint32_t total_clusters;
  uint32_t free_clusters;
};

inline bool FatIsDir(const FatEntry& e) {
  return (e.attr & kFatAttrDirectory) != 0;
}

// Returns nullptr if dev does not hold a valid FAT16/FAT32 file system.
FatVolume* FatMount(BlockDevice* dev);
void FatUnmount(FatVolume* vol);
void FatGetInfo(const FatVolume* vol, FatInfo* out);
BlockDevice* FatDevice(const FatVolume* vol);

FsError FatLookup(FatVolume* vol, const char* path, FatEntry* out);

// Lists a directory. Start with *cursor = FatDirBegin(dir). Returns 1 and fills
// *out for each entry (never "." or ".."), 0 at the end, -1 on I/O error.
FatDirLoc FatDirBegin(const FatEntry& dir);
int FatReadDir(FatVolume* vol, FatDirLoc* cursor, FatEntry* out);

// Reads up to n bytes at off (short reads happen only at end of file).
FsError FatRead(FatVolume* vol, const FatEntry& file, FatCursor* cursor,
                uint64_t off, void* buf, uint32_t n, uint32_t* done);
// Writes at off, growing the file (a gap past the end reads as zeros).
// *done is the number of bytes written even when an error is returned.
FsError FatWrite(FatVolume* vol, FatEntry* file, FatCursor* cursor,
                 uint64_t off, const void* buf, uint32_t n, uint32_t* done);
// Shrinks or zero-extends the file to `size` bytes.
FsError FatTruncate(FatVolume* vol, FatEntry* file, uint32_t size);

FsError FatCreate(FatVolume* vol, const char* path, bool directory,
                  FatEntry* out);
// Creates the directory unless it already exists.
FsError FatMakeDir(FatVolume* vol, const char* path);
// Removes a file or an empty directory.
FsError FatRemove(FatVolume* vol, const char* path);
// Moves a file or directory to the path `to`, which must not exist yet. Both
// paths lie on this volume; the data is not copied.
FsError FatRename(FatVolume* vol, const char* from, const char* to);
