#pragma once

#include <cstdint>

#include "fs/fat.hpp"
#include "fs/fs_error.hpp"

// Path-based file API over the mounted file systems. All functions are
// thread safe (one global lock) and must be called from task context.
// Code running in a user process (including shell commands it runs through
// SYS_SHELL) cannot reach /etc/kemos.conf on any volume: path operations fail
// with kDenied, whatever the spelling.
// "." and ".." are resolved lexically. A path without a leading '/' is taken
// relative to the working directory of the calling task: the shell's for
// kernel tasks, the process's own for user processes (inherited on spawn).

// Volume labels of an installed KEMOS: the EFI System Partition is mounted at
// "/" and the data partition at "/data".
constexpr const char* kSystemLabel = "KEMOS";
constexpr const char* kDataLabel = "KEMOSDATA";

constexpr uint32_t kVfsPathMax = 256;
constexpr uint32_t kVfsNameMax = kFatNameMax;

constexpr uint32_t kVfsRead = 1;
constexpr uint32_t kVfsWrite = 2;
constexpr uint32_t kVfsCreate = 4;    // create the file if it does not exist
constexpr uint32_t kVfsTruncate = 8;  // empty the file (needs kVfsWrite)
constexpr uint32_t kVfsAppend = 16;   // every write goes to the end
// Kernel-internal: open the protected config file even from a user process.
constexpr uint32_t kVfsTrusted = 32;

struct VfsStatInfo {
  bool is_dir;
  uint32_t size;
  uint64_t mtime;  // Unix seconds, 0 if unknown
};

struct VfsDirEntry {
  char name[kVfsNameMax + 1];
  bool is_dir;
  uint32_t size;
  uint64_t mtime;
};

struct VfsMountInfo {
  char path[kVfsPathMax];
  const char* device;
  char label[12];
  uint32_t cluster_bytes;
  uint32_t total_clusters;
  uint32_t free_clusters;
};

// Mounts the boot partition (matched by its GPT unique GUID) at "/", the
// kDataLabel volume of the same disk at "/data" and every other FAT volume at
// "/mnt/<device>".
void InitializeVfs(const uint8_t boot_partition_guid[16]);

FsError VfsMount(const char* device, const char* path);
// Unmounts the volume mounted at `path` (kNotFound if none). Fails with kBusy
// if the volume holds an open file, the working directory of the caller or
// another mount point, or if it is the root.
FsError VfsUnmount(const char* path);
// Unmounts every volume on `disk` or on one of its partitions. Fails with
// kBusy, unmounting nothing, if a file on one of them is open.
FsError VfsUnmountDisk(const BlockDevice* disk);
int VfsMountCount();
bool VfsMountAt(int index, VfsMountInfo* out);

// Sets / reads the working directory of the calling task (kVfsPathMax bytes).
FsError VfsChdir(const char* path);
void VfsGetCwd(char* out);

FsError VfsStat(const char* path, VfsStatInfo* out);
FsError VfsMkdir(const char* path);
// Removes a file or an empty directory. Fails with kBusy if it is open.
FsError VfsRemove(const char* path);

// Moves a file or directory to a path that does not exist yet. Both paths
// must be on the same volume (kCrossDevice otherwise); fails with kBusy if the
// source is open or a mount point.
FsError VfsRename(const char* from, const char* to);

// Files and directories are opened into a handle. Directory handles accept
// only VfsReadDir (flags must be exactly kVfsRead).
FsError VfsOpen(const char* path, uint32_t flags, int* fd);
FsError VfsClose(int fd);
FsError VfsRead(int fd, void* buf, uint32_t n, uint32_t* done);
FsError VfsWrite(int fd, const void* buf, uint32_t n, uint32_t* done);
// Shrinks or zero-extends an open file to `size` bytes.
FsError VfsTruncate(int fd, uint32_t size);
// Moves the offset of the next read or write: from the start (whence 0), the
// current offset (1) or the end (2). *pos receives the new offset.
FsError VfsSeek(int fd, int64_t offset, int whence, uint64_t* pos);
// Sets *got to false at the end of the directory.
FsError VfsReadDir(int fd, VfsDirEntry* out, bool* got);

// Whole-file helpers. VfsReadFile fails with kNoSpace if the file does not
// fit in max bytes; VfsWriteFile creates or replaces the file.
FsError VfsReadFile(const char* path, void* buf, uint32_t max, uint32_t* size);
// Like VfsReadFile, but also readable from a user process's context.
FsError VfsReadFileTrusted(const char* path, void* buf, uint32_t max,
                           uint32_t* size);
FsError VfsWriteFile(const char* path, const void* buf, uint32_t n);
