#include "install/install.hpp"

#include <cstring>

#include "block/gpt.hpp"
#include "block/partition.hpp"
#include "crypto/random.hpp"
#include "fs/fat.hpp"
#include "fs/mkfat.hpp"
#include "fs/vfs.hpp"
#include "memory/memory.hpp"
#include "proc/programs.hpp"
#include "shell/printk.hpp"

namespace {

constexpr uint64_t kMiB = 1024 * 1024;
constexpr uint64_t kEspStartBytes = kMiB;
constexpr uint64_t kEspBytes = 512 * kMiB;
constexpr uint64_t kMinDiskBytes = kEspStartBytes + kEspBytes + kMiB;
constexpr uint32_t kCompareChunk = 4096;
constexpr uint32_t kMaxPath = 64;

BootFile g_kernel;
BootFile g_loader;
BootFile g_sdk;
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

void MarkRandomGuid(uint8_t* guid) {
  guid[7] = (guid[7] & 0x0f) | 0x40;
  guid[8] = (guid[8] & 0x3f) | 0x80;
}

bool CopyImage(FatVolume* vol, const Image& image) {
  FatEntry entry;
  uint32_t done;
  return FatCreate(vol, image.path, false, &entry) == FsError::kOk &&
         FatWrite(vol, &entry, 0, image.data, image.size, &done) ==
             FsError::kOk &&
         done == image.size;
}

bool VerifyImage(FatVolume* vol, const Image& image) {
  FatEntry entry;
  if (FatLookup(vol, image.path, &entry) != FsError::kOk ||
      entry.size != image.size) {
    return false;
  }
  for (uint32_t off = 0; off < image.size; off += kCompareChunk) {
    uint32_t done;
    const uint32_t n = image.size - off < kCompareChunk ? image.size - off
                                                        : kCompareChunk;
    if (FatRead(vol, entry, off, g_compare, n, &done) != FsError::kOk ||
        done != n || memcmp(g_compare, image.data + off, n) != 0) {
      return false;
    }
  }
  return true;
}

bool RootMounted() {
  VfsMountInfo info;
  for (int i = 0; VfsMountAt(i, &info); ++i) {
    if (strcmp(info.path, "/") == 0) {
      return true;
    }
  }
  return false;
}

const char* Fail(ErrorKind* kind, ErrorKind value, const char* message) {
  *kind = value;
  return message;
}

}  // namespace

void InstallSetImages(const BootFile& kernel, const BootFile& loader,
                      const BootFile& sdk) {
  g_kernel = kernel;
  g_loader = loader;
  g_sdk = sdk;
}

const char* Install(BlockDevice* disk, InstallReport* report,
                    ErrorKind* kind) {
  if (PartitionParent(disk) != nullptr) {
    return Fail(kind, ErrorKind::kUsage, "not a whole disk");
  }
  if (disk->sector_size != 512 && disk->sector_size != 4096) {
    return Fail(kind, ErrorKind::kFailed, "unsupported sector size");
  }
  if (disk->sector_count * disk->sector_size < kMinDiskBytes) {
    return Fail(kind, ErrorKind::kFailed, "disk too small (need 1 GiB)");
  }
  if (g_kernel.size == 0 || g_loader.size == 0 || g_sdk.size == 0 ||
      !CollectImages()) {
    return Fail(kind, ErrorKind::kFailed, "boot images not available");
  }
  uint8_t random[36];
  if (!RandomBytes(random, sizeof(random))) {
    return Fail(kind, ErrorKind::kFailed, "random generator not ready");
  }
  MarkRandomGuid(random);
  MarkRandomGuid(random + 16);
  uint32_t serial;
  memcpy(&serial, random + 32, sizeof(serial));

  const uint32_t ss = disk->sector_size;
  const uint64_t first = kEspStartBytes / ss;
  const uint64_t sectors = kEspBytes / ss;

  printk("install: unmounting %s\n", disk->name);
  if (VfsUnmountDisk(disk) != FsError::kOk) {
    return Fail(kind, ErrorKind::kBusy, "files on the disk are open");
  }
  printk("install: wiping partition tables\n");
  if (!GptWipe(disk)) {
    return Fail(kind, ErrorKind::kIo, "wipe failed");
  }
  printk("install: writing GPT\n");
  if (!GptWriteEsp(disk, first, sectors, random, random + 16) ||
      !GptVerify(disk)) {
    return Fail(kind, ErrorKind::kIo, "GPT write failed");
  }
  RescanPartitions(disk);
  char name[24];
  snprintk(name, sizeof(name), "%sp1", disk->name);
  BlockDevice* part = FindBlockDevice(name);
  if (part == nullptr || PartitionParent(part) != disk ||
      part->sector_count != sectors) {
    return Fail(kind, ErrorKind::kFailed, "new partition not found");
  }
  printk("install: formatting %s\n", part->name);
  if (!FatFormat(part, static_cast<uint32_t>(first), "KEMOS", serial)) {
    return Fail(kind, ErrorKind::kIo, "format failed");
  }
  FatVolume* vol = FatMount(part);
  if (vol == nullptr) {
    return Fail(kind, ErrorKind::kIo, "new file system does not mount");
  }
  FatEntry dir;
  const char* error = nullptr;
  static const char* const kDirs[] = {"/EFI", "/EFI/BOOT"};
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

  report->mounted_root = !RootMounted();
  if (report->mounted_root && VfsMount(part->name, "/") != FsError::kOk) {
    return Fail(kind, ErrorKind::kFailed, "mount failed");
  }
  report->partition = part->name;
  report->esp_first_lba = first;
  report->esp_sectors = sectors;
  report->files = static_cast<uint32_t>(g_image_count);
  report->bytes = bytes;
  return nullptr;
}
