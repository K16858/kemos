#include <cstdint>
#include <cstring>

#include "fs/vfs.hpp"
#include "memory/heap.hpp"
#include "shell/command.hpp"

namespace {

constexpr uint32_t kJsonCatMax = 2048;
constexpr uint32_t kCatChunk = 4096;
constexpr uint32_t kCopyChunk = 65536;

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

ErrorKind FsErrorKind(FsError e) {
  switch (e) {
    case FsError::kNotFound:
      return ErrorKind::kNotFound;
    case FsError::kBusy:
      return ErrorKind::kBusy;
    case FsError::kIo:
      return ErrorKind::kIo;
    case FsError::kDenied:
      return ErrorKind::kRefused;
    default:
      return ErrorKind::kFailed;
  }
}

Status Fail(FsError e) { return Failure(FsErrorMessage(e), FsErrorKind(e)); }

Status CmdCd(const char* args, Output& out) {
  char path[kVfsPathMax];
  if (!OnePath(args, "/", path)) {
    return UsageError();
  }
  const FsError e = VfsChdir(path);
  if (e != FsError::kOk) {
    return Fail(e);
  }
  VfsGetCwd(path);
  out.Str("cwd", path);
  return Ok();
}

Status CmdPwd(const char* args, Output& out) {
  if (*SkipSpaces(args) != '\0') {
    return UsageError();
  }
  char cwd[kVfsPathMax];
  VfsGetCwd(cwd);
  out.Str("cwd", cwd);
  return Ok();
}

Status CmdLs(const char* args, Output& out) {
  char path[kVfsPathMax];
  char cwd[kVfsPathMax];
  VfsGetCwd(cwd);
  if (!OnePath(args, cwd, path)) {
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
    out.BeginObject();
    out.Str("name", entry.name);
    out.Str("type", entry.is_dir ? "dir" : "file");
    out.Size("size", entry.size);
    out.Time("mtime", entry.mtime);
    out.EndObject();
  }
  out.EndArray();
  out.Bool("complete", complete);
  if (!complete) {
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
  char buf[kCatChunk];
  const uint32_t limit = out.json() ? kJsonCatMax : 0xffffffffu;
  uint32_t total = 0;
  bool truncated = false;
  bool started = false;
  for (;;) {
    uint32_t done;
    e = VfsRead(fd, buf, kCatChunk, &done);
    if (!started) {
      if (e != FsError::kOk) {
        VfsClose(fd);
        return Fail(e);
      }
      out.BeginStr("content");
      started = true;
    }
    if (e != FsError::kOk || done == 0) {
      break;
    }
    for (uint32_t i = 0; i < done; ++i) {
      if (buf[i] == '\0') {
        buf[i] = '.';
      }
    }
    if (total + done > limit) {
      done = limit - total;
      truncated = true;
    }
    out.StrChunk(buf, done);
    total += done;
    if (truncated) {
      break;
    }
  }
  out.EndStr();
  VfsClose(fd);
  if (out.json()) {
    out.Str("path", path);
    out.Bool("truncated", truncated);
    out.Bool("complete", e == FsError::kOk);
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
  out.Str("path", path);
  out.Size("bytes", n);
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
  uint8_t* buf = static_cast<uint8_t*>(KMalloc(kCopyChunk));
  if (buf == nullptr) {
    VfsClose(in);
    VfsClose(outfd);
    return Fail(FsError::kNoSpace);
  }
  uint64_t total = 0;
  for (;;) {
    uint32_t got;
    e = VfsRead(in, buf, kCopyChunk, &got);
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
  KFree(buf);
  VfsClose(in);
  VfsClose(outfd);
  if (e != FsError::kOk) {
    return Fail(e);
  }
  out.Str("src", src);
  out.Str("dst", dst);
  out.Size("bytes", total);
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
  out.Str("path", path);
  return Ok();
}

Status CmdRmdir(const char* args, Output& out) {
  char path[kVfsPathMax];
  if (!OnePath(args, nullptr, path)) {
    return UsageError();
  }
  VfsStatInfo st;
  FsError e = VfsStat(path, &st);
  if (e == FsError::kOk && !st.is_dir) {
    e = FsError::kNotDir;
  }
  if (e == FsError::kOk) {
    e = VfsRemove(path);
  }
  if (e != FsError::kOk) {
    return Fail(e);
  }
  out.Str("path", path);
  return Ok();
}

Status CmdTouch(const char* args, Output& out) {
  char path[kVfsPathMax];
  if (!OnePath(args, nullptr, path)) {
    return UsageError();
  }
  int fd;
  FsError e = VfsOpen(path, kVfsWrite | kVfsCreate, &fd);
  if (e != FsError::kOk) {
    return Fail(e);
  }
  VfsStatInfo st;
  e = VfsStat(path, &st);
  if (e == FsError::kOk) {
    e = VfsTruncate(fd, st.size);
  }
  VfsClose(fd);
  if (e != FsError::kOk) {
    return Fail(e);
  }
  out.Str("path", path);
  return Ok();
}

Status CmdMv(const char* args, Output& out) {
  char src[kVfsPathMax];
  char dst[kVfsPathMax];
  const char* rest = NextToken(args, src, sizeof(src));
  rest = NextToken(rest, dst, sizeof(dst));
  if (src[0] == '\0' || dst[0] == '\0' || *SkipSpaces(rest) != '\0') {
    return UsageError();
  }
  VfsStatInfo st;
  if (VfsStat(dst, &st) == FsError::kOk && st.is_dir) {
    const char* leaf = src;
    for (const char* p = src; *p != '\0'; ++p) {
      if (*p == '/' && p[1] != '\0') {
        leaf = p + 1;
      }
    }
    const size_t dst_len = strlen(dst);
    const bool slash = dst[dst_len - 1] == '/';
    if (dst_len + !slash + strlen(leaf) >= sizeof(dst)) {
      return Failure("path too long");
    }
    if (!slash) {
      dst[dst_len] = '/';
    }
    strcpy(dst + dst_len + !slash, leaf);
  }
  const FsError e = VfsRename(src, dst);
  if (e != FsError::kOk) {
    return Fail(e);
  }
  out.Str("src", src);
  out.Str("dst", dst);
  return Ok();
}

Status CmdUmount(const char* args, Output& out) {
  char path[kVfsPathMax];
  if (!OnePath(args, nullptr, path)) {
    return UsageError();
  }
  const FsError e = VfsUnmount(path);
  if (e != FsError::kOk) {
    return Fail(e);
  }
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
  out.Str("path", path);
  out.Str("type", st.is_dir ? "dir" : "file");
  out.Size("size", st.size);
  out.Time("mtime", st.mtime);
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
    out.Str("device", dev);
    out.Str("path", path);
    return Ok();
  }
  out.BeginArray("mounts");
  VfsMountInfo m;
  for (int i = 0; VfsMountAt(i, &m); ++i) {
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
  out.BeginArray("volumes");
  VfsMountInfo m;
  for (int i = 0; VfsMountAt(i, &m); ++i) {
    const uint64_t total =
        static_cast<uint64_t>(m.total_clusters) * m.cluster_bytes / 1024;
    const uint64_t free =
        static_cast<uint64_t>(m.free_clusters) * m.cluster_bytes / 1024;
    out.BeginObject();
    out.Str("device", m.device);
    out.Str("path", m.path);
    out.Size("cluster_bytes", m.cluster_bytes);
    out.Size("total_bytes", total * 1024);
    out.Size("free_bytes", free * 1024);
    out.EndObject();
  }
  out.EndArray();
  return Ok();
}

const Command kCommands[] = {
    {"cd", "change the working directory", "cd [PATH]", CmdCd},
    {"pwd", "show the working directory", "pwd", CmdPwd},
    {"ls", "list a directory", "ls [PATH]", CmdLs},
    {"cat", "print a file", "cat PATH", CmdCat},
    {"write", "create or replace a file with text", "write PATH TEXT",
     CmdWrite},
    {"cp", "copy a file", "cp SRC DST", CmdCp},
    {"mkdir", "create a directory", "mkdir PATH", CmdMkdir},
    {"rm", "remove a file or an empty directory", "rm PATH", CmdRm},
    {"rmdir", "remove an empty directory", "rmdir PATH", CmdRmdir},
    {"touch", "create an empty file or update its modification time",
     "touch PATH", CmdTouch},
    {"mv", "rename or move a file or directory within one volume (into DST if it is a directory)",
     "mv SRC DST", CmdMv},
    {"stat", "show file information", "stat PATH", CmdStat},
    {"mount", "list mounts or mount a block device", "mount [DEV PATH]",
     CmdMount},
    {"umount", "unmount the volume mounted at PATH", "umount PATH", CmdUmount},
    {"df", "show volume usage", "df", CmdDf},
};

}  // namespace

const CommandTable kFsCommands = {kCommands,
                                  sizeof(kCommands) / sizeof(kCommands[0])};
