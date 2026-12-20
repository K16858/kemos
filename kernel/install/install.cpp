#include "install/install.hpp"

#include <cstring>

#include "block/gpt.hpp"
#include "block/partition.hpp"
#include "crypto/random.hpp"
#include "fs/fat.hpp"
#include "fs/mkfat.hpp"
#include "fs/vfs.hpp"
#include "lib/config.hpp"
#include "memory/memory.hpp"
#include "proc/programs.hpp"
#include "shell/printk.hpp"

namespace {

constexpr uint64_t kMiB = 1024 * 1024;
constexpr uint64_t kEspStartBytes = kMiB;
constexpr uint64_t kEspBytes = 512 * kMiB;
constexpr uint64_t kMinDiskBytes = 1024 * kMiB;
constexpr uint64_t kMaxFatSectors = 0xffffffffull;
constexpr int kMaxRemounts = 4;
constexpr const char* kDataMount = "/data";
constexpr uint32_t kCompareChunk = 4096;
constexpr uint32_t kMaxPath = 64;

BootFile g_kernel;
BootFile g_loader;
BootFile g_sdk;
bool g_live = false;
uint8_t g_compare[kCompareChunk];

struct Image {
  char path[kMaxPath];
  const uint8_t* data;
  uint32_t size;
};

constexpr int kMaxImages = 128;
Image g_images[kMaxImages];
int g_image_count = 0;

constexpr int kMaxSdkDirs = 16;
char g_sdk_dirs[kMaxSdkDirs][kMaxPath];
int g_sdk_dir_count = 0;

constexpr uint32_t kTarBlock = 512;
constexpr uint32_t kTarSizeOffset = 124;
constexpr uint32_t kTarTypeOffset = 156;
constexpr uint32_t kTarMagicOffset = 257;
constexpr uint32_t kTarNameBytes = 100;

void AddImage(const char* dir, const char* name, const uint8_t* data,
              uint64_t size) {
  Image& image = g_images[g_image_count++];
  snprintk(image.path, kMaxPath, "%s%s", dir, name);
  image.data = data;
  image.size = static_cast<uint32_t>(size);
}

bool TarSize(const uint8_t* header, uint32_t* size) {
  uint64_t value = 0;
  for (uint32_t i = 0; i < 11; ++i) {
    const uint8_t c = header[kTarSizeOffset + i];
    if (c < '0' || c > '7') {
      return false;
    }
    value = value * 8 + (c - '0');
  }
  *size = static_cast<uint32_t>(value);
  return value <= 0xffffffffu;
}

bool CollectSdk() {
  g_sdk_dir_count = 0;
  const uint8_t* tar = static_cast<const uint8_t*>(PhysToVirt(g_sdk.phys));
  uint64_t pos = 0;
  while (pos + kTarBlock <= g_sdk.size && tar[pos] != 0) {
    const uint8_t* header = tar + pos;
    uint32_t size;
    char name[kTarNameBytes + 1];
    memcpy(name, header, kTarNameBytes);
    name[kTarNameBytes] = '\0';
    const size_t name_len = strlen(name);
    const char type = static_cast<char>(header[kTarTypeOffset]);
    if (memcmp(header + kTarMagicOffset, "ustar", 5) != 0 ||
        !TarSize(header, &size) || name_len + 2 > kMaxPath) {
      return false;
    }
    pos += kTarBlock;
    if (type == '5') {
      if (g_sdk_dir_count == kMaxSdkDirs) {
        return false;
      }
      if (name[name_len - 1] == '/') {
        name[name_len - 1] = '\0';
      }
      snprintk(g_sdk_dirs[g_sdk_dir_count++], kMaxPath, "/%s", name);
    } else if (type == '0') {
      if (g_image_count == kMaxImages || pos + size > g_sdk.size) {
        return false;
      }
      AddImage("/", name, tar + pos, size);
      pos += (size + kTarBlock - 1) / kTarBlock * kTarBlock;
    } else {
      return false;
    }
  }
  return true;
}

bool CollectImages() {
  g_image_count = 0;
  if (ProgramCount() + 2 > kMaxImages) {
    return false;
  }
  AddImage("/", "kernel.elf",
           static_cast<const uint8_t*>(PhysToVirt(g_kernel.phys)),
           g_kernel.size);
  AddImage("/EFI/BOOT/", "BOOTX64.EFI",
           static_cast<const uint8_t*>(PhysToVirt(g_loader.phys)),
           g_loader.size);
  AddImage("/", "sdk.tar", static_cast<const uint8_t*>(PhysToVirt(g_sdk.phys)),
           g_sdk.size);
  for (size_t i = 0; i < ProgramCount(); ++i) {
    const Program& program = ProgramAt(i);
    AddImage("/bin/", program.name, program.begin, program.size());
  }
  return CollectSdk();
}

bool CopyImage(FatVolume* vol, const Image& image) {
  FatEntry entry;
  FatCursor cursor = {};
  uint32_t done;
  return FatCreate(vol, image.path, false, &entry) == FsError::kOk &&
         FatWrite(vol, &entry, &cursor, 0, image.data, image.size, &done) ==
             FsError::kOk &&
         done == image.size;
}

bool ReplaceImage(FatVolume* vol, const Image& image) {
  FatEntry entry;
  const FsError found = FatLookup(vol, image.path, &entry);
  if (found == FsError::kNotFound) {
    return CopyImage(vol, image);
  }
  FatCursor cursor = {};
  uint32_t done;
  return found == FsError::kOk && !FatIsDir(entry) &&
         FatWrite(vol, &entry, &cursor, 0, image.data, image.size, &done) ==
             FsError::kOk &&
         done == image.size && FatTruncate(vol, &entry, image.size) ==
                                   FsError::kOk;
}

FsError MakeDir(FatVolume* vol, const char* path) {
  FatEntry dir;
  const FsError found = FatLookup(vol, path, &dir);
  if (found == FsError::kOk) {
    return FatIsDir(dir) ? FsError::kOk : FsError::kExists;
  }
  return found == FsError::kNotFound ? FatCreate(vol, path, true, &dir) : found;
}

bool VerifyImage(FatVolume* vol, const Image& image) {
  FatEntry entry;
  if (FatLookup(vol, image.path, &entry) != FsError::kOk ||
      entry.size != image.size) {
    return false;
  }
  FatCursor cursor = {};
  for (uint32_t off = 0; off < image.size; off += kCompareChunk) {
    uint32_t done;
    const uint32_t n = image.size - off < kCompareChunk ? image.size - off
                                                        : kCompareChunk;
    if (FatRead(vol, entry, &cursor, off, g_compare, n, &done) != FsError::kOk ||
        done != n || memcmp(g_compare, image.data + off, n) != 0) {
      return false;
    }
  }
  return true;
}

bool PathMounted(const char* path) {
  VfsMountInfo info;
  for (int i = 0; VfsMountAt(i, &info); ++i) {
    if (strcmp(info.path, path) == 0) {
      return true;
    }
  }
  return false;
}

const char* Fail(ErrorKind* kind, ErrorKind value, const char* message) {
  *kind = value;
  return message;
}

void MarkRandomGuid(uint8_t* guid) {
  guid[7] = (guid[7] & 0x0f) | 0x40;
  guid[8] = (guid[8] & 0x3f) | 0x80;
}

const char* CheckTarget(BlockDevice* disk, ErrorKind* kind) {
  if (PartitionParent(disk) != nullptr) {
    return Fail(kind, ErrorKind::kUsage, "not a whole disk");
  }
  if (disk->sector_size != 512 && disk->sector_size != 4096) {
    return Fail(kind, ErrorKind::kFailed, "unsupported sector size");
  }
  if (g_kernel.size == 0 || g_loader.size == 0 || g_sdk.size == 0 ||
      !CollectImages()) {
    return Fail(kind, ErrorKind::kFailed, "boot images not available");
  }
  return nullptr;
}

const char* WriteConfig(FatVolume* vol, const char* config) {
  FatEntry entry;
  FatCursor cursor = {};
  uint32_t done;
  const uint32_t size = static_cast<uint32_t>(strlen(config));
  if (MakeDir(vol, "/etc") != FsError::kOk ||
      FatCreate(vol, kConfigPath, false, &entry) != FsError::kOk ||
      FatWrite(vol, &entry, &cursor, 0, config, size, &done) != FsError::kOk ||
      done != size) {
    return "config write failed";
  }
  return nullptr;
}

// Finds the partition of `disk` that holds a KEMOS system volume.
BlockDevice* FindSystemPartition(const BlockDevice* disk) {
  for (int i = 0; i < BlockDeviceCount(); ++i) {
    BlockDevice* dev = BlockDeviceAt(i);
    if (PartitionParent(dev) != disk) {
      continue;
    }
    FatVolume* vol = FatMount(dev);
    if (vol == nullptr) {
      continue;
    }
    FatInfo info;
    FatEntry entry;
    FatGetInfo(vol, &info);
    const bool system = strcmp(info.label, kSystemLabel) == 0 &&
                        FatLookup(vol, "/kernel.elf", &entry) == FsError::kOk &&
                        FatLookup(vol, "/EFI/BOOT/BOOTX64.EFI", &entry) ==
                            FsError::kOk;
    FatUnmount(vol);
    if (system) {
      return dev;
    }
  }
  return nullptr;
}

struct Remount {
  char device[24];
  char path[kMaxPath];
};

int SaveMounts(const BlockDevice* disk, Remount* saved) {
  int count = 0;
  VfsMountInfo info;
  for (int i = 0; VfsMountAt(i, &info) && count < kMaxRemounts; ++i) {
    BlockDevice* dev = FindBlockDevice(info.device);
    if (dev == disk || PartitionParent(dev) == disk) {
      snprintk(saved[count].device, sizeof(saved[count].device), "%s",
               info.device);
      snprintk(saved[count].path, sizeof(saved[count].path), "%s", info.path);
      ++count;
    }
  }
  return count;
}

bool RestoreMounts(const Remount* saved, int count) {
  bool all = true;
  for (int i = 0; i < count; ++i) {
    all = VfsMount(saved[i].device, saved[i].path) == FsError::kOk && all;
  }
  return all;
}

}  // namespace

void InstallSetBoot(const BootInfo& boot_info) {
  g_kernel = boot_info.kernel_file;
  g_loader = boot_info.loader_file;
  g_sdk = boot_info.sdk_file;
  g_live = boot_info.live != 0;
}

bool BootedLive() { return g_live; }

void PrintLiveBanner() {
  if (g_live) {
    printk("KEMOS live media: type 'setup' to install to a disk, 'help' for commands.\n");
  }
}

const char* Install(BlockDevice* disk, const char* config,
                    InstallReport* report, ErrorKind* kind) {
  const char* error = CheckTarget(disk, kind);
  if (error != nullptr) {
    return error;
  }
  if (disk->sector_count * disk->sector_size < kMinDiskBytes) {
    return Fail(kind, ErrorKind::kFailed, "disk too small (need 1 GiB)");
  }
  uint8_t random[52];
  if (!RandomBytes(random, sizeof(random))) {
    return Fail(kind, ErrorKind::kFailed, "random generator not ready");
  }
  for (int i = 0; i < 3; ++i) {
    MarkRandomGuid(random + 16 * i);
  }
  uint32_t serials[2];
  memcpy(serials, random + 48, sizeof(uint32_t));
  serials[1] = serials[0] ^ 0x5a5a5a5a;

  const uint32_t ss = disk->sector_size;
  const uint64_t sectors_per_mib = kMiB / ss;
  const uint64_t esp_first = kEspStartBytes / ss;
  const uint64_t esp_sectors = kEspBytes / ss;
  const uint64_t data_first = esp_first + esp_sectors;
  const uint64_t entry_sectors = 16384 / ss;
  uint64_t data_sectors = disk->sector_count - 1 - entry_sectors - data_first;
  if (data_sectors > kMaxFatSectors) {
    data_sectors = kMaxFatSectors;
  }
  data_sectors -= data_sectors % sectors_per_mib;

  GptPartition parts[2] = {{GptKind::kEsp, esp_first, esp_sectors, {}},
                           {GptKind::kData, data_first, data_sectors, {}}};
  memcpy(parts[0].guid, random + 16, 16);
  memcpy(parts[1].guid, random + 32, 16);

  printk("install: unmounting %s\n", disk->name);
  if (VfsUnmountDisk(disk) != FsError::kOk) {
    return Fail(kind, ErrorKind::kBusy, "files on the disk are open");
  }
  printk("install: wiping partition tables\n");
  if (!GptWipe(disk)) {
    return Fail(kind, ErrorKind::kIo, "wipe failed");
  }
  printk("install: writing GPT\n");
  if (!GptWrite(disk, random, parts, 2) || !GptVerify(disk)) {
    return Fail(kind, ErrorKind::kIo, "GPT write failed");
  }
  RescanPartitions(disk);
  char esp_name[24];
  char data_name[24];
  snprintk(esp_name, sizeof(esp_name), "%sp1", disk->name);
  snprintk(data_name, sizeof(data_name), "%sp2", disk->name);
  BlockDevice* esp = FindBlockDevice(esp_name);
  BlockDevice* data = FindBlockDevice(data_name);
  if (esp == nullptr || data == nullptr || PartitionParent(esp) != disk ||
      PartitionParent(data) != disk || esp->sector_count != esp_sectors ||
      data->sector_count != data_sectors) {
    return Fail(kind, ErrorKind::kFailed, "new partitions not found");
  }
  printk("install: formatting %s and %s\n", esp->name, data->name);
  if (!FatFormat(esp, static_cast<uint32_t>(esp_first), kSystemLabel,
                 serials[0]) ||
      !FatFormat(data, static_cast<uint32_t>(data_first), kDataLabel,
                 serials[1])) {
    return Fail(kind, ErrorKind::kIo, "format failed");
  }
  FatVolume* vol = FatMount(esp);
  if (vol == nullptr) {
    return Fail(kind, ErrorKind::kIo, "new file system does not mount");
  }
  FatEntry dir;
  static const char* const kDirs[] = {"/EFI", "/EFI/BOOT", kDataMount};
  for (const char* path : kDirs) {
    if (error == nullptr &&
        FatCreate(vol, path, true, &dir) != FsError::kOk) {
      error = "mkdir failed";
    }
  }
  for (int i = 0; error == nullptr && i < g_sdk_dir_count; ++i) {
    if (FatCreate(vol, g_sdk_dirs[i], true, &dir) != FsError::kOk) {
      error = "mkdir failed";
    }
  }
  uint64_t bytes = 0;
  for (int i = 0; error == nullptr && i < g_image_count; ++i) {
    printk("install: copying %s (%u bytes)\n", g_images[i].path,
           g_images[i].size);
    if (!CopyImage(vol, g_images[i])) {
      error = "copy failed";
    }
    bytes += g_images[i].size;
  }
  if (error == nullptr && config != nullptr) {
    printk("install: writing %s\n", kConfigPath);
    error = WriteConfig(vol, config);
  }
  printk("install: verifying\n");
  for (int i = 0; error == nullptr && i < g_image_count; ++i) {
    if (!VerifyImage(vol, g_images[i])) {
      error = "verification failed";
    }
  }
  FatUnmount(vol);
  if (error != nullptr) {
    return Fail(kind, ErrorKind::kIo, error);
  }
  if (!GptVerify(disk)) {
    return Fail(kind, ErrorKind::kIo, "GPT verification failed");
  }

  report->mounted_root = !PathMounted("/");
  if (report->mounted_root && VfsMount(esp->name, "/") != FsError::kOk) {
    return Fail(kind, ErrorKind::kFailed, "mount failed");
  }
  report->partition = esp->name;
  report->data_partition = data->name;
  report->esp_first_lba = esp_first;
  report->esp_sectors = esp_sectors;
  report->data_first_lba = data_first;
  report->data_sectors = data_sectors;
  report->files = static_cast<uint32_t>(g_image_count);
  report->bytes = bytes;
  return nullptr;
}

const char* Upgrade(BlockDevice* disk, InstallReport* report,
                    ErrorKind* kind) {
  const char* error = CheckTarget(disk, kind);
  if (error != nullptr) {
    return error;
  }
  BlockDevice* esp = FindSystemPartition(disk);
  if (esp == nullptr) {
    return Fail(kind, ErrorKind::kNotFound, "no KEMOS installation on the disk");
  }
  Remount saved[kMaxRemounts];
  const int saved_count = SaveMounts(disk, saved);
  printk("upgrade: unmounting %s\n", disk->name);
  if (VfsUnmountDisk(disk) != FsError::kOk) {
    return Fail(kind, ErrorKind::kBusy, "files on the disk are open");
  }
  FatVolume* vol = FatMount(esp);
  if (vol == nullptr) {
    RestoreMounts(saved, saved_count);
    return Fail(kind, ErrorKind::kIo, "system volume does not mount");
  }
  if (MakeDir(vol, kDataMount) != FsError::kOk) {
    error = "mkdir failed";
  }
  for (int i = 0; error == nullptr && i < g_sdk_dir_count; ++i) {
    if (MakeDir(vol, g_sdk_dirs[i]) != FsError::kOk) {
      error = "mkdir failed";
    }
  }
  uint64_t bytes = 0;
  for (int i = g_image_count - 1; error == nullptr && i >= 0; --i) {
    printk("upgrade: replacing %s (%u bytes)\n", g_images[i].path,
           g_images[i].size);
    if (!ReplaceImage(vol, g_images[i])) {
      error = "copy failed";
    }
    bytes += g_images[i].size;
  }
  printk("upgrade: verifying\n");
  for (int i = 0; error == nullptr && i < g_image_count; ++i) {
    if (!VerifyImage(vol, g_images[i])) {
      error = "verification failed";
    }
  }
  FatUnmount(vol);
  const bool remounted = RestoreMounts(saved, saved_count);
  if (error != nullptr) {
    return Fail(kind, ErrorKind::kIo, error);
  }
  if (!remounted) {
    return Fail(kind, ErrorKind::kIo, "upgraded, but remounting failed");
  }
  report->partition = esp->name;
  report->files = static_cast<uint32_t>(g_image_count);
  report->bytes = bytes;
  return nullptr;
}
