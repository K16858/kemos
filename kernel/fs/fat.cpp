#include "fs/fat.hpp"

#include <cstddef>
#include <cstring>
#include <new>

#include "drivers/rtc.hpp"
#include "lib/utf8.hpp"
#include "memory/heap.hpp"
#include "shell/printk.hpp"

struct FatVolume {
  BlockDevice* dev;
  uint32_t ss;
  uint32_t spc;
  uint32_t reserved;
  uint32_t nfats;
  uint32_t active_fat;
  bool mirrored;
  uint32_t fat_sectors;
  bool fat16;
  uint32_t root_cluster;  // kRoot16 for the fixed FAT16 root directory
  uint32_t root16_start;  // first sector of the FAT16 root directory
  uint32_t root16_slots;
  uint32_t fsinfo_sector;
  uint32_t data_start;
  uint32_t cluster_count;
  uint32_t free_count;
  uint32_t next_free;
  bool fsinfo_dirty;
  uint32_t chain_epoch;  // bumped whenever clusters are freed
  char label[12];

  uint8_t* fat_buf;  // cached FAT sector
  uint32_t fat_buf_index;
  bool fat_dirty;  // fat_buf is newer than the medium
  uint8_t* dir_buf;  // cached directory sector
  uint64_t dir_buf_lba;
  uint8_t* io_buf;  // bounce sector for partial data I/O and FSInfo
  uint8_t* zero_buf;
};

namespace {

constexpr uint32_t kInvalid = 0xffffffffu;
constexpr uint32_t kFatMask = 0x0fffffffu;
constexpr uint32_t kEndOfChain = 0x0fffffffu;
// Pseudo cluster number of the FAT16 root directory (not a valid cluster).
constexpr uint32_t kRoot16 = 1;
constexpr uint8_t kAttrLfn = 0x0f;
constexpr uint8_t kAttrVolumeId = 0x08;
constexpr uint32_t kSlotSize = 32;
constexpr uint8_t kFreeSlot = 0xe5;
constexpr uint32_t kLfnChars = 13;
constexpr uint32_t kMaxLfnSlots = 20;

uint16_t Le16(const uint8_t* p) { return p[0] | p[1] << 8; }

uint32_t Le32(const uint8_t* p) {
  return Le16(p) | static_cast<uint32_t>(Le16(p + 2)) << 16;
}

void Put16(uint8_t* p, uint16_t v) {
  p[0] = static_cast<uint8_t>(v);
  p[1] = static_cast<uint8_t>(v >> 8);
}

void Put32(uint8_t* p, uint32_t v) {
  Put16(p, static_cast<uint16_t>(v));
  Put16(p + 2, static_cast<uint16_t>(v >> 16));
}

char Upper(char c) { return c >= 'a' && c <= 'z' ? c - 'a' + 'A' : c; }

bool NameEqual(const char* a, const char* b) {
  while (*a != '\0' && Upper(*a) == Upper(*b)) {
    ++a;
    ++b;
  }
  return *a == *b;
}

bool IsEndOfChain(uint32_t v) { return v >= 0x0ffffff8u; }

bool ValidCluster(const FatVolume* v, uint32_t c) {
  return c >= 2 && c < v->cluster_count + 2;
}

uint64_t ClusterLba(const FatVolume* v, uint32_t c) {
  return v->data_start + static_cast<uint64_t>(c - 2) * v->spc;
}

bool ReadSectors(FatVolume* v, uint64_t lba, uint32_t n, void* buf) {
  return v->dev->read(v->dev, lba, n, buf);
}

bool WriteSectors(FatVolume* v, uint64_t lba, uint32_t n, const void* buf) {
  return v->dev->write(v->dev, lba, n, buf);
}

void Now(uint16_t* date, uint16_t* time) {
  const DateTime dt = UnixToDateTime(WallClockUnixSeconds());
  if (dt.year < 1980) {
    *date = 1 << 5 | 1;
    *time = 0;
    return;
  }
  *date = static_cast<uint16_t>((dt.year - 1980) << 9 | dt.month << 5 | dt.day);
  *time = static_cast<uint16_t>(dt.hour << 11 | dt.minute << 5 | dt.second / 2);
}

// --- FAT table ---------------------------------------------------------

// Writes the cached FAT sector to every FAT copy that is in use.
bool FlushFat(FatVolume* v) {
  if (!v->fat_dirty) {
    return true;
  }
  for (uint32_t k = 0; k < v->nfats; ++k) {
    if ((v->mirrored || k == v->active_fat) &&
        !WriteSectors(v, v->reserved + k * v->fat_sectors + v->fat_buf_index,
                      1, v->fat_buf)) {
      return false;
    }
  }
  v->fat_dirty = false;
  return true;
}

bool LoadFatSector(FatVolume* v, uint32_t index) {
  if (v->fat_buf_index == index) {
    return true;
  }
  if (!FlushFat(v)) {
    return false;
  }
  v->fat_buf_index = kInvalid;
  if (!ReadSectors(v, v->reserved + v->active_fat * v->fat_sectors + index, 1,
                   v->fat_buf)) {
    return false;
  }
  v->fat_buf_index = index;
  return true;
}

// FAT16 values are widened to the FAT32 conventions: end of chain reads as
// kEndOfChain and is written back as 0xffff.
bool FatGet(FatVolume* v, uint32_t cluster, uint32_t* next) {
  const uint32_t byte = cluster * (v->fat16 ? 2 : 4);
  if (!LoadFatSector(v, byte / v->ss)) {
    return false;
  }
  const uint8_t* p = v->fat_buf + byte % v->ss;
  if (v->fat16) {
    const uint32_t value = Le16(p);
    *next = value >= 0xfff8 ? kEndOfChain : value;
  } else {
    *next = Le32(p) & kFatMask;
  }
  return true;
}

// Only changes the cached sector: it reaches the medium through FlushFat,
// which runs before any other sector is loaded, before a directory slot is
// stored and when the operation ends (Sync).
bool FatSet(FatVolume* v, uint32_t cluster, uint32_t value) {
  const uint32_t byte = cluster * (v->fat16 ? 2 : 4);
  if (!LoadFatSector(v, byte / v->ss)) {
    return false;
  }
  uint8_t* p = v->fat_buf + byte % v->ss;
  if (v->fat16) {
    Put16(p, value == kEndOfChain ? 0xffff : static_cast<uint16_t>(value));
  } else {
    Put32(p, (Le32(p) & ~kFatMask) | (value & kFatMask));
  }
  v->fat_dirty = true;
  return true;
}

bool ZeroCluster(FatVolume* v, uint32_t cluster) {
  v->dir_buf_lba = kInvalid;
  return WriteSectors(v, ClusterLba(v, cluster), v->spc, v->zero_buf);
}

// Allocates a cluster and links it after `prev` (0: not linked). Its content
// is whatever the medium held: callers overwrite it or zero it.
FsError AllocCluster(FatVolume* v, uint32_t prev, uint32_t* out) {
  if (v->free_count == 0) {
    return FsError::kNoSpace;
  }
  uint32_t c = ValidCluster(v, v->next_free) ? v->next_free : 2;
  for (uint32_t i = 0; i < v->cluster_count; ++i) {
    uint32_t value;
    if (!FatGet(v, c, &value)) {
      return FsError::kIo;
    }
    if (value == 0) {
      if (!FatSet(v, c, kEndOfChain) ||
          (prev != 0 && !FatSet(v, prev, c))) {
        return FsError::kIo;
      }
      --v->free_count;
      v->next_free = c + 1;
      v->fsinfo_dirty = true;
      *out = c;
      return FsError::kOk;
    }
    c = c + 1 < v->cluster_count + 2 ? c + 1 : 2;
  }
  return FsError::kNoSpace;
}

FsError AllocZeroedCluster(FatVolume* v, uint32_t prev, uint32_t* out) {
  const FsError r = AllocCluster(v, prev, out);
  if (r != FsError::kOk) {
    return r;
  }
  return ZeroCluster(v, *out) ? FsError::kOk : FsError::kIo;
}

FsError FreeChain(FatVolume* v, uint32_t cluster) {
  ++v->chain_epoch;
  for (uint32_t steps = 0; ValidCluster(v, cluster); ++steps) {
    uint32_t next;
    if (steps > v->cluster_count || !FatGet(v, cluster, &next)) {
      return FsError::kIo;
    }
    if (!FatSet(v, cluster, 0)) {
      return FsError::kIo;
    }
    ++v->free_count;
    v->fsinfo_dirty = true;
    if (cluster < v->next_free) {
      v->next_free = cluster;
    }
    cluster = next;
  }
  return FsError::kOk;
}

// Ends a modifying operation: pushes the device's write cache to the medium.
FsError Sync(FatVolume* v, FsError result) {
  return (FlushFat(v) && FlushBlockDevice(v->dev)) || result != FsError::kOk
             ? result
             : FsError::kIo;
}

FsError FlushFsInfo(FatVolume* v) {
  if (!v->fsinfo_dirty || v->fsinfo_sector == 0) {
    return FsError::kOk;
  }
  if (!ReadSectors(v, v->fsinfo_sector, 1, v->io_buf)) {
    return FsError::kIo;
  }
  Put32(v->io_buf + 488, v->free_count);
  Put32(v->io_buf + 492, v->next_free);
  if (!WriteSectors(v, v->fsinfo_sector, 1, v->io_buf)) {
    return FsError::kIo;
  }
  v->fsinfo_dirty = false;
  return FsError::kOk;
}

// --- directory slots ---------------------------------------------------

void SlotAddress(FatVolume* v, FatDirLoc loc, uint64_t* lba, uint32_t* off) {
  const uint64_t base =
      loc.cluster == kRoot16 ? v->root16_start : ClusterLba(v, loc.cluster);
  *lba = base + loc.pos * kSlotSize / v->ss;
  *off = loc.pos * kSlotSize % v->ss;
}

bool LoadSlot(FatVolume* v, FatDirLoc loc, uint8_t* out) {
  uint64_t lba;
  uint32_t off;
  SlotAddress(v, loc, &lba, &off);
  if (v->dir_buf_lba != lba) {
    v->dir_buf_lba = kInvalid;
    if (!ReadSectors(v, lba, 1, v->dir_buf)) {
      return false;
    }
    v->dir_buf_lba = lba;
  }
  memcpy(out, v->dir_buf + off, kSlotSize);
  return true;
}

bool StoreSlot(FatVolume* v, FatDirLoc loc, const uint8_t* in) {
  uint64_t lba;
  uint32_t off;
  SlotAddress(v, loc, &lba, &off);
  uint8_t unused[kSlotSize];
  if (!FlushFat(v) || !LoadSlot(v, loc, unused)) {
    return false;
  }
  memcpy(v->dir_buf + off, in, kSlotSize);
  return WriteSectors(v, lba, 1, v->dir_buf);
}

// Moves to the next slot. Returns 1, 0 at the end of the chain (*last is then
// the final cluster) or -1 on error.
int NextSlot(FatVolume* v, FatDirLoc* loc, uint32_t* last) {
  ++loc->pos;
  const bool root16 = loc->cluster == kRoot16;
  if (loc->pos < (root16 ? v->root16_slots : v->spc * v->ss / kSlotSize)) {
    return 1;
  }
  if (root16) {
    *last = kRoot16;
    return 0;
  }
  uint32_t next;
  if (!FatGet(v, loc->cluster, &next)) {
    return -1;
  }
  if (IsEndOfChain(next)) {
    *last = loc->cluster;
    return 0;
  }
  if (!ValidCluster(v, next)) {
    return -1;
  }
  loc->cluster = next;
  loc->pos = 0;
  return 1;
}

uint8_t LfnChecksum(const uint8_t* sfn) {
  uint8_t sum = 0;
  for (int i = 0; i < 11; ++i) {
    sum = static_cast<uint8_t>((sum >> 1 | sum << 7) + sfn[i]);
  }
  return sum;
}

void ShortNameToString(const uint8_t* sfn, uint8_t nt, char* out) {
  size_t n = 0;
  for (int i = 0; i < 8 && sfn[i] != ' '; ++i) {
    char c = static_cast<char>(i == 0 && sfn[0] == 0x05 ? 0xe5 : sfn[i]);
    if ((nt & 0x08) != 0 && c >= 'A' && c <= 'Z') {
      c = static_cast<char>(c - 'A' + 'a');
    }
    out[n++] = c;
  }
  if (sfn[8] != ' ') {
    out[n++] = '.';
    for (int i = 8; i < 11 && sfn[i] != ' '; ++i) {
      char c = static_cast<char>(sfn[i]);
      if ((nt & 0x10) != 0 && c >= 'A' && c <= 'Z') {
        c = static_cast<char>(c - 'A' + 'a');
      }
      out[n++] = c;
    }
  }
  out[n] = '\0';
}

// Appends a code point as UTF-8. Returns false when the buffer is full.
bool AppendUtf8(char* out, size_t* n, char32_t cp) {
  char bytes[4];
  const size_t len = Utf8Encode(cp, bytes);
  if (*n + len > kFatNameMax) {
    return false;
  }
  memcpy(out + *n, bytes, len);
  *n += len;
  return true;
}

// Converts a UTF-8 name (valid, see ValidName) into UTF-16 code units and
// returns their count.
size_t Utf8ToUtf16(const char* s, uint16_t* out) {
  size_t n = 0;
  const size_t len = strlen(s);
  for (size_t i = 0; i < len;) {
    char32_t cp;
    i += Utf8Decode(s + i, len - i, &cp);
    if (cp >= 0x10000) {
      cp -= 0x10000;
      out[n++] = static_cast<uint16_t>(0xd800 + (cp >> 10));
      out[n++] = static_cast<uint16_t>(0xdc00 + (cp & 0x3ff));
    } else {
      out[n++] = static_cast<uint16_t>(cp);
    }
  }
  return n;
}

constexpr uint32_t kLfnOffsets[kLfnChars] = {1,  3,  5,  7,  9,  14, 16,
                                             18, 20, 22, 24, 28, 30};

// Reads the next in-use entry at or after *loc into *out and leaves *loc on
// the slot after it. Returns 1, 0 at the end of the directory, -1 on error.
int ScanNext(FatVolume* v, FatDirLoc* loc, FatEntry* out) {
  uint16_t lfn[kMaxLfnSlots * kLfnChars];
  uint32_t lfn_expect = 0;  // ordinal expected next, 0: no LFN in progress
  uint32_t lfn_total = 0;
  uint8_t lfn_sum = 0;
  FatDirLoc lfn_start = {0, 0};
  for (;;) {
    if (loc->cluster == 0) {
      return 0;
    }
    uint8_t e[kSlotSize];
    if (!LoadSlot(v, *loc, e)) {
      return -1;
    }
    const FatDirLoc here = *loc;
    uint32_t last = 0;
    const int adv = NextSlot(v, loc, &last);
    if (adv < 0) {
      return -1;
    }
    if (adv == 0) {
      loc->cluster = 0;
    }
    if (e[0] == 0x00) {
      loc->cluster = 0;
      return 0;
    }
    if (e[0] == kFreeSlot) {
      lfn_expect = 0;
      lfn_total = 0;
      continue;
    }
    if (e[11] == kAttrLfn) {
      const uint32_t ord = e[0] & 0x3f;
      if ((e[0] & 0x40) != 0) {
        if (ord == 0 || ord > kMaxLfnSlots) {
          lfn_expect = 0;
          lfn_total = 0;
          continue;
        }
        lfn_total = ord;
        lfn_expect = ord;
        lfn_sum = e[13];
        lfn_start = here;
      }
      if (lfn_expect == 0 || ord != lfn_expect || e[13] != lfn_sum) {
        lfn_expect = 0;
        lfn_total = 0;
        continue;
      }
      for (uint32_t i = 0; i < kLfnChars; ++i) {
        lfn[(ord - 1) * kLfnChars + i] = Le16(e + kLfnOffsets[i]);
      }
      --lfn_expect;
      continue;
    }
    if ((e[11] & kAttrVolumeId) != 0) {
      lfn_expect = 0;
      lfn_total = 0;
      continue;
    }
    if (e[0] == '.' && (e[1] == ' ' || (e[1] == '.' && e[2] == ' '))) {
      lfn_expect = 0;
      lfn_total = 0;
      continue;
    }

    FatEntry* r = out;
    memcpy(r->sfn, e, 11);
    r->attr = e[11];
    r->first_cluster = Le16(e + 26) | static_cast<uint32_t>(Le16(e + 20)) << 16;
    r->size = Le32(e + 28);
    r->wtime = Le16(e + 22);
    r->wdate = Le16(e + 24);
    r->loc = here;
    r->start = here;
    r->slots = 1;
    if (lfn_expect == 0 && lfn_total != 0 && lfn_sum == LfnChecksum(e)) {
      size_t n = 0;
      const uint32_t units = lfn_total * kLfnChars;
      for (uint32_t i = 0; i < units && lfn[i] != 0; ++i) {
        char32_t cp = lfn[i];
        if (cp >= 0xd800 && cp <= 0xdfff) {
          if (cp < 0xdc00 && i + 1 < units && lfn[i + 1] >= 0xdc00 &&
              lfn[i + 1] <= 0xdfff) {
            cp = 0x10000 + ((cp - 0xd800) << 10) + (lfn[i + 1] - 0xdc00);
            ++i;
          } else {
            cp = kReplacementChar;
          }
        }
        if (!AppendUtf8(r->name, &n, cp)) {
          break;
        }
      }
      r->name[n] = '\0';
      r->start = lfn_start;
      r->slots = static_cast<uint8_t>(lfn_total + 1);
    } else {
      ShortNameToString(e, e[12], r->name);
    }
    return 1;
  }
}

FsError RootEntry(const FatVolume* v, FatEntry* out) {
  memset(out, 0, sizeof(*out));
  out->attr = kFatAttrDirectory;
  out->first_cluster = v->root_cluster;
  return FsError::kOk;
}

FsError FindInDir(FatVolume* v, const FatEntry& dir, const char* name,
                  FatEntry* out) {
  FatDirLoc cur = FatDirBegin(dir);
  for (;;) {
    const int r = ScanNext(v, &cur, out);
    if (r < 0) {
      return FsError::kIo;
    }
    if (r == 0) {
      return FsError::kNotFound;
    }
    if (NameEqual(out->name, name)) {
      return FsError::kOk;
    }
  }
}

// Copies the next path component into name. Returns the rest of the path.
const char* NextComponent(const char* path, char* name) {
  while (*path == '/') {
    ++path;
  }
  size_t n = 0;
  while (*path != '\0' && *path != '/') {
    if (n < kFatNameMax + 1) {
      name[n] = *path;
    }
    ++n;
    ++path;
  }
  name[n < kFatNameMax + 1 ? n : kFatNameMax] = '\0';
  return path;
}

bool HasMore(const char* path) {
  while (*path == '/') {
    ++path;
  }
  return *path != '\0';
}

// Looks up the directory that would contain the last component of path.
FsError LookupParent(FatVolume* v, const char* path, FatEntry* parent,
                     char* leaf) {
  RootEntry(v, parent);
  const char* p = path;
  for (;;) {
    p = NextComponent(p, leaf);
    if (leaf[0] == '\0') {
      return FsError::kInvalid;
    }
    if (!HasMore(p)) {
      return FsError::kOk;
    }
    FatEntry next;
    const FsError e = FindInDir(v, *parent, leaf, &next);
    if (e != FsError::kOk) {
      return e;
    }
    if (!FatIsDir(next)) {
      return FsError::kNotDir;
    }
    *parent = next;
  }
}

// --- directory entry updates ------------------------------------------

FsError StoreEntry(FatVolume* v, FatEntry* e) {
  uint8_t slot[kSlotSize];
  if (!LoadSlot(v, e->loc, slot)) {
    return FsError::kIo;
  }
  Now(&e->wdate, &e->wtime);
  Put16(slot + 20, static_cast<uint16_t>(e->first_cluster >> 16));
  Put16(slot + 26, static_cast<uint16_t>(e->first_cluster));
  Put32(slot + 28, e->size);
  Put16(slot + 22, e->wtime);
  Put16(slot + 24, e->wdate);
  Put16(slot + 18, e->wdate);
  if (!FatIsDir(*e)) {
    slot[11] |= kFatAttrArchive;
    e->attr = slot[11];
  }
  return StoreSlot(v, e->loc, slot) ? FsError::kOk : FsError::kIo;
}

// --- file data ---------------------------------------------------------

// Moves len bytes between buf and the byte offset `off` from the start of
// `cluster`, which may span any number of physically adjacent clusters.
FsError RunIo(FatVolume* v, uint32_t cluster, uint32_t off, uint8_t* buf,
              uint32_t len, bool write) {
  const uint64_t base = ClusterLba(v, cluster);
  while (len > 0) {
    const uint32_t sec = off / v->ss;
    const uint32_t so = off % v->ss;
    if (so == 0 && len >= v->ss) {
      const uint32_t run = len / v->ss;
      const bool ok = write ? WriteSectors(v, base + sec, run, buf)
                            : ReadSectors(v, base + sec, run, buf);
      if (!ok) {
        return FsError::kIo;
      }
      off += run * v->ss;
      buf += run * v->ss;
      len -= run * v->ss;
      continue;
    }
    uint32_t n = v->ss - so;
    if (n > len) {
      n = len;
    }
    if (!ReadSectors(v, base + sec, 1, v->io_buf)) {
      return FsError::kIo;
    }
    if (write) {
      memcpy(v->io_buf + so, buf, n);
      if (!WriteSectors(v, base + sec, 1, v->io_buf)) {
        return FsError::kIo;
      }
    } else {
      memcpy(buf, v->io_buf + so, n);
    }
    off += n;
    buf += n;
    len -= n;
  }
  return FsError::kOk;
}

void SetCursor(const FatVolume* v, FatCursor* cursor, uint32_t index,
               uint32_t cluster) {
  *cursor = {index, cluster, v->chain_epoch};
}

// Finds the cluster holding byte `off` of the file, extending the chain when
// `extend` is set. *cluster is 0 past the end of the chain.
FsError SeekCluster(FatVolume* v, FatEntry* e, FatCursor* cursor, uint64_t off,
                    bool extend, uint32_t* cluster) {
  const uint32_t csize = v->spc * v->ss;
  const uint32_t target = static_cast<uint32_t>(off / csize);
  uint32_t cur = e->first_cluster;
  uint32_t index = 0;
  if (cursor->cluster != 0 && cursor->epoch == v->chain_epoch &&
      cursor->index <= target) {
    cur = cursor->cluster;
    index = cursor->index;
  } else if (cur == 0) {
    if (!extend) {
      *cluster = 0;
      return FsError::kOk;
    }
    const FsError r = AllocCluster(v, 0, &cur);
    if (r != FsError::kOk) {
      return r;
    }
    e->first_cluster = cur;
  }
  for (; index < target; ++index) {
    uint32_t next;
    if (!ValidCluster(v, cur) || !FatGet(v, cur, &next)) {
      return FsError::kIo;
    }
    if (IsEndOfChain(next)) {
      if (!extend) {
        *cluster = 0;
        return FsError::kOk;
      }
      const FsError r = AllocCluster(v, cur, &next);
      if (r != FsError::kOk) {
        return r;
      }
    }
    cur = next;
  }
  *cluster = cur;
  if (!ValidCluster(v, cur)) {
    return FsError::kIo;
  }
  SetCursor(v, cursor, target, cur);
  return FsError::kOk;
}

FsError NextDataCluster(FatVolume* v, uint32_t cur, bool extend,
                        uint32_t* next) {
  if (!FatGet(v, cur, next)) {
    return FsError::kIo;
  }
  if (IsEndOfChain(*next)) {
    if (!extend) {
      return FsError::kIo;
    }
    return AllocCluster(v, cur, next);
  }
  return ValidCluster(v, *next) ? FsError::kOk : FsError::kIo;
}

// Transfers n bytes at `off` with one device command per run of adjacent
// clusters. Writing extends the chain and the file size. *done counts the
// bytes moved even when an error is returned.
FsError FileIo(FatVolume* v, FatEntry* e, FatCursor* cursor, uint64_t off,
               uint8_t* buf, uint32_t n, uint32_t* done, bool write) {
  if (n == 0) {
    return FsError::kOk;
  }
  const uint32_t csize = v->spc * v->ss;
  uint32_t cluster;
  FsError r = SeekCluster(v, e, cursor, off, write, &cluster);
  if (r == FsError::kOk && cluster == 0) {
    r = FsError::kIo;
  }
  uint32_t index = static_cast<uint32_t>(off / csize);
  uint32_t o = static_cast<uint32_t>(off % csize);
  while (r == FsError::kOk && *done < n) {
    const uint32_t want = n - *done;
    uint32_t bytes = csize - o;
    uint32_t last = cluster;
    uint32_t next = 0;
    FsError ext = FsError::kOk;
    while (bytes < want) {
      ext = NextDataCluster(v, last, write, &next);
      if (ext != FsError::kOk || next != last + 1) {
        break;
      }
      last = next;
      bytes += csize;
    }
    const uint32_t len = bytes < want ? bytes : want;
    r = RunIo(v, cluster, o, buf + *done, len, write);
    if (r != FsError::kOk) {
      break;
    }
    *done += len;
    if (write && off + *done > e->size) {
      e->size = static_cast<uint32_t>(off + *done);
    }
    index += (o + len - 1) / csize;
    SetCursor(v, cursor, index, last);
    r = ext;
    cluster = next;
    ++index;
    o = 0;
  }
  return r;
}

FsError WriteZeros(FatVolume* v, FatEntry* e, FatCursor* cursor, uint32_t from,
                   uint32_t to) {
  while (from < to) {
    uint32_t n = to - from;
    if (n > v->spc * v->ss) {
      n = v->spc * v->ss;
    }
    uint32_t done = 0;
    const FsError r = FileIo(v, e, cursor, from, v->zero_buf, n, &done, true);
    if (r != FsError::kOk) {
      return r;
    }
    from += n;
  }
  return FsError::kOk;
}

// --- names -------------------------------------------------------------

bool ValidNameChar(char c) {
  if (c < 0x20 || c == 0x7f) {
    return false;
  }
  for (const char* p = "\"*/:<>?\\|"; *p != '\0'; ++p) {
    if (c == *p) {
      return false;
    }
  }
  return true;
}

bool ValidName(const char* name) {
  const size_t len = strlen(name);
  if (len == 0 || len > kFatNameMax || name[len - 1] == ' ' ||
      name[len - 1] == '.' || name[0] == ' ') {
    return false;
  }
  for (size_t i = 0; i < len;) {
    char32_t cp;
    const size_t n = Utf8Decode(name + i, len - i, &cp);
    if ((cp == kReplacementChar && n == 1) ||
        (cp >= 0x80 && cp < 0xa0) ||
        (cp < 0x80 && !ValidNameChar(name[i]))) {
      return false;
    }
    i += n;
  }
  return true;
}

bool IsSfnChar(char c) {
  if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
    return true;
  }
  for (const char* p = "$%'-_@~!(){}^#&"; *p != '\0'; ++p) {
    if (c == *p) {
      return true;
    }
  }
  return false;
}

// Builds the 11-byte short name for `name` without a numeric tail. Returns
// true if the name is representable as is (no long name entries needed).
bool MakeShortName(const char* name, uint8_t* sfn) {
  memset(sfn, ' ', 11);
  const size_t len = strlen(name);
  size_t dot = len;
  for (size_t i = 0; i < len; ++i) {
    if (name[i] == '.') {
      dot = i;
    }
  }
  bool exact = dot != 0 && dot - 0 <= 8 && (dot == len || len - dot - 1 <= 3);
  size_t b = 0;
  for (size_t i = 0; i < dot; ++i) {
    const char c = Upper(name[i]);
    if (c == '.' || c == ' ') {
      exact = false;
      continue;
    }
    if (!IsSfnChar(c)) {
      exact = false;
    }
    if (c != name[i]) {
      exact = false;
    }
    if (b < 8) {
      sfn[b++] = static_cast<uint8_t>(IsSfnChar(c) ? c : '_');
    }
  }
  size_t x = 0;
  for (size_t i = dot + 1; i < len; ++i) {
    const char c = Upper(name[i]);
    if (!IsSfnChar(c) || c != name[i]) {
      exact = false;
    }
    if (x < 3) {
      sfn[8 + x++] = static_cast<uint8_t>(IsSfnChar(c) ? c : '_');
    }
  }
  return exact && b != 0;
}

void AppendTail(uint8_t* sfn, uint32_t n) {
  char digits[12];
  size_t d = 0;
  do {
    digits[d++] = static_cast<char>('0' + n % 10);
    n /= 10;
  } while (n != 0);
  size_t base = 8;
  while (base > 0 && sfn[base - 1] == ' ') {
    --base;
  }
  if (base + 1 + d > 8) {
    base = 8 - 1 - d;
  }
  sfn[base++] = '~';
  while (d > 0) {
    sfn[base++] = static_cast<uint8_t>(digits[--d]);
  }
  while (base < 8) {
    sfn[base++] = ' ';
  }
}

FsError ShortNameTaken(FatVolume* v, const FatEntry& dir, const uint8_t* sfn,
                       bool* taken) {
  *taken = false;
  FatDirLoc cur = FatDirBegin(dir);
  FatEntry e;
  for (;;) {
    const int r = ScanNext(v, &cur, &e);
    if (r < 0) {
      return FsError::kIo;
    }
    if (r == 0) {
      return FsError::kOk;
    }
    if (memcmp(e.sfn, sfn, 11) == 0) {
      *taken = true;
      return FsError::kOk;
    }
  }
}

// Finds `need` consecutive free slots in dir, growing the directory if
// necessary.
FsError FindFreeSlots(FatVolume* v, const FatEntry& dir, uint32_t need,
                      FatDirLoc* start) {
  FatDirLoc cur = FatDirBegin(dir);
  FatDirLoc run_start = cur;
  uint32_t run = 0;
  for (;;) {
    uint8_t e[kSlotSize];
    if (!LoadSlot(v, cur, e)) {
      return FsError::kIo;
    }
    if (e[0] == 0x00 || e[0] == kFreeSlot) {
      if (run == 0) {
        run_start = cur;
      }
      if (++run == need) {
        *start = run_start;
        return FsError::kOk;
      }
    } else {
      run = 0;
    }
    uint32_t last = 0;
    const int adv = NextSlot(v, &cur, &last);
    if (adv < 0) {
      return FsError::kIo;
    }
    if (adv == 0) {
      if (last == kRoot16) {
        return FsError::kNoSpace;
      }
      uint32_t fresh;
      const FsError r = AllocZeroedCluster(v, last, &fresh);
      if (r != FsError::kOk) {
        return r;
      }
      cur = {fresh, 0};
    }
  }
}


void ReleaseVolume(FatVolume* v) {
  KFree(v->fat_buf);
  KFree(v->dir_buf);
  KFree(v->io_buf);
  KFree(v->zero_buf);
  delete v;
}

// Validates the boot sector and fills in the geometry. bs is a scratch buffer
// of one sector.
bool ParseBootSector(BlockDevice* dev, uint8_t* bs, FatVolume* v) {
  const uint32_t ss = dev->sector_size;
  if (!dev->read(dev, 0, 1, bs) || bs[510] != 0x55 || bs[511] != 0xaa ||
      Le16(bs + 11) != ss || bs[13] == 0 || (bs[13] & (bs[13] - 1)) != 0 ||
      Le16(bs + 14) == 0 || bs[16] == 0) {
    return false;
  }
  const bool fat16 = Le16(bs + 17) != 0;
  const uint32_t reserved = Le16(bs + 14);
  const uint32_t nfats = bs[16];
  const uint32_t spc = bs[13];
  const uint32_t root_slots = Le16(bs + 17);
  const uint32_t fat_sectors = fat16 ? Le16(bs + 22) : Le32(bs + 36);
  uint32_t total = Le16(bs + 19);
  if (total == 0) {
    total = Le32(bs + 32);
  }
  const uint32_t root_sectors = (root_slots * kSlotSize + ss - 1) / ss;
  const uint64_t data_start =
      reserved + static_cast<uint64_t>(nfats) * fat_sectors + root_sectors;
  if (fat_sectors == 0 || total == 0 || total > dev->sector_count ||
      data_start >= total ||
      (!fat16 && (Le16(bs + 22) != 0 || Le16(bs + 42) != 0))) {
    return false;
  }
  const uint32_t clusters = static_cast<uint32_t>((total - data_start) / spc);
  const uint16_t flags = fat16 ? 0 : Le16(bs + 40);
  const bool mirrored = (flags & 0x80) == 0;
  const uint32_t root = fat16 ? kRoot16 : Le32(bs + 44);
  const uint32_t entry_bytes = fat16 ? 2 : 4;
  if ((fat16 ? (clusters < 4085 || clusters >= 65525) : clusters < 65525) ||
      (!fat16 && (root < 2 || root >= clusters + 2)) ||
      static_cast<uint64_t>(fat_sectors) * ss / entry_bytes < clusters + 2 ||
      (!mirrored && (flags & 0xf) >= nfats)) {
    return false;
  }
  v->dev = dev;
  v->ss = ss;
  v->spc = spc;
  v->reserved = reserved;
  v->nfats = nfats;
  v->fat16 = fat16;
  v->mirrored = mirrored;
  v->active_fat = mirrored ? 0 : (flags & 0xf);
  v->fat_sectors = fat_sectors;
  v->root_cluster = root;
  v->root16_start = reserved + nfats * fat_sectors;
  v->root16_slots = root_slots;
  v->fsinfo_sector = fat16 ? 0 : Le16(bs + 48);
  v->data_start = static_cast<uint32_t>(data_start);
  v->cluster_count = clusters;
  memcpy(v->label, bs + (fat16 ? 43 : 71), 11);
  v->label[11] = '\0';
  for (int i = 10; i >= 0 && v->label[i] == ' '; --i) {
    v->label[i] = '\0';
  }
  return true;
}

}  // namespace

// --- public API --------------------------------------------------------

FatDirLoc FatDirBegin(const FatEntry& dir) { return {dir.first_cluster, 0}; }

int FatReadDir(FatVolume* vol, FatDirLoc* cursor, FatEntry* out) {
  return ScanNext(vol, cursor, out);
}

FatVolume* FatMount(BlockDevice* dev) {
  const uint32_t ss = dev->sector_size;
  if (ss < 512 || ss > 4096) {
    return nullptr;
  }
  FatVolume* v = new FatVolume();
  v->fat_buf = static_cast<uint8_t*>(KMalloc(ss));
  v->dir_buf = static_cast<uint8_t*>(KMalloc(ss));
  v->io_buf = static_cast<uint8_t*>(KMalloc(ss));
  if (v->fat_buf == nullptr || v->dir_buf == nullptr || v->io_buf == nullptr ||
      !ParseBootSector(dev, v->io_buf, v)) {
    ReleaseVolume(v);
    return nullptr;
  }
  v->zero_buf = static_cast<uint8_t*>(KMalloc(v->spc * ss));
  if (v->zero_buf == nullptr) {
    ReleaseVolume(v);
    return nullptr;
  }
  memset(v->zero_buf, 0, v->spc * ss);
  v->fat_buf_index = kInvalid;
  v->dir_buf_lba = kInvalid;
  v->free_count = kInvalid;
  v->next_free = 2;

  if (v->fsinfo_sector != 0 && v->fsinfo_sector < v->reserved &&
      ReadSectors(v, v->fsinfo_sector, 1, v->io_buf) &&
      Le32(v->io_buf) == 0x41615252 && Le32(v->io_buf + 484) == 0x61417272 &&
      Le32(v->io_buf + 508) == 0xaa550000) {
    const uint32_t free_count = Le32(v->io_buf + 488);
    if (free_count <= v->cluster_count) {
      v->free_count = free_count;
    }
    v->next_free = Le32(v->io_buf + 492);
  } else {
    v->fsinfo_sector = 0;
  }
  if (v->free_count == kInvalid) {
    v->free_count = 0;
    for (uint32_t c = 2; c < v->cluster_count + 2; ++c) {
      uint32_t value;
      if (!FatGet(v, c, &value)) {
        ReleaseVolume(v);
        return nullptr;
      }
      if (value == 0) {
        ++v->free_count;
      }
    }
  }
  return v;
}

void FatUnmount(FatVolume* vol) { ReleaseVolume(vol); }

void FatGetInfo(const FatVolume* vol, FatInfo* out) {
  memcpy(out->label, vol->label, sizeof(out->label));
  out->cluster_bytes = vol->spc * vol->ss;
  out->total_clusters = vol->cluster_count;
  out->free_clusters = vol->free_count;
}

BlockDevice* FatDevice(const FatVolume* vol) { return vol->dev; }

FsError FatLookup(FatVolume* vol, const char* path, FatEntry* out) {
  RootEntry(vol, out);
  char name[kFatNameMax + 1];
  const char* p = path;
  for (;;) {
    p = NextComponent(p, name);
    if (name[0] == '\0') {
      return FsError::kOk;
    }
    if (!FatIsDir(*out)) {
      return FsError::kNotDir;
    }
    const FsError e = FindInDir(vol, *out, name, out);
    if (e != FsError::kOk) {
      return e;
    }
  }
}

FsError FatRead(FatVolume* vol, const FatEntry& file, FatCursor* cursor,
                uint64_t off, void* buf, uint32_t n, uint32_t* done) {
  *done = 0;
  if (FatIsDir(file)) {
    return FsError::kIsDir;
  }
  if (off >= file.size) {
    return FsError::kOk;
  }
  if (n > file.size - off) {
    n = static_cast<uint32_t>(file.size - off);
  }
  FatEntry tmp = file;
  return FileIo(vol, &tmp, cursor, off, static_cast<uint8_t*>(buf), n, done,
                false);
}

FsError FatWrite(FatVolume* vol, FatEntry* file, FatCursor* cursor,
                 uint64_t off, const void* buf, uint32_t n, uint32_t* done) {
  *done = 0;
  if (FatIsDir(*file)) {
    return FsError::kIsDir;
  }
  if (off + n > 0xffffffffull) {
    return FsError::kNoSpace;
  }
  FsError r = FsError::kOk;
  if (off > file->size) {
    r = WriteZeros(vol, file, cursor, file->size, static_cast<uint32_t>(off));
  }
  if (r == FsError::kOk) {
    r = FileIo(vol, file, cursor, off,
               const_cast<uint8_t*>(static_cast<const uint8_t*>(buf)), n, done,
               true);
  }
  const FsError s = StoreEntry(vol, file);
  const FsError f = FlushFsInfo(vol);
  if (r == FsError::kOk) {
    r = s != FsError::kOk ? s : f;
  }
  return Sync(vol, r);
}

FsError FatTruncate(FatVolume* vol, FatEntry* file, uint32_t size) {
  if (FatIsDir(*file)) {
    return FsError::kIsDir;
  }
  FsError r = FsError::kOk;
  FatCursor cursor = {};
  if (size > file->size) {
    r = WriteZeros(vol, file, &cursor, file->size, size);
  } else if (size < file->size) {
    if (size == 0) {
      r = FreeChain(vol, file->first_cluster);
      file->first_cluster = 0;
    } else {
      uint32_t keep;
      r = SeekCluster(vol, file, &cursor, size - 1, false, &keep);
      uint32_t next;
      if (r == FsError::kOk && keep != 0 && FatGet(vol, keep, &next)) {
        if (!IsEndOfChain(next)) {
          r = FatSet(vol, keep, kEndOfChain) ? FreeChain(vol, next)
                                             : FsError::kIo;
        }
      } else if (r == FsError::kOk) {
        r = FsError::kIo;
      }
    }
    file->size = size;
  }
  const FsError s = StoreEntry(vol, file);
  const FsError f = FlushFsInfo(vol);
  if (r == FsError::kOk) {
    r = s != FsError::kOk ? s : f;
  }
  return Sync(vol, r);
}

FsError FatMakeDir(FatVolume* vol, const char* path) {
  FatEntry dir;
  const FsError found = FatLookup(vol, path, &dir);
  if (found == FsError::kOk) {
    return FatIsDir(dir) ? FsError::kOk : FsError::kExists;
  }
  return found == FsError::kNotFound ? FatCreate(vol, path, true, &dir) : found;
}

namespace {

// Writes the directory slots (long-name slots and the short name) of a new
// entry for `leaf` into `parent`; attrs supplies attribute, cluster, size and
// times.
FsError InsertEntry(FatVolume* vol, const FatEntry& parent, const char* leaf,
                    const FatEntry& attrs, FatEntry* out) {
  uint8_t sfn[11];
  const bool exact = MakeShortName(leaf, sfn);
  if (!exact) {
    uint32_t tail = 1;
    for (;; ++tail) {
      AppendTail(sfn, tail);
      bool taken;
      const FsError r = ShortNameTaken(vol, parent, sfn, &taken);
      if (r != FsError::kOk) {
        return r;
      }
      if (!taken) {
        break;
      }
    }
  }

  uint16_t units[kFatNameMax + 1];
  const uint32_t len = static_cast<uint32_t>(Utf8ToUtf16(leaf, units));
  const uint32_t lfn_count = exact ? 0 : (len + kLfnChars - 1) / kLfnChars;
  FatDirLoc loc;
  FsError r = FindFreeSlots(vol, parent, lfn_count + 1, &loc);
  if (r != FsError::kOk) {
    return r;
  }

  FatEntry e = attrs;
  memcpy(e.name, leaf, strlen(leaf) + 1);
  memcpy(e.sfn, sfn, 11);
  e.start = loc;
  e.slots = static_cast<uint8_t>(lfn_count + 1);

  const uint8_t sum = LfnChecksum(sfn);
  FatDirLoc cur = loc;
  for (uint32_t i = 0; r == FsError::kOk && i < lfn_count + 1; ++i) {
    uint8_t slot[kSlotSize];
    memset(slot, 0, sizeof(slot));
    if (i < lfn_count) {
      const uint32_t ord = lfn_count - i;
      slot[0] = static_cast<uint8_t>(ord | (i == 0 ? 0x40 : 0));
      slot[11] = kAttrLfn;
      slot[13] = sum;
      for (uint32_t k = 0; k < kLfnChars; ++k) {
        const uint32_t idx = (ord - 1) * kLfnChars + k;
        const uint16_t ch = idx < len ? units[idx] : (idx == len ? 0 : 0xffff);
        Put16(slot + kLfnOffsets[k], ch);
      }
    } else {
      memcpy(slot, sfn, 11);
      slot[11] = e.attr;
      Put16(slot + 14, e.wtime);
      Put16(slot + 16, e.wdate);
      Put16(slot + 18, e.wdate);
      Put16(slot + 20, static_cast<uint16_t>(e.first_cluster >> 16));
      Put16(slot + 22, e.wtime);
      Put16(slot + 24, e.wdate);
      Put16(slot + 26, static_cast<uint16_t>(e.first_cluster));
      Put32(slot + 28, e.size);
      e.loc = cur;
    }
    if (!StoreSlot(vol, cur, slot)) {
      r = FsError::kIo;
      break;
    }
    uint32_t last;
    if (i < lfn_count && NextSlot(vol, &cur, &last) != 1) {
      r = FsError::kIo;
    }
  }
  if (r == FsError::kOk) {
    *out = e;
  }
  return r;
}

// Looks up the parent directory of `path` and checks that its last component
// is a valid name that does not exist yet.
FsError CheckNewName(FatVolume* vol, const char* path, FatEntry* parent,
                     char* leaf) {
  FsError r = LookupParent(vol, path, parent, leaf);
  if (r != FsError::kOk) {
    return r;
  }
  if (!ValidName(leaf)) {
    return FsError::kInvalid;
  }
  FatEntry existing;
  r = FindInDir(vol, *parent, leaf, &existing);
  if (r == FsError::kOk) {
    return FsError::kExists;
  }
  return r == FsError::kNotFound ? FsError::kOk : r;
}

FsError WriteDotEntries(FatVolume* vol, const FatEntry& dir,
                        const FatEntry& parent) {
  uint8_t slot[kSlotSize];
  for (int i = 0; i < 2; ++i) {
    memset(slot, ' ', 11);
    slot[0] = '.';
    if (i == 1) {
      slot[1] = '.';
    }
    memset(slot + 11, 0, kSlotSize - 11);
    slot[11] = kFatAttrDirectory;
    const uint32_t target =
        i == 0 ? dir.first_cluster
               : (parent.first_cluster == vol->root_cluster
                      ? 0
                      : parent.first_cluster);
    Put16(slot + 20, static_cast<uint16_t>(target >> 16));
    Put16(slot + 22, dir.wtime);
    Put16(slot + 24, dir.wdate);
    Put16(slot + 26, static_cast<uint16_t>(target));
    if (!StoreSlot(vol, {dir.first_cluster, static_cast<uint32_t>(i)}, slot)) {
      return FsError::kIo;
    }
  }
  return FsError::kOk;
}

FsError FreeSlots(FatVolume* vol, const FatEntry& e) {
  FatDirLoc cur = e.start;
  for (uint32_t i = 0; i < e.slots; ++i) {
    uint8_t slot[kSlotSize];
    if (!LoadSlot(vol, cur, slot)) {
      return FsError::kIo;
    }
    slot[0] = kFreeSlot;
    if (!StoreSlot(vol, cur, slot)) {
      return FsError::kIo;
    }
    uint32_t last;
    if (i + 1 < e.slots && NextSlot(vol, &cur, &last) != 1) {
      return FsError::kIo;
    }
  }
  return FsError::kOk;
}

// True if `path` is `dir` or lies below it.
bool IsWithin(const char* path, const char* dir) {
  char a[kFatNameMax + 1];
  char b[kFatNameMax + 1];
  for (;;) {
    dir = NextComponent(dir, a);
    if (a[0] == '\0') {
      return true;
    }
    path = NextComponent(path, b);
    if (!NameEqual(a, b)) {
      return false;
    }
  }
}

}  // namespace

FsError FatCreate(FatVolume* vol, const char* path, bool directory,
                  FatEntry* out) {
  FatEntry parent;
  char leaf[kFatNameMax + 1];
  FsError r = CheckNewName(vol, path, &parent, leaf);
  if (r != FsError::kOk) {
    return r;
  }

  FatEntry attrs;
  memset(&attrs, 0, sizeof(attrs));
  attrs.attr = directory ? kFatAttrDirectory : kFatAttrArchive;
  Now(&attrs.wdate, &attrs.wtime);
  if (directory) {
    r = AllocZeroedCluster(vol, 0, &attrs.first_cluster);
    if (r != FsError::kOk) {
      return r;
    }
  }

  FatEntry e;
  r = InsertEntry(vol, parent, leaf, attrs, &e);
  if (r == FsError::kOk && directory) {
    r = WriteDotEntries(vol, e, parent);
  }
  if (r != FsError::kOk && directory) {
    FreeChain(vol, attrs.first_cluster);
  }
  const FsError f = FlushFsInfo(vol);
  if (r == FsError::kOk) {
    r = f;
  }
  r = Sync(vol, r);
  if (r == FsError::kOk) {
    *out = e;
  }
  return r;
}

FsError FatRemove(FatVolume* vol, const char* path) {
  FatEntry e;
  FsError r = FatLookup(vol, path, &e);
  if (r != FsError::kOk) {
    return r;
  }
  if (e.slots == 0) {
    return FsError::kInvalid;
  }
  if (FatIsDir(e)) {
    FatDirLoc cur = FatDirBegin(e);
    FatEntry child;
    const int n = ScanNext(vol, &cur, &child);
    if (n < 0) {
      return FsError::kIo;
    }
    if (n > 0) {
      return FsError::kNotEmpty;
    }
  }
  r = FreeSlots(vol, e);
  if (r != FsError::kOk) {
    return r;
  }
  r = FreeChain(vol, e.first_cluster);
  const FsError f = FlushFsInfo(vol);
  return Sync(vol, r != FsError::kOk ? r : f);
}

FsError FatRename(FatVolume* vol, const char* from, const char* to) {
  FatEntry src;
  FsError r = FatLookup(vol, from, &src);
  if (r != FsError::kOk) {
    return r;
  }
  if (src.slots == 0 || (FatIsDir(src) && IsWithin(to, from))) {
    return FsError::kInvalid;
  }
  FatEntry parent;
  char leaf[kFatNameMax + 1];
  r = CheckNewName(vol, to, &parent, leaf);
  if (r != FsError::kOk) {
    return r;
  }
  FatEntry moved;
  r = InsertEntry(vol, parent, leaf, src, &moved);
  if (r == FsError::kOk) {
    r = FreeSlots(vol, src);
  }
  if (r == FsError::kOk && FatIsDir(moved)) {
    uint8_t slot[kSlotSize];
    const FatDirLoc dotdot = {moved.first_cluster, 1};
    const uint32_t target =
        parent.first_cluster == vol->root_cluster ? 0 : parent.first_cluster;
    if (!LoadSlot(vol, dotdot, slot)) {
      r = FsError::kIo;
    } else {
      Put16(slot + 20, static_cast<uint16_t>(target >> 16));
      Put16(slot + 26, static_cast<uint16_t>(target));
      r = StoreSlot(vol, dotdot, slot) ? FsError::kOk : FsError::kIo;
    }
  }
  return Sync(vol, r);
}
