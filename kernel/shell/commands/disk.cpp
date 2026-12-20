#include <cstdint>

#include "block/block.hpp"
#include "shell/command.hpp"
#include "shell/printk.hpp"

namespace {

constexpr uint32_t kMaxReadSectors = 8;
constexpr uint32_t kTestBytes = 2 * 4096 + 1024;
constexpr uint32_t kDumpBytes = 256;

// Static so the commands do not depend on heap growth (which needs physically
// contiguous pages). Enough for 8 sectors of 4 KiB or three test buffers.
uint8_t g_scratch[32768];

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
    out.BeginObject();
    out.Str("name", d->name);
    if (d->model != nullptr) {
      out.Str("model", d->model);
    }
    out.Uint("sector_size", d->sector_size);
    out.Uint("sector_count", d->sector_count);
    out.Size("bytes", bytes);
    out.EndObject();
  }
  out.EndArray();
  return Ok();
}

constexpr uint32_t kHexdumpRow = 16;

void HexdumpRow(Output& out, uint32_t offset, const uint8_t* data, uint32_t n) {
  char line[80];
  size_t len = static_cast<size_t>(snprintk(line, sizeof(line), "%08x ", offset));
  for (uint32_t i = 0; i < kHexdumpRow; ++i) {
    if (i == kHexdumpRow / 2) {
      line[len++] = ' ';
    }
    if (i < n) {
      len += static_cast<size_t>(snprintk(line + len, sizeof(line) - len, " %02x", static_cast<unsigned>(data[i])));
    } else {
      len += static_cast<size_t>(snprintk(line + len, sizeof(line) - len, "   "));
    }
  }
  line[len++] = ' ';
  line[len++] = ' ';
  line[len++] = '|';
  for (uint32_t i = 0; i < n; ++i) {
    line[len++] = data[i] >= 0x20 && data[i] < 0x7f ? static_cast<char>(data[i]) : '.';
  }
  line[len++] = '|';
  line[len++] = '\n';
  out.StrChunk(line, len);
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
  uint8_t* buf = g_scratch;
  if (!a.dev->read(a.dev, a.lba, static_cast<uint32_t>(a.count), buf)) {
    return Failure("read failed", ErrorKind::kIo);
  }
  const uint32_t dump = bytes < kDumpBytes ? bytes : kDumpBytes;
  out.Str("device", a.dev->name);
  out.Uint("lba", a.lba);
  out.Uint("count", a.count);
  out.Uint("dumped", dump);
  if (out.json()) {
    static const char kHex[] = "0123456789abcdef";
    char hex[2 * kDumpBytes + 1];
    for (uint32_t i = 0; i < dump; ++i) {
      hex[2 * i] = kHex[buf[i] >> 4];
      hex[2 * i + 1] = kHex[buf[i] & 0xf];
    }
    hex[2 * dump] = '\0';
    out.Str("data", hex);
  } else {
    out.BeginStr("data");
    for (uint32_t i = 0; i < dump; i += kHexdumpRow) {
      HexdumpRow(out, i, buf + i, dump - i < kHexdumpRow ? dump - i : kHexdumpRow);
    }
    out.EndStr();
  }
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
  uint8_t* orig = g_scratch;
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
               FlushBlockDevice(dev) && dev->read(dev, a.lba, sectors, back);
    for (uint32_t i = 0; restored && i < kTestBytes; ++i) {
      restored = back[i] == orig[i];
    }
  }
  if (error != nullptr) {
    return Failure(error);
  }
  if (!restored) {
    return Failure("restore failed");
  }
  out.Str("device", dev->name);
  out.Uint("lba", a.lba);
  out.Uint("sectors", sectors);
  out.Bool("match", true);
  out.Bool("restored", true);
  return Ok();
}

const Command kCommands[] = {
    {"lsblk", "list block devices", "lsblk", CmdLsblk},
    {"dread", "hexdump the first 256 bytes of sectors", "dread DEV LBA [COUNT]",
     CmdDread},
    {"dwrite-test", "write a pattern, verify, restore", "dwrite-test DEV LBA",
     CmdDwriteTest},
};

}  // namespace

const CommandTable kDiskCommands = {kCommands,
                                    sizeof(kCommands) / sizeof(kCommands[0])};
