#include <cstdint>

#include "block/block.hpp"
#include "memory/heap.hpp"
#include "shell/command.hpp"

namespace {

constexpr uint32_t kMaxReadSectors = 8;
constexpr uint32_t kTestBytes = 3 * 4096;
constexpr uint32_t kDumpBytes = 256;

const char* SkipSpaces(const char* s) {
  while (*s == ' ') {
    ++s;
  }
  return s;
}

// Copies the next space-separated token into buf. Returns the rest.
const char* NextToken(const char* s, char* buf, size_t size) {
  s = SkipSpaces(s);
  size_t n = 0;
  while (*s != '\0' && *s != ' ') {
    if (n + 1 < size) {
      buf[n++] = *s;
    }
    ++s;
  }
  buf[n] = '\0';
  return s;
}

bool ParseUint(const char* s, uint64_t* out) {
  if (*s == '\0') {
    return false;
  }
  uint64_t v = 0;
  for (; *s != '\0'; ++s) {
    if (*s < '0' || *s > '9') {
      return false;
    }
    v = v * 10 + static_cast<uint64_t>(*s - '0');
  }
  *out = v;
  return true;
}

struct DiskArgs {
  BlockDevice* dev;
  uint64_t lba;
  uint64_t count;
};

// <dev> <lba> [count]
bool ParseDiskArgs(const char* args, bool with_count, DiskArgs* out) {
  char name[16];
  char tok[24];
  args = NextToken(args, name, sizeof(name));
  out->dev = FindBlockDevice(name);
  if (out->dev == nullptr) {
    return false;
  }
  args = NextToken(args, tok, sizeof(tok));
  if (!ParseUint(tok, &out->lba)) {
    return false;
  }
  out->count = 1;
  args = NextToken(args, tok, sizeof(tok));
  if (tok[0] != '\0') {
    if (!with_count || !ParseUint(tok, &out->count) || out->count == 0) {
      return false;
    }
  }
  return *SkipSpaces(args) == '\0';
}

Status CmdLsblk(const char* args, Output& out) {
  if (*SkipSpaces(args) != '\0') {
    return UsageError();
  }
  out.BeginArray("devices");
  for (int i = 0; i < BlockDeviceCount(); ++i) {
    const BlockDevice* d = BlockDeviceAt(i);
    const uint64_t bytes = d->sector_count * d->sector_size;
    out.Text("%s %lu sectors x %u B (%lu MiB)\n", d->name, d->sector_count,
             d->sector_size, bytes >> 20);
    out.BeginObject();
    out.Str("name", d->name);
    out.Uint("sector_size", d->sector_size);
    out.Uint("sector_count", d->sector_count);
    out.Uint("bytes", bytes);
    out.EndObject();
  }
  out.EndArray();
  return Ok();
}

Status CmdDread(const char* args, Output& out) {
  DiskArgs a;
  if (!ParseDiskArgs(args, true, &a)) {
    return UsageError();
  }
  if (a.count > kMaxReadSectors) {
    return Failure("count too large (max 8)");
  }
  const uint32_t bytes = static_cast<uint32_t>(a.count) * a.dev->sector_size;
  uint8_t* buf = static_cast<uint8_t*>(KMalloc(bytes));
  if (buf == nullptr) {
    return Failure("out of memory");
  }
  if (!a.dev->read(a.dev, a.lba, static_cast<uint32_t>(a.count), buf)) {
    KFree(buf);
    return Failure("read failed");
  }
  const uint32_t dump = bytes < kDumpBytes ? bytes : kDumpBytes;
  static const char kHex[] = "0123456789abcdef";
  char hex[2 * kDumpBytes + 1];
  for (uint32_t i = 0; i < dump; ++i) {
    hex[2 * i] = kHex[buf[i] >> 4];
    hex[2 * i + 1] = kHex[buf[i] & 0xf];
  }
  hex[2 * dump] = '\0';
  for (uint32_t row = 0; row < dump; row += 16) {
    out.Text("%04x:", row);
    for (uint32_t i = row; i < row + 16 && i < dump; ++i) {
      out.Text(" %02x", buf[i]);
    }
    out.Text("  ");
    for (uint32_t i = row; i < row + 16 && i < dump; ++i) {
      out.Text("%c", buf[i] >= 0x20 && buf[i] < 0x7f ? buf[i] : '.');
    }
    out.Text("\n");
  }
  out.Str("device", a.dev->name);
  out.Uint("lba", a.lba);
  out.Uint("count", a.count);
  out.Uint("dumped", dump);
  out.Str("data", hex);
  KFree(buf);
  return Ok();
}

Status CmdDwriteTest(const char* args, Output& out) {
  DiskArgs a;
  if (!ParseDiskArgs(args, false, &a)) {
    return UsageError();
  }
  BlockDevice* dev = a.dev;
  const uint32_t sectors = kTestBytes / dev->sector_size;
  if (a.lba >= dev->sector_count || sectors > dev->sector_count - a.lba) {
    return Failure("range out of device");
  }
  uint8_t* orig = static_cast<uint8_t*>(KMalloc(3 * kTestBytes));
  if (orig == nullptr) {
    return Failure("out of memory");
  }
  uint8_t* pat = orig + kTestBytes;
  uint8_t* back = pat + kTestBytes;

  const char* error = nullptr;
  bool written = false;
  if (!dev->read(dev, a.lba, sectors, orig)) {
    error = "read failed";
  } else {
    for (uint32_t i = 0; i < kTestBytes; ++i) {
      pat[i] = static_cast<uint8_t>(i * 7 + 0x5a);
    }
    written = true;
    if (!dev->write(dev, a.lba, sectors, pat)) {
      error = "write failed";
    } else if (!dev->read(dev, a.lba, sectors, back)) {
      error = "readback failed";
    } else {
      for (uint32_t i = 0; i < kTestBytes; ++i) {
        if (back[i] != pat[i]) {
          error = "pattern mismatch";
          break;
        }
      }
    }
  }
  bool restored = true;
  if (written) {
    restored = dev->write(dev, a.lba, sectors, orig) &&
               dev->read(dev, a.lba, sectors, back);
    for (uint32_t i = 0; restored && i < kTestBytes; ++i) {
      restored = back[i] == orig[i];
    }
  }
  KFree(orig);
  if (error != nullptr) {
    return Failure(error);
  }
  if (!restored) {
    return Failure("restore failed");
  }
  out.Text("ok: %u sectors at lba %lu round-tripped and restored\n", sectors,
           a.lba);
  out.Str("device", dev->name);
  out.Uint("lba", a.lba);
  out.Uint("sectors", sectors);
  out.Bool("match", true);
  out.Bool("restored", true);
  return Ok();
}

const Command kCommands[] = {
    {"lsblk", "list block devices", "lsblk", CmdLsblk},
    {"dread", "hexdump the first 256 bytes of sectors", "dread <dev> <lba> [count]",
     CmdDread},
    {"dwrite-test", "write a pattern, verify, restore", "dwrite-test <dev> <lba>",
     CmdDwriteTest},
};

}  // namespace

const CommandTable kDiskCommands = {kCommands,
                                    sizeof(kCommands) / sizeof(kCommands[0])};
