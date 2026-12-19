#include <cstdint>
#include <cstring>

#include "drivers/rtc.hpp"
#include "fs/vfs.hpp"
#include "shell/command.hpp"

namespace {

constexpr uint32_t kJsonCatMax = 2048;
constexpr uint32_t kCatChunk = 256;
constexpr uint32_t kCopyChunk = 4096;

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

// Parses exactly one path argument (default_path when absent and non-null).
bool OnePath(const char* args, const char* default_path, char* path) {
  const char* rest = NextToken(args, path, kVfsPathMax);
  if (path[0] == '\0') {
    if (default_path == nullptr) {
      return false;
    }
    strcpy(path, default_path);
  }
  return *SkipSpaces(rest) == '\0';
}

struct Time {
  unsigned year, month, day, hour, minute;
};

Time ToTime(uint64_t unix_seconds) {
  const DateTime dt = UnixToDateTime(unix_seconds);
  return {dt.year, dt.month, dt.day, dt.hour, dt.minute};
}

void PrintTime(Output& out, uint64_t mtime) {
  if (mtime == 0) {
    out.Text("                 ");
    return;
  }
  const Time t = ToTime(mtime);
  out.Text("%04u-%02u-%02u %02u:%02u ", t.year, t.month, t.day, t.hour,
           t.minute);
}

ErrorKind FsErrorKind(FsError e) {
  switch (e) {
    case FsError::kNotFound:
      return ErrorKind::kNotFound;
    case FsError::kBusy:
      return ErrorKind::kBusy;
    case FsError::kIo:
      return ErrorKind::kIo;
    default:
      return ErrorKind::kFailed;
  }
}

Status Fail(FsError e) { return Failure(FsErrorMessage(e), FsErrorKind(e)); }

Status CmdLs(const char* args, Output& out) {
  char path[kVfsPathMax];
  if (!OnePath(args, "/", path)) {
    return UsageError();
  }
  int fd;
  FsError e = VfsOpen(path, kVfsRead, &fd);
  if (e != FsError::kOk) {
    return Fail(e);
  }
  out.Str("path", path);
  out.BeginArray("entries");
  bool complete = true;
  for (;;) {
    VfsDirEntry entry;
    bool got;
    e = VfsReadDir(fd, &entry, &got);
    if (e != FsError::kOk) {
      complete = false;
      break;
    }
    if (!got) {
      break;
    }
    out.Text("%c %10u ", entry.is_dir ? 'd' : '-', entry.size);
    PrintTime(out, entry.mtime);
    out.Text("%s%s\n", entry.name, entry.is_dir ? "/" : "");
    out.BeginObject();
    out.Str("name", entry.name);
    out.Str("type", entry.is_dir ? "dir" : "file");
    out.Uint("size", entry.size);
    out.Uint("mtime", entry.mtime);
    out.EndObject();
  }
  out.EndArray();
  out.Bool("complete", complete);
  if (!complete) {
    out.Text("ls: %s\n", FsErrorMessage(e));
  }
  VfsClose(fd);
  return Ok();
}

Status CmdCat(const char* args, Output& out) {
  char path[kVfsPathMax];
  if (!OnePath(args, nullptr, path)) {
    return UsageError();
  }
  int fd;
  FsError e = VfsOpen(path, kVfsRead, &fd);
  if (e != FsError::kOk) {
    return Fail(e);
  }
  char buf[kCatChunk + 1];
  const uint32_t limit = out.json() ? kJsonCatMax : 0xffffffffu;
  // JSON mode keeps the whole document intact, so read before printing.
  char json_buf[kJsonCatMax + 1];
  uint32_t total = 0;
  char last = '\n';
  bool truncated = false;
  while (e == FsError::kOk) {
    uint32_t done;
    e = VfsRead(fd, buf, kCatChunk, &done);
    if (e != FsError::kOk || done == 0) {
      break;
    }
    for (uint32_t i = 0; i < done; ++i) {
      if (buf[i] == '\0') {
        buf[i] = '.';
      }
    }
    if (out.json()) {
      uint32_t keep = done;
      if (total + keep > limit) {
        keep = limit - total;
        truncated = true;
      }
      memcpy(json_buf + total, buf, keep);
      total += keep;
      if (truncated) {
        break;
      }
    } else {
      buf[done] = '\0';
      out.Text("%s", buf);
      total += done;
      last = buf[done - 1];
    }
  }
  VfsClose(fd);
  if (e != FsError::kOk) {
    return Fail(e);
  }
  if (last != '\n') {
    out.Text("\n");
  }
  json_buf[total < kJsonCatMax ? total : kJsonCatMax] = '\0';
  if (out.json()) {
    out.Str("path", path);
    out.Str("content", json_buf);
    out.Bool("truncated", truncated);
  }
  return Ok();
}

Status CmdWrite(const char* args, Output& out) {
  char path[kVfsPathMax];
  const char* text = NextToken(args, path, sizeof(path));
  if (path[0] == '\0') {
    return UsageError();
  }
  if (*text == ' ') {
    ++text;
  }
  const uint32_t n = static_cast<uint32_t>(strlen(text));
  const FsError e = VfsWriteFile(path, text, n);
  if (e != FsError::kOk) {
    return Fail(e);
  }
  out.Text("wrote %u bytes to %s\n", n, path);
  out.Str("path", path);
  out.Uint("bytes", n);
  return Ok();
}

Status CmdCp(const char* args, Output& out) {
  char src[kVfsPathMax];
  char dst[kVfsPathMax];
  const char* rest = NextToken(args, src, sizeof(src));
  rest = NextToken(rest, dst, sizeof(dst));
  if (src[0] == '\0' || dst[0] == '\0' || *SkipSpaces(rest) != '\0') {
    return UsageError();
  }
  int in;
  FsError e = VfsOpen(src, kVfsRead, &in);
  if (e != FsError::kOk) {
    return Fail(e);
  }
  int outfd;
  e = VfsOpen(dst, kVfsWrite | kVfsCreate | kVfsTruncate, &outfd);
  if (e != FsError::kOk) {
    VfsClose(in);
    return Fail(e);
  }
  uint8_t buf[kCopyChunk];
  uint64_t total = 0;
  for (;;) {
    uint32_t got;
    e = VfsRead(in, buf, sizeof(buf), &got);
    if (e != FsError::kOk || got == 0) {
      break;
    }
    uint32_t put;
    e = VfsWrite(outfd, buf, got, &put);
    if (e != FsError::kOk) {
      break;
    }
    total += put;
  }
  VfsClose(in);
  VfsClose(outfd);
  if (e != FsError::kOk) {
    return Fail(e);
  }
  out.Text("copied %lu bytes\n", total);
  out.Str("src", src);
  out.Str("dst", dst);
  out.Uint("bytes", total);
  return Ok();
}

Status CmdMkdir(const char* args, Output& out) {
  char path[kVfsPathMax];
  if (!OnePath(args, nullptr, path)) {
    return UsageError();
  }
  const FsError e = VfsMkdir(path);
  if (e != FsError::kOk) {
    return Fail(e);
  }
  out.Text("created %s\n", path);
  out.Str("path", path);
  return Ok();
}

Status CmdRm(const char* args, Output& out) {
  char path[kVfsPathMax];
  if (!OnePath(args, nullptr, path)) {
    return UsageError();
  }
  const FsError e = VfsRemove(path);
  if (e != FsError::kOk) {
    return Fail(e);
  }
  out.Text("removed %s\n", path);
  out.Str("path", path);
  return Ok();
}

Status CmdStat(const char* args, Output& out) {
  char path[kVfsPathMax];
  if (!OnePath(args, nullptr, path)) {
    return UsageError();
  }
  VfsStatInfo st;
  const FsError e = VfsStat(path, &st);
  if (e != FsError::kOk) {
    return Fail(e);
  }
  out.Text("path: %s\ntype: %s\nsize: %u\n", path, st.is_dir ? "dir" : "file",
           st.size);
  if (st.mtime != 0) {
    const Time t = ToTime(st.mtime);
    out.Text("mtime: %04u-%02u-%02u %02u:%02u\n", t.year, t.month, t.day,
             t.hour, t.minute);
  }
  out.Str("path", path);
  out.Str("type", st.is_dir ? "dir" : "file");
  out.Uint("size", st.size);
  out.Uint("mtime", st.mtime);
  return Ok();
}

Status CmdMount(const char* args, Output& out) {
  char dev[16];
  char path[kVfsPathMax];
  const char* rest = NextToken(args, dev, sizeof(dev));
  rest = NextToken(rest, path, sizeof(path));
  if (dev[0] != '\0') {
    if (path[0] == '\0' || *SkipSpaces(rest) != '\0') {
      return UsageError();
    }
    const FsError e = VfsMount(dev, path);
    if (e != FsError::kOk) {
      return Fail(e);
    }
    out.Text("mounted %s at %s\n", dev, path);
    out.Str("device", dev);
    out.Str("path", path);
    return Ok();
  }
  out.BeginArray("mounts");
  VfsMountInfo m;
  for (int i = 0; VfsMountAt(i, &m); ++i) {
    out.Text("%s on %s (label '%s')\n", m.device, m.path, m.label);
    out.BeginObject();
    out.Str("device", m.device);
    out.Str("path", m.path);
    out.Str("label", m.label);
    out.Str("fstype", "fat32");
    out.EndObject();
  }
  out.EndArray();
  return Ok();
}

Status CmdDf(const char* args, Output& out) {
  if (*SkipSpaces(args) != '\0') {
    return UsageError();
  }
  out.Text("DEVICE       SIZE(KiB)    USED(KiB)    FREE(KiB)  MOUNT\n");
  out.BeginArray("volumes");
  VfsMountInfo m;
  for (int i = 0; VfsMountAt(i, &m); ++i) {
    const uint64_t total =
        static_cast<uint64_t>(m.total_clusters) * m.cluster_bytes / 1024;
    const uint64_t free =
        static_cast<uint64_t>(m.free_clusters) * m.cluster_bytes / 1024;
    PrintPadded(out, m.device, 12);
    out.Text("%12lu %12lu %12lu  %s\n", total, total - free, free, m.path);
    out.BeginObject();
    out.Str("device", m.device);
    out.Str("path", m.path);
    out.Uint("cluster_bytes", m.cluster_bytes);
    out.Uint("total_bytes", total * 1024);
    out.Uint("free_bytes", free * 1024);
    out.EndObject();
  }
  out.EndArray();
  return Ok();
}

const Command kCommands[] = {
    {"ls", "list a directory", "ls [PATH]", CmdLs},
    {"cat", "print a file", "cat PATH", CmdCat},
    {"write", "create or replace a file with text", "write PATH TEXT",
     CmdWrite},
    {"cp", "copy a file", "cp SRC DST", CmdCp},
    {"mkdir", "create a directory", "mkdir PATH", CmdMkdir},
    {"rm", "remove a file or an empty directory", "rm PATH", CmdRm},
    {"stat", "show file information", "stat PATH", CmdStat},
    {"mount", "list mounts or mount a block device", "mount [DEV PATH]",
     CmdMount},
    {"df", "show volume usage", "df", CmdDf},
};

}  // namespace

const CommandTable kFsCommands = {kCommands,
                                  sizeof(kCommands) / sizeof(kCommands[0])};
