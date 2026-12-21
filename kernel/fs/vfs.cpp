#include "fs/vfs.hpp"

#include <cstring>

#include "block/block.hpp"
#include "block/partition.hpp"
#include "drivers/rtc.hpp"
#include "lib/config.hpp"
#include "proc/process.hpp"
#include "shell/printk.hpp"
#include "task/task.hpp"

namespace {

constexpr int kMaxMounts = 8;
constexpr int kMaxFiles = 16;

struct Mount {
  bool used;
  char path[kVfsPathMax];  // normalized, "/" for the root
  size_t path_len;
  FatVolume* vol;
};

struct File {
  bool used;
  Mount* mount;
  uint32_t flags;
  FatEntry entry;
  FatCursor cursor;
  uint64_t pos;
  FatDirLoc dir_cursor;  // directory handles
};

Mutex g_lock;
char g_kernel_cwd[kVfsPathMax] = "/";
Mount g_mounts[kMaxMounts];
File g_files[kMaxFiles];

char* CurrentCwd() {
  Process* proc = ProcessCurrent();
  return proc != nullptr ? proc->cwd : g_kernel_cwd;
}

// Writes the normalized form of `path` into out (never empty, starts with
// '/', no trailing '/' except for the root). A relative path is taken from
// the working directory of the running task.
FsError Normalize(const char* path, char* out) {
  size_t len = 0;
  out[0] = '\0';
  if (path[0] != '/') {
    const char* cwd = CurrentCwd();
    if (cwd[1] != '\0') {
      len = strlen(cwd);
      memcpy(out, cwd, len + 1);
    }
  }
  const char* p = path;
  while (*p != '\0') {
    while (*p == '/') {
      ++p;
    }
    const char* start = p;
    while (*p != '\0' && *p != '/') {
      ++p;
    }
    const size_t n = static_cast<size_t>(p - start);
    if (n == 0 || (n == 1 && start[0] == '.')) {
      continue;
    }
    if (n == 2 && start[0] == '.' && start[1] == '.') {
      while (len > 0 && out[len - 1] != '/') {
        --len;
      }
      if (len > 0) {
        --len;
      }
      out[len] = '\0';
      continue;
    }
    if (len + 1 + n >= kVfsPathMax) {
      return FsError::kInvalid;
    }
    out[len++] = '/';
    memcpy(out + len, start, n);
    len += n;
    out[len] = '\0';
  }
  if (len == 0) {
    out[0] = '/';
    out[1] = '\0';
  }
  return FsError::kOk;
}

struct Resolved {
  Mount* mount;
  const char* rel;  // path inside the mounted volume, starts with '/'
  char norm[kVfsPathMax];
};

char Lower(char c) { return c >= 'A' && c <= 'Z' ? c + ('a' - 'A') : c; }

bool EqualNoCase(const char* a, const char* b) {
  while (*a != '\0' && Lower(*a) == Lower(*b)) {
    ++a;
    ++b;
  }
  return *a == *b;
}

FsError Resolve(const char* path, Resolved* r, bool trusted) {
  const FsError e = Normalize(path, r->norm);
  if (e != FsError::kOk) {
    return e;
  }
  const size_t len = strlen(r->norm);
  Mount* best = nullptr;
  for (Mount& m : g_mounts) {
    if (!m.used) {
      continue;
    }
    const bool root = m.path_len == 1;
    const bool match =
        root ||
        (len >= m.path_len && memcmp(r->norm, m.path, m.path_len) == 0 &&
         (r->norm[m.path_len] == '/' || r->norm[m.path_len] == '\0'));
    if (match && (best == nullptr || m.path_len > best->path_len)) {
      best = &m;
    }
  }
  if (best == nullptr) {
    return FsError::kNotFound;
  }
  r->mount = best;
  r->rel = best->path_len == 1 ? r->norm : r->norm + best->path_len;
  if (*r->rel == '\0') {
    r->rel = "/";
  }
  if (!trusted && TaskCurrent()->owner != nullptr &&
      EqualNoCase(r->rel, kConfigPath)) {
    return FsError::kDenied;
  }
  return FsError::kOk;
}

bool StartsWithDirNoCase(const char* path, const char* dir) {
  while (*dir != '\0' && Lower(*path) == Lower(*dir)) {
    ++path;
    ++dir;
  }
  return *dir == '\0' && (*path == '/' || *path == '\0');
}

// System files are written only by the kernel (install/upgrade), never by
// user programs such as the AI agent.
bool IsSystemPath(const char* rel) {
  return StartsWithDirNoCase(rel, "/bin") || StartsWithDirNoCase(rel, "/lib") ||
         StartsWithDirNoCase(rel, "/efi") ||
         EqualNoCase(rel, "/etc/profile") || EqualNoCase(rel, "/kernel.elf") || EqualNoCase(rel, "/sdk.tar");
}

FsError ResolveForWrite(const char* path, Resolved* r) {
  const FsError e = Resolve(path, r, false);
  if (e == FsError::kOk && TaskCurrent()->owner != nullptr &&
      IsSystemPath(r->rel)) {
    return FsError::kDenied;
  }
  return e;
}

uint64_t FatTimeToUnix(uint16_t date, uint16_t time) {
  const unsigned month = (date >> 5) & 0xf;
  const unsigned day = date & 0x1f;
  if (month == 0 || day == 0) {
    return 0;
  }
  DateTime dt;
  dt.year = static_cast<uint16_t>(1980 + (date >> 9));
  dt.month = static_cast<uint8_t>(month);
  dt.day = static_cast<uint8_t>(day);
  dt.hour = static_cast<uint8_t>(time >> 11);
  dt.minute = static_cast<uint8_t>((time >> 5) & 0x3f);
  dt.second = static_cast<uint8_t>((time & 0x1f) * 2);
  return DateTimeToUnix(dt);
}

bool SameFile(const File& f, const Mount* m, const FatEntry& e) {
  return f.used && f.mount == m && f.entry.loc.cluster == e.loc.cluster &&
         f.entry.loc.pos == e.loc.pos;
}

File* GetFile(int fd) {
  if (fd < 0 || fd >= kMaxFiles || !g_files[fd].used) {
    return nullptr;
  }
  return &g_files[fd];
}

FsError MountLocked(const char* device, const char* path) {
  BlockDevice* dev = FindBlockDevice(device);
  if (dev == nullptr) {
    return FsError::kNotFound;
  }
  char norm[kVfsPathMax];
  FsError e = Normalize(path, norm);
  if (e != FsError::kOk) {
    return e;
  }
  Mount* slot = nullptr;
  bool any = false;
  for (Mount& m : g_mounts) {
    if (!m.used) {
      slot = slot != nullptr ? slot : &m;
      continue;
    }
    any = true;
    if (strcmp(m.path, norm) == 0 || FatDevice(m.vol) == dev) {
      return FsError::kExists;
    }
  }
  if (slot == nullptr) {
    return FsError::kNoSpace;
  }
  if (any || norm[1] != '\0') {
    FatEntry dir;
    Resolved r;
    e = Resolve(norm, &r, false);
    if (e == FsError::kOk) {
      e = FatLookup(r.mount->vol, r.rel, &dir);
    }
    if (e != FsError::kOk) {
      return e;
    }
    if (!FatIsDir(dir)) {
      return FsError::kNotDir;
    }
  }
  FatVolume* vol = FatMount(dev);
  if (vol == nullptr) {
    return FsError::kInvalid;
  }
  slot->used = true;
  memcpy(slot->path, norm, strlen(norm) + 1);
  slot->path_len = strlen(norm);
  slot->vol = vol;
  return FsError::kOk;
}

FsError OpenLocked(const char* path, uint32_t flags, int* fd) {
  const bool writing = (flags & kVfsWrite) != 0;
  if ((flags & (kVfsRead | kVfsWrite)) == 0 ||
      ((flags & (kVfsCreate | kVfsTruncate | kVfsAppend)) != 0 &&
       (flags & kVfsWrite) == 0)) {
    return FsError::kInvalid;
  }
  Resolved r;
  FsError e = writing ? ResolveForWrite(path, &r)
                      : Resolve(path, &r, (flags & kVfsTrusted) != 0);
  if (e != FsError::kOk) {
    return e;
  }
  File* f = nullptr;
  for (File& c : g_files) {
    if (!c.used) {
      f = &c;
      break;
    }
  }
  if (f == nullptr) {
    return FsError::kNoSpace;
  }
  e = FatLookup(r.mount->vol, r.rel, &f->entry);
  if (e == FsError::kNotFound && (flags & kVfsCreate) != 0) {
    e = FatCreate(r.mount->vol, r.rel, false, &f->entry);
  } else if (e == FsError::kOk && FatIsDir(f->entry)) {
    if ((flags & ~kVfsTrusted) != kVfsRead) {
      return FsError::kIsDir;
    }
  }
  if (e != FsError::kOk) {
    return e;
  }
  const bool is_dir = FatIsDir(f->entry);
  if (!is_dir) {
    for (const File& c : g_files) {
      if (SameFile(c, r.mount, f->entry) &&
          (writing || (c.flags & kVfsWrite) != 0)) {
        return FsError::kBusy;
      }
    }
  }
  if ((flags & kVfsTruncate) != 0) {
    e = FatTruncate(r.mount->vol, &f->entry, 0);
    if (e != FsError::kOk) {
      return e;
    }
  }
  f->used = true;
  f->mount = r.mount;
  f->flags = flags;
  f->pos = 0;
  f->cursor = {};
  f->dir_cursor = FatDirBegin(f->entry);
  *fd = static_cast<int>(f - g_files);
  return FsError::kOk;
}

bool IsDataVolume(BlockDevice* dev) {
  FatVolume* vol = FatMount(dev);
  if (vol == nullptr) {
    return false;
  }
  FatInfo info;
  FatGetInfo(vol, &info);
  FatUnmount(vol);
  return strcmp(info.label, kDataLabel) == 0;
}

bool IsFatVolume(BlockDevice* dev) {
  FatVolume* vol = FatMount(dev);
  if (vol == nullptr) {
    return false;
  }
  FatUnmount(vol);
  return true;
}

BlockDevice* FindBootPartition(const uint8_t guid[16]) {
  uint8_t zero[16] = {};
  if (memcmp(guid, zero, sizeof(zero)) == 0) {
    printk("vfs: the loader did not report the boot partition\n");
    return nullptr;
  }
  BlockDevice* found = nullptr;
  for (int i = 0; i < BlockDeviceCount(); ++i) {
    BlockDevice* dev = BlockDeviceAt(i);
    uint8_t candidate[16];
    if (PartitionGuid(dev, candidate) && memcmp(candidate, guid, 16) == 0) {
      if (found != nullptr) {
        printk("vfs: several partitions have the boot partition GUID\n");
        return nullptr;
      }
      found = dev;
    }
  }
  return found;
}

FatVolume* RootVolume() {
  for (const Mount& m : g_mounts) {
    if (m.used && m.path_len == 1) {
      return m.vol;
    }
  }
  return nullptr;
}

void MountAuto(BlockDevice* dev, const char* path) {
  const FsError e = MountLocked(dev->name, path);
  if (e == FsError::kOk) {
    printk("vfs: mounted %s at %s\n", dev->name, path);
  } else {
    printk("vfs: cannot mount %s at %s\n", dev->name, path);
  }
}

}  // namespace

void InitializeVfs(const uint8_t boot_partition_guid[16]) {
  MutexLock lock(g_lock);
  BlockDevice* root = FindBootPartition(boot_partition_guid);
  if (root == nullptr) {
    printk("vfs: boot partition not found, nothing mounted\n");
    return;
  }
  MountAuto(root, "/");
  FatVolume* root_vol = RootVolume();
  if (root_vol == nullptr) {
    return;
  }
  const BlockDevice* boot_disk = PartitionParent(root);
  bool data_mounted = false;
  for (int i = 0; i < BlockDeviceCount(); ++i) {
    BlockDevice* dev = BlockDeviceAt(i);
    if (dev == root || !IsFatVolume(dev)) {
      continue;
    }
    if (!data_mounted && PartitionParent(dev) == boot_disk &&
        IsDataVolume(dev)) {
      data_mounted = true;
      FatMakeDir(root_vol, "/data");
      MountAuto(dev, "/data");
      continue;
    }
    char path[kVfsPathMax];
    snprintk(path, sizeof(path), "/mnt/%s", dev->name);
    if (FatMakeDir(root_vol, "/mnt") != FsError::kOk ||
        FatMakeDir(root_vol, path) != FsError::kOk) {
      printk("vfs: cannot create %s\n", path);
      continue;
    }
    MountAuto(dev, path);
  }
}

FsError VfsMount(const char* device, const char* path) {
  MutexLock lock(g_lock);
  return MountLocked(device, path);
}

FsError VfsUnmount(const char* path) {
  MutexLock lock(g_lock);
  char norm[kVfsPathMax];
  const FsError e = Normalize(path, norm);
  if (e != FsError::kOk) {
    return e;
  }
  Mount* target = nullptr;
  for (Mount& m : g_mounts) {
    if (m.used && strcmp(m.path, norm) == 0) {
      target = &m;
    }
  }
  if (target == nullptr) {
    return FsError::kNotFound;
  }
  if (target->path_len == 1 || StartsWithDirNoCase(CurrentCwd(), target->path)) {
    return FsError::kBusy;
  }
  for (const Mount& m : g_mounts) {
    if (m.used && &m != target && StartsWithDirNoCase(m.path, target->path)) {
      return FsError::kBusy;
    }
  }
  for (const File& f : g_files) {
    if (f.used && f.mount == target) {
      return FsError::kBusy;
    }
  }
  FatUnmount(target->vol);
  target->used = false;
  return FsError::kOk;
}

FsError VfsUnmountDisk(const BlockDevice* disk) {
  MutexLock lock(g_lock);
  const auto on_disk = [disk](const Mount& m) {
    if (!m.used) {
      return false;
    }
    const BlockDevice* dev = FatDevice(m.vol);
    return dev == disk || PartitionParent(dev) == disk;
  };
  for (const File& f : g_files) {
    if (f.used && on_disk(*f.mount)) {
      return FsError::kBusy;
    }
  }
  for (Mount& m : g_mounts) {
    if (on_disk(m)) {
      FatUnmount(m.vol);
      m.used = false;
    }
  }
  return FsError::kOk;
}

int VfsMountCount() {
  MutexLock lock(g_lock);
  int n = 0;
  for (const Mount& m : g_mounts) {
    n += m.used ? 1 : 0;
  }
  return n;
}

bool VfsMountAt(int index, VfsMountInfo* out) {
  MutexLock lock(g_lock);
  for (const Mount& m : g_mounts) {
    if (!m.used || index-- != 0) {
      continue;
    }
    FatInfo info;
    FatGetInfo(m.vol, &info);
    memcpy(out->path, m.path, m.path_len + 1);
    out->device = FatDevice(m.vol)->name;
    memcpy(out->label, info.label, sizeof(out->label));
    out->cluster_bytes = info.cluster_bytes;
    out->total_clusters = info.total_clusters;
    out->free_clusters = info.free_clusters;
    return true;
  }
  return false;
}

FsError VfsStat(const char* path, VfsStatInfo* out) {
  MutexLock lock(g_lock);
  Resolved r;
  FsError e = Resolve(path, &r, false);
  if (e != FsError::kOk) {
    return e;
  }
  FatEntry entry;
  e = FatLookup(r.mount->vol, r.rel, &entry);
  if (e != FsError::kOk) {
    return e;
  }
  out->is_dir = FatIsDir(entry);
  out->size = entry.size;
  out->mtime = FatTimeToUnix(entry.wdate, entry.wtime);
  return FsError::kOk;
}

FsError VfsChdir(const char* path) {
  char norm[kVfsPathMax];
  VfsStatInfo info;
  FsError e = Normalize(path, norm);
  if (e == FsError::kOk) {
    e = VfsStat(norm, &info);
  }
  if (e == FsError::kOk && !info.is_dir) {
    e = FsError::kNotDir;
  }
  if (e == FsError::kOk) {
    memcpy(CurrentCwd(), norm, strlen(norm) + 1);
  }
  return e;
}

void VfsGetCwd(char* out) {
  memcpy(out, CurrentCwd(), strlen(CurrentCwd()) + 1);
}

FsError VfsMkdir(const char* path) {
  MutexLock lock(g_lock);
  Resolved r;
  const FsError e = ResolveForWrite(path, &r);
  if (e != FsError::kOk) {
    return e;
  }
  FatEntry entry;
  return FatCreate(r.mount->vol, r.rel, true, &entry);
}

FsError VfsRemove(const char* path) {
  MutexLock lock(g_lock);
  Resolved r;
  FsError e = ResolveForWrite(path, &r);
  if (e != FsError::kOk) {
    return e;
  }
  FatEntry entry;
  e = FatLookup(r.mount->vol, r.rel, &entry);
  if (e != FsError::kOk) {
    return e;
  }
  if (entry.slots == 0) {
    return FsError::kInvalid;
  }
  for (const Mount& m : g_mounts) {
    if (m.used && m.path_len > 1 && strcmp(m.path, r.norm) == 0) {
      return FsError::kBusy;
    }
  }
  for (const File& f : g_files) {
    if (SameFile(f, r.mount, entry)) {
      return FsError::kBusy;
    }
  }
  return FatRemove(r.mount->vol, r.rel);
}

FsError VfsRename(const char* from, const char* to) {
  MutexLock lock(g_lock);
  Resolved src;
  Resolved dst;
  FsError e = ResolveForWrite(from, &src);
  if (e == FsError::kOk) {
    e = ResolveForWrite(to, &dst);
  }
  if (e != FsError::kOk) {
    return e;
  }
  FatEntry entry;
  e = FatLookup(src.mount->vol, src.rel, &entry);
  if (e != FsError::kOk) {
    return e;
  }
  if (src.mount != dst.mount) {
    return FsError::kCrossDevice;
  }
  for (const Mount& m : g_mounts) {
    if (m.used && m.path_len > 1 && strcmp(m.path, src.norm) == 0) {
      return FsError::kBusy;
    }
  }
  for (const File& f : g_files) {
    if (SameFile(f, src.mount, entry)) {
      return FsError::kBusy;
    }
  }
  return FatRename(src.mount->vol, src.rel, dst.rel);
}

FsError VfsOpen(const char* path, uint32_t flags, int* fd) {
  MutexLock lock(g_lock);
  return OpenLocked(path, flags, fd);
}

FsError VfsClose(int fd) {
  MutexLock lock(g_lock);
  File* f = GetFile(fd);
  if (f == nullptr) {
    return FsError::kInvalid;
  }
  f->used = false;
  return FsError::kOk;
}

FsError VfsRead(int fd, void* buf, uint32_t n, uint32_t* done) {
  MutexLock lock(g_lock);
  File* f = GetFile(fd);
  *done = 0;
  if (f == nullptr || (f->flags & kVfsRead) == 0) {
    return FsError::kInvalid;
  }
  const FsError e = FatRead(f->mount->vol, f->entry, &f->cursor, f->pos, buf,
                            n, done);
  f->pos += *done;
  return e;
}

FsError VfsWrite(int fd, const void* buf, uint32_t n, uint32_t* done) {
  MutexLock lock(g_lock);
  File* f = GetFile(fd);
  *done = 0;
  if (f == nullptr || (f->flags & kVfsWrite) == 0) {
    return FsError::kInvalid;
  }
  if ((f->flags & kVfsAppend) != 0) {
    f->pos = f->entry.size;
  }
  const FsError e = FatWrite(f->mount->vol, &f->entry, &f->cursor, f->pos, buf,
                             n, done);
  f->pos += *done;
  return e;
}

FsError VfsTruncate(int fd, uint32_t size) {
  MutexLock lock(g_lock);
  File* f = GetFile(fd);
  if (f == nullptr || (f->flags & kVfsWrite) == 0) {
    return FsError::kInvalid;
  }
  return FatTruncate(f->mount->vol, &f->entry, size);
}

FsError VfsSeek(int fd, int64_t offset, int whence, uint64_t* pos) {
  MutexLock lock(g_lock);
  File* f = GetFile(fd);
  if (f == nullptr || FatIsDir(f->entry)) {
    return FsError::kInvalid;
  }
  int64_t base;
  if (whence == 0) {
    base = 0;
  } else if (whence == 1) {
    base = static_cast<int64_t>(f->pos);
  } else if (whence == 2) {
    base = f->entry.size;
  } else {
    return FsError::kInvalid;
  }
  if (offset < -base) {
    return FsError::kInvalid;
  }
  f->pos = static_cast<uint64_t>(base + offset);
  *pos = f->pos;
  return FsError::kOk;
}

FsError VfsReadDir(int fd, VfsDirEntry* out, bool* got) {
  MutexLock lock(g_lock);
  File* f = GetFile(fd);
  *got = false;
  if (f == nullptr) {
    return FsError::kInvalid;
  }
  if (!FatIsDir(f->entry)) {
    return FsError::kNotDir;
  }
  FatEntry entry;
  const int r = FatReadDir(f->mount->vol, &f->dir_cursor, &entry);
  if (r < 0) {
    return FsError::kIo;
  }
  if (r > 0) {
    memcpy(out->name, entry.name, sizeof(out->name));
    out->is_dir = FatIsDir(entry);
    out->size = entry.size;
    out->mtime = FatTimeToUnix(entry.wdate, entry.wtime);
    *got = true;
  }
  return FsError::kOk;
}

namespace {

FsError ReadFileWithFlags(const char* path, uint32_t flags, void* buf,
                          uint32_t max, uint32_t* size) {
  int fd;
  FsError e = VfsOpen(path, flags, &fd);
  if (e != FsError::kOk) {
    return e;
  }
  e = VfsRead(fd, buf, max, size);
  if (e == FsError::kOk && *size == max) {
    uint8_t extra;
    uint32_t more;
    e = VfsRead(fd, &extra, 1, &more);
    if (e == FsError::kOk && more != 0) {
      e = FsError::kNoSpace;
    }
  }
  VfsClose(fd);
  return e;
}

}  // namespace

FsError VfsReadFile(const char* path, void* buf, uint32_t max,
                    uint32_t* size) {
  return ReadFileWithFlags(path, kVfsRead, buf, max, size);
}

FsError VfsReadFileTrusted(const char* path, void* buf, uint32_t max,
                           uint32_t* size) {
  return ReadFileWithFlags(path, kVfsRead | kVfsTrusted, buf, max, size);
}

FsError VfsWriteFile(const char* path, const void* buf, uint32_t n) {
  int fd;
  FsError e = VfsOpen(path, kVfsWrite | kVfsCreate | kVfsTruncate, &fd);
  if (e != FsError::kOk) {
    return e;
  }
  uint32_t done;
  e = VfsWrite(fd, buf, n, &done);
  VfsClose(fd);
  return e;
}
