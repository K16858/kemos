#include "proc/syscall.hpp"

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "cpu/interrupt_guard.hpp"
#include "cpu/segment.hpp"
#include "drivers/rtc.hpp"
#include "lib/config.hpp"
#include "fs/vfs.hpp"
#include "graphics/console.hpp"
#include "graphics/font.hpp"
#include "input/readline.hpp"
#include "proc/errno_map.hpp"
#include "proc/pipe.hpp"
#include "interrupt/timer.hpp"
#include "memory/frame.hpp"
#include "memory/heap.hpp"
#include "memory/memory.hpp"
#include "memory/paging.hpp"
#include "net/dns.hpp"
#include "net/tcp.hpp"
#include "net/tls.hpp"
#include "proc/process.hpp"
#include "proc/programs.hpp"
#include "proc/syscall_numbers.h"
#include "proc/udrv.hpp"
#include "shell/command.hpp"
#include "shell/pipeline.hpp"
#include "shell/printk.hpp"
#include "shell/shell.hpp"

extern "C" void SyscallEntry();
extern "C" void* memset(void*, int, size_t);

namespace {

constexpr uint32_t kMsrEfer = 0xC0000080;
constexpr uint32_t kMsrStar = 0xC0000081;
constexpr uint32_t kMsrLstar = 0xC0000082;
constexpr uint32_t kMsrFmask = 0xC0000084;
constexpr uint64_t kEferSce = 1;
// 入口でIF(割り込み)・DF・TFを落とす
constexpr uint64_t kFmask = (1u << 9) | (1u << 10) | (1u << 8);

static_assert(OPEN_READ == kVfsRead && OPEN_WRITE == kVfsWrite &&
              OPEN_CREATE == kVfsCreate && OPEN_TRUNC == kVfsTruncate &&
              OPEN_APPEND == kVfsAppend);
static_assert(sizeof(UserDirent::name) == kVfsNameMax + 1);

constexpr uint32_t kOpenFlagsMask = OPEN_READ | OPEN_WRITE | OPEN_CREATE | OPEN_TRUNC | OPEN_APPEND;
constexpr size_t kFileChunk = 1 << 20;
constexpr size_t kPipeChunk = 512;
constexpr size_t kSocketChunk = 1024;
constexpr size_t kArgBytesMax = 1024;
constexpr size_t kWriteChunk = 4096;
constexpr size_t kConfigKeyMax = 64;
constexpr size_t kConfigValueMax = 512;
constexpr size_t kReadMax = 4096;
constexpr size_t kRawReadMax = 128;

// syscall_entry.asm が積む並びと一致させる
struct SyscallFrame {
  uint64_t r9, r8, r10, rdx, rsi, rdi, rax, r11, rcx, rsp;
};

uint64_t ReadMsr(uint32_t msr) {
  uint32_t lo, hi;
  __asm__ volatile("rdmsr" : "=a"(lo), "=d"(hi) : "c"(msr));
  return (static_cast<uint64_t>(hi) << 32) | lo;
}

void WriteMsr(uint32_t msr, uint64_t value) {
  __asm__ volatile("wrmsr"
                   :
                   : "c"(msr), "a"(static_cast<uint32_t>(value)),
                     "d"(static_cast<uint32_t>(value >> 32)));
}

void Capture(ProcessCapture* capture, const char* data, size_t n) {
  size_t room = capture->cap - capture->len;
  if (n > room) {
    n = room;
    capture->truncated = true;
  }
  for (size_t i = 0; i < n; ++i) {
    capture->buf[capture->len++] = data[i];
  }
}

// ユーザ文字列をNUL込みでmax以内にコピーする。長さを返し、読めなければ-EFAULT、収まらなければ-EINVAL
int64_t CopyString(const Process* proc, uint64_t user, char* out, size_t max) {
  size_t n = 0;
  while (n < max) {
    size_t chunk = kPageSize - ((user + n) & (kPageSize - 1));
    if (chunk > max - n) {
      chunk = max - n;
    }
    if (!UserCopy(proc->as, user + n, out + n, chunk, false)) {
      return -EFAULT;
    }
    for (size_t i = 0; i < chunk; ++i) {
      if (out[n + i] == '\0') {
        return static_cast<int64_t>(n + i);
      }
    }
    n += chunk;
  }
  return -EINVAL;
}

int* FileSlot(Process* proc, uint64_t fd) {
  if (fd >= kMaxFds || proc->fds[fd].kind != FdKind::kFile) {
    return nullptr;
  }
  return &proc->fds[fd].handle;
}

FdEntry* SocketSlot(Process* proc, uint64_t fd) {
  if (fd >= kMaxFds || (proc->fds[fd].kind != FdKind::kTcp &&
                        proc->fds[fd].kind != FdKind::kTls)) {
    return nullptr;
  }
  return &proc->fds[fd];
}

int FreeFdSlot(const Process* proc) {
  for (int slot = kFirstFileFd; slot < kMaxFds; ++slot) {
    if (proc->fds[slot].kind == FdKind::kFree) {
      return slot;
    }
  }
  return -1;
}

int64_t SysOpen(Process* proc, uint64_t path_addr, uint64_t flags) {
  char path[kVfsPathMax];
  const int64_t len = CopyString(proc, path_addr, path, sizeof(path));
  if (len < 0) {
    return len;
  }
  if ((flags & ~kOpenFlagsMask) != 0) {
    return -EINVAL;
  }
  const int slot = FreeFdSlot(proc);
  if (slot < 0) {
    return -EMFILE;
  }
  int vfd;
  const FsError err = VfsOpen(path, static_cast<uint32_t>(flags), &vfd);
  if (err != FsError::kOk) {
    return ErrnoFromFs(err);
  }
  proc->fds[slot] = {FdKind::kFile, vfd, nullptr, 0};
  return slot;
}

int64_t SysClose(Process* proc, uint64_t fd) {
  if (fd < kMaxFds && (proc->fds[fd].kind == FdKind::kPipeRead ||
                       proc->fds[fd].kind == FdKind::kPipeWrite)) {
    Pipe* pipe = proc->fds[fd].pipe;
    const bool reader = proc->fds[fd].kind == FdKind::kPipeRead;
    proc->fds[fd].kind = FdKind::kFree;
    reader ? PipeCloseReader(pipe) : PipeCloseWriter(pipe);
    return 0;
  }
  const FdEntry* socket = SocketSlot(proc, fd);
  if (socket != nullptr) {
    const FdEntry entry = *socket;
    proc->fds[fd].kind = FdKind::kFree;
    if (entry.kind == FdKind::kTcp) {
      TcpClose(entry.handle);
    } else {
      TlsClose(entry.tls);
    }
    return 0;
  }
  int* slot = FileSlot(proc, fd);
  if (slot == nullptr) {
    return -EBADF;
  }
  proc->fds[fd].kind = FdKind::kFree;
  return ErrnoFromFs(VfsClose(*slot));
}

Mutex g_file_chunk_lock;
uint8_t g_file_chunk[kFileChunk];

int64_t SysFileRead(Process* proc, int vfd, uint64_t buf, uint64_t len) {
  MutexLock lock(g_file_chunk_lock);
  uint8_t* chunk = g_file_chunk;
  uint64_t done = 0;
  while (done < len) {
    const uint32_t want =
        len - done < kFileChunk ? static_cast<uint32_t>(len - done) : kFileChunk;
    uint32_t got = 0;
    const FsError err = VfsRead(vfd, chunk, want, &got);
    if (err != FsError::kOk) {
      return ErrnoFromFs(err);
    }
    if (!UserCopy(proc->as, buf + done, chunk, got, true)) {
      return -EFAULT;
    }
    done += got;
    if (got < want) {
      break;
    }
  }
  return static_cast<int64_t>(done);
}

int64_t SysFileWrite(Process* proc, int vfd, uint64_t buf, uint64_t len) {
  MutexLock lock(g_file_chunk_lock);
  uint8_t* chunk = g_file_chunk;
  uint64_t done = 0;
  while (done < len) {
    const uint32_t want =
        len - done < kFileChunk ? static_cast<uint32_t>(len - done) : kFileChunk;
    uint32_t put = 0;
    if (!UserCopy(proc->as, buf + done, chunk, want, false)) {
      return -EFAULT;
    }
    const FsError err = VfsWrite(vfd, chunk, want, &put);
    if (err != FsError::kOk) {
      return ErrnoFromFs(err);
    }
    done += put;
    if (put < want) {
      break;
    }
  }
  return static_cast<int64_t>(done);
}

int64_t SysSocketRead(Process* proc, const FdEntry& entry, uint64_t buf,
                      uint64_t len) {
  uint8_t chunk[kSocketChunk];
  const size_t want = len < kSocketChunk ? len : kSocketChunk;
  const int n = entry.kind == FdKind::kTcp
                    ? TcpRecv(entry.handle, chunk, want, entry.timeout_ms)
                    : TlsRead(entry.tls, chunk, want, entry.timeout_ms);
  if (n < 0) {
    return ErrnoFromNet(n);
  }
  return UserCopy(proc->as, buf, chunk, n, true) ? n : -EFAULT;
}

int64_t SysSocketWrite(Process* proc, const FdEntry& entry, uint64_t buf,
                       uint64_t len) {
  uint8_t chunk[kSocketChunk];
  uint64_t done = 0;
  while (done < len) {
    const size_t n = len - done < kSocketChunk ? len - done : kSocketChunk;
    if (!UserCopy(proc->as, buf + done, chunk, n, false)) {
      return -EFAULT;
    }
    const int rc = entry.kind == FdKind::kTcp ? TcpSend(entry.handle, chunk, n)
                                              : TlsWrite(entry.tls, chunk, n);
    if (rc < 0) {
      return ErrnoFromNet(rc);
    }
    done += n;
  }
  return static_cast<int64_t>(done);
}

int64_t SysPipeRead(Process* proc, Pipe* pipe, uint64_t buf, uint64_t len) {
  uint8_t chunk[kPipeChunk];
  const int64_t n =
      PipeRead(pipe, chunk, len < kPipeChunk ? len : kPipeChunk);
  if (n <= 0) {
    return n;
  }
  return UserCopy(proc->as, buf, chunk, n, true) ? n : -EFAULT;
}

int64_t SysPipeWrite(Process* proc, Pipe* pipe, uint64_t buf, uint64_t len) {
  uint8_t chunk[kPipeChunk];
  uint64_t done = 0;
  while (done < len) {
    const size_t n = len - done < kPipeChunk ? len - done : kPipeChunk;
    if (!UserCopy(proc->as, buf + done, chunk, n, false)) {
      return -EFAULT;
    }
    const int64_t rc = PipeWrite(pipe, chunk, n);
    if (rc < 0) {
      return rc;
    }
    done += n;
  }
  return static_cast<int64_t>(done);
}

int64_t SysDnsResolve(Process* proc, uint64_t name_addr) {
  char name[kDnsNameMax + 1];
  const int64_t len = CopyString(proc, name_addr, name, sizeof(name));
  if (len < 0) {
    return len;
  }
  DnsResult result;
  const char* error = DnsResolve(name, result);
  if (error != nullptr) {
    return ErrnoFromDns(error);
  }
  return (static_cast<int64_t>(result.ip[0]) << 24) | (result.ip[1] << 16) |
         (result.ip[2] << 8) | result.ip[3];
}

int64_t SysConnect(Process* proc, FdKind kind, uint64_t ip_value, uint64_t port,
                   uint64_t host_addr, uint64_t timeout_ms) {
  char host[kDnsNameMax + 1];
  if (kind == FdKind::kTls) {
    const int64_t len = CopyString(proc, host_addr, host, sizeof(host));
    if (len < 0) {
      return len;
    }
  }
  if (ip_value > UINT32_MAX || port == 0 || port > UINT16_MAX ||
      timeout_ms == 0 || timeout_ms > UINT32_MAX) {
    return -EINVAL;
  }
  const int slot = FreeFdSlot(proc);
  if (slot < 0) {
    return -EMFILE;
  }
  const uint8_t ip[4] = {static_cast<uint8_t>(ip_value >> 24),
                         static_cast<uint8_t>(ip_value >> 16),
                         static_cast<uint8_t>(ip_value >> 8),
                         static_cast<uint8_t>(ip_value)};
  FdEntry entry = {kind, -1, nullptr, static_cast<uint32_t>(timeout_ms)};
  if (kind == FdKind::kTcp) {
    entry.handle = TcpConnect(ip, static_cast<uint16_t>(port), entry.timeout_ms);
    if (entry.handle < 0) {
      return ErrnoFromNet(entry.handle);
    }
  } else {
    const char* message;
    const int rc = TlsOpen(ip, static_cast<uint16_t>(port), host,
                           entry.timeout_ms, &entry.tls, &message);
    if (rc != 0) {
      return ErrnoFromNet(rc);
    }
  }
  proc->fds[slot] = entry;
  return slot;
}

int64_t SysLseek(Process* proc, uint64_t fd, int64_t offset, uint64_t whence) {
  const int* slot = FileSlot(proc, fd);
  if (slot == nullptr) {
    return -EBADF;
  }
  uint64_t pos;
  const FsError err = VfsSeek(*slot, offset, static_cast<int>(whence), &pos);
  return err == FsError::kOk ? static_cast<int64_t>(pos) : ErrnoFromFs(err);
}

int64_t SysStat(Process* proc, uint64_t path_addr, uint64_t out_addr) {
  char path[kVfsPathMax];
  VfsStatInfo info;
  const int64_t len = CopyString(proc, path_addr, path, sizeof(path));
  if (len < 0) {
    return len;
  }
  const FsError err = VfsStat(path, &info);
  if (err != FsError::kOk) {
    return ErrnoFromFs(err);
  }
  UserStat st{info.size, info.is_dir ? 1u : 0u};
  return UserCopy(proc->as, out_addr, &st, sizeof(st), true) ? 0 : -EFAULT;
}

int64_t SysReadDir(Process* proc, uint64_t fd, uint64_t out_addr) {
  const int* slot = FileSlot(proc, fd);
  VfsDirEntry entry;
  bool got = false;
  if (slot == nullptr) {
    return -EBADF;
  }
  const FsError err = VfsReadDir(*slot, &entry, &got);
  if (err != FsError::kOk) {
    return ErrnoFromFs(err);
  }
  if (!got) {
    return 0;
  }
  UserDirent out{};
  for (size_t i = 0; entry.name[i] != '\0'; ++i) {
    out.name[i] = entry.name[i];
  }
  out.size = entry.size;
  out.is_dir = entry.is_dir ? 1 : 0;
  return UserCopy(proc->as, out_addr, &out, sizeof(out), true) ? 1 : -EFAULT;
}

int64_t SysPathOp(Process* proc, uint64_t path_addr, bool mkdir) {
  char path[kVfsPathMax];
  const int64_t len = CopyString(proc, path_addr, path, sizeof(path));
  if (len < 0) {
    return len;
  }
  return ErrnoFromFs(mkdir ? VfsMkdir(path) : VfsRemove(path));
}

int64_t SysChdir(Process* proc, uint64_t path_addr) {
  char path[kVfsPathMax];
  const int64_t len = CopyString(proc, path_addr, path, sizeof(path));
  return len < 0 ? len : ErrnoFromFs(VfsChdir(path));
}

int64_t SysGetcwd(Process* proc, uint64_t buf_addr, uint64_t cap) {
  const size_t len = strlen(proc->cwd);
  if (cap <= len) {
    return -ERANGE;
  }
  return UserCopy(proc->as, buf_addr, proc->cwd, len + 1, true)
             ? static_cast<int64_t>(len)
             : -EFAULT;
}

int64_t SysPipe(Process* proc, uint64_t fds_addr) {
  const int read_slot = FreeFdSlot(proc);
  if (read_slot < 0) {
    return -EMFILE;
  }
  proc->fds[read_slot].kind = FdKind::kPipeRead;
  const int write_slot = FreeFdSlot(proc);
  proc->fds[read_slot].kind = FdKind::kFree;
  if (write_slot < 0) {
    return -EMFILE;
  }
  Pipe* pipe = PipeCreate();
  if (pipe == nullptr) {
    return -ENOMEM;
  }
  int32_t fds[2] = {read_slot, write_slot};
  if (!UserCopy(proc->as, fds_addr, fds, sizeof(fds), true)) {
    PipeCloseReader(pipe);
    PipeCloseWriter(pipe);
    return -EFAULT;
  }
  proc->fds[read_slot] = {FdKind::kPipeRead, 0, nullptr, 0, pipe};
  proc->fds[write_slot] = {FdKind::kPipeWrite, 0, nullptr, 0, pipe};
  return 0;
}

// ユーザのargvを読む。argv[i]はstringsの中を指す。引数の数かエラーを返す
int64_t CopyArgv(Process* proc, uint64_t argv_addr, char* strings,
                 const char** argv) {
  int argc = 0;
  size_t used = 0;
  for (;; ++argc) {
    uint64_t arg_addr;
    if (argc == kMaxArgs) {
      return -EINVAL;
    }
    if (!UserCopy(proc->as, argv_addr + argc * sizeof(uint64_t), &arg_addr,
                  sizeof(arg_addr), false)) {
      return -EFAULT;
    }
    if (arg_addr == 0) {
      return argc;
    }
    const int64_t n = CopyString(proc, arg_addr, strings + used,
                                 kArgBytesMax - used);
    if (n < 0) {
      return n;
    }
    argv[argc] = strings + used;
    used += n + 1;
  }
}

int64_t SysSpawn(Process* proc, uint64_t path_addr, uint64_t argv_addr) {
  char path[kVfsPathMax];
  char strings[kArgBytesMax];
  const char* argv[kMaxArgs];
  const int64_t path_len = CopyString(proc, path_addr, path, sizeof(path));
  if (path_len < 0) {
    return path_len;
  }
  const int64_t argc = CopyArgv(proc, argv_addr, strings, argv);
  if (argc < 0) {
    return argc;
  }
  const char* error;
  return ProcessSpawnFile(path, static_cast<int>(argc), argv, false, proc,
                          nullptr, &error);
}

// fdが無い(-1)ならコンソール。有効なら*entryへ写す
bool StdioEntry(const Process* proc, int64_t fd, FdKind end, FdEntry* entry) {
  if (fd == -1) {
    *entry = {};
    return true;
  }
  if (fd < kFirstFileFd || fd >= kMaxFds ||
      (proc->fds[fd].kind != FdKind::kFile && proc->fds[fd].kind != end)) {
    return false;
  }
  *entry = proc->fds[fd];
  return true;
}

int64_t SysSpawnx(Process* proc, uint64_t argv_addr, int64_t in_fd,
                  int64_t out_fd, uint64_t flags) {
  char strings[kArgBytesMax];
  const char* argv[kMaxArgs];
  const int64_t argc = CopyArgv(proc, argv_addr, strings, argv);
  if (argc <= 0) {
    return argc < 0 ? argc : -EINVAL;
  }
  ProcessStdio stdio;
  if (!StdioEntry(proc, in_fd, FdKind::kPipeRead, &stdio.in) ||
      !StdioEntry(proc, out_fd, FdKind::kPipeWrite, &stdio.out)) {
    return -EBADF;
  }
  const char* error;
  const int pid =
      SpawnProgram(static_cast<int>(argc), argv,
                   (flags & SPAWN_BACKGROUND) != 0, stdio,
                   proc->console_shell, &error);
  if (pid >= 0) {
    if (in_fd != -1) {
      proc->fds[in_fd].kind = FdKind::kFree;
    }
    if (out_fd != -1) {
      proc->fds[out_fd].kind = FdKind::kFree;
    }
  }
  return pid;
}

int64_t SysKcmd(Process* proc, uint64_t line_addr, int64_t out_fd) {
  if (!proc->console_shell) {
    return -EACCES;
  }
  FdEntry* sink = nullptr;
  if (out_fd != -1) {
    if (out_fd < kFirstFileFd || out_fd >= kMaxFds ||
        (proc->fds[out_fd].kind != FdKind::kFile &&
         proc->fds[out_fd].kind != FdKind::kPipeWrite)) {
      return -EBADF;
    }
    sink = &proc->fds[out_fd];
  }
  char* line = static_cast<char*>(KMalloc(SHELL_LINE_MAX));
  if (line == nullptr) {
    return -ENOMEM;
  }
  int64_t result = CopyString(proc, line_addr, line, SHELL_LINE_MAX);
  if (result >= 0) {
    result = ShellRunUser(line, sink) ? 0 : 1;
  }
  KFree(line);
  if (ShellMachineRequested()) {
    ProcessExit(0);
  }
  return result;
}

int64_t SysNames(Process* proc, uint64_t kind, uint64_t index, uint64_t buf_addr,
                 uint64_t cap) {
  if (!proc->console_shell) {
    return -EACCES;
  }
  const char* name = nullptr;
  switch (kind) {
    case NAMES_COMMANDS:
      name = index < CommandCount() ? CommandAt(index).name : nullptr;
      break;
    case NAMES_PROGRAMS:
      name = index < ProgramCount() ? ProgramAt(index).name : nullptr;
      break;
    case NAMES_HISTORY:
      name = index < ReadLineHistoryCount() ? ReadLineHistoryAt(index) : nullptr;
      break;
    default:
      return -EINVAL;
  }
  if (name == nullptr) {
    return -ENOENT;
  }
  const size_t len = strlen(name);
  if (cap <= len) {
    return -ERANGE;
  }
  return UserCopy(proc->as, buf_addr, const_cast<char*>(name), len + 1, true)
             ? static_cast<int64_t>(len)
             : -EFAULT;
}

int64_t SysHistoryAdd(Process* proc, uint64_t line_addr) {
  if (!proc->console_shell) {
    return -EACCES;
  }
  char line[SHELL_LINE_MAX];
  const int64_t len = CopyString(proc, line_addr, line, sizeof(line));
  if (len < 0) {
    return len;
  }
  ReadLineHistoryAdd(line);
  return 0;
}

int64_t SysWait(Process* proc, uint64_t pid, uint64_t faulted_addr) {
  ProcessResult result;
  if (!ProcessWait(static_cast<uint32_t>(pid), &result)) {
    return -ECHILD;
  }
  int32_t faulted = result.faulted;
  if (faulted_addr != 0 &&
      !UserCopy(proc->as, faulted_addr, &faulted,
                sizeof(faulted), true)) {
    return -EFAULT;
  }
  return result.exit_code;
}

Mutex g_write_chunk_lock;
char g_write_chunk[kWriteChunk];

int64_t SysWrite(Process* proc, uint64_t fd, uint64_t buf, uint64_t len) {
  if (fd >= kMaxFds) {
    return -EBADF;
  }
  const FdEntry& entry = proc->fds[fd];
  switch (entry.kind) {
    case FdKind::kFile:
      return SysFileWrite(proc, entry.handle, buf, len);
    case FdKind::kTcp:
    case FdKind::kTls:
      return SysSocketWrite(proc, entry, buf, len);
    case FdKind::kPipeWrite:
      return SysPipeWrite(proc, entry.pipe, buf, len);
    case FdKind::kPipeRead:
      return -EBADF;
    case FdKind::kFree:
      break;
  }
  if (fd != 1 && fd != 2) {
    return -EBADF;
  }
  MutexLock lock(g_write_chunk_lock);
  uint64_t done = 0;
  while (done < len) {
    size_t n = len - done < kWriteChunk ? len - done : kWriteChunk;
    if (!UserCopy(proc->as, buf + done, g_write_chunk, n, false)) {
      return -EFAULT;
    }
    for (size_t i = 0; i < n; ++i) {
      if (g_write_chunk[i] == '\0') {
        g_write_chunk[i] = '?';
      }
    }
    {
      InterruptGuard guard;
      if (proc->capture != nullptr) {
        Capture(proc->capture, g_write_chunk, n);
        done += n;
        continue;
      }
    }
    PrintkWrite(g_write_chunk, n, !proc->raw_mode);
    done += n;
  }
  return static_cast<int64_t>(done);
}

int64_t SysReadRaw(Process* proc, uint64_t buf, uint64_t len) {
  if (len == 0) {
    return 0;
  }
  char data[kRawReadMax];
  const size_t n = ShellReadRaw(data, len < kRawReadMax ? len : kRawReadMax);
  if (n == 0) {
    return -EINTR;
  }
  return UserCopy(proc->as, buf, data, n, true) ? static_cast<int64_t>(n)
                                                : -EFAULT;
}

int64_t SysTermRead(Process* proc, uint64_t buf, uint64_t len) {
  return proc->raw_mode ? SysReadRaw(proc, buf, len) : -EINVAL;
}

int64_t SysTermScroll(int64_t lines) {
  Console* console = ReadLineConsole();
  if (console == nullptr) {
    return -EINVAL;
  }
  if (lines == 0) {
    console->ScrollToBottom();
  } else {
    console->ScrollView(static_cast<int>(lines));
  }
  return 0;
}

int64_t SysTermRaw(Process* proc, uint64_t on) {
  proc->raw_mode = on != 0;
  ReadLineSetRaw(proc->raw_mode);
  return 0;
}

// 1行読む。行末の '\n' を含めて返し、len に収まらない分は捨てる
int64_t SysRead(Process* proc, uint64_t fd, uint64_t buf, uint64_t len) {
  if (fd >= kMaxFds) {
    return -EBADF;
  }
  const FdEntry& entry = proc->fds[fd];
  switch (entry.kind) {
    case FdKind::kFile:
      return SysFileRead(proc, entry.handle, buf, len);
    case FdKind::kTcp:
    case FdKind::kTls:
      return SysSocketRead(proc, entry, buf, len);
    case FdKind::kPipeRead:
      return SysPipeRead(proc, entry.pipe, buf, len);
    case FdKind::kPipeWrite:
      return -EBADF;
    case FdKind::kFree:
      break;
  }
  if (fd != 0) {
    return -EBADF;
  }
  if (proc->raw_mode) {
    return SysReadRaw(proc, buf, len);
  }
  char* line = static_cast<char*>(KMalloc(kReadMax + 1));
  if (line == nullptr) {
    return -ENOMEM;
  }
  const bool fits = ShellReadLine(line, kReadMax);
  int64_t result;
  if (TaskKillRequested()) {
    result = -EINTR;
  } else if (!fits) {
    result = -ERANGE;
  } else {
    size_t n = strlen(line);
    line[n++] = '\n';
    if (n > len) {
      n = len;
    }
    result = UserCopy(proc->as, buf, line, n, true) ? static_cast<int64_t>(n)
                                                    : -EFAULT;
  }
  KFree(line);
  return result;
}

int64_t SysShell(Process* proc, uint64_t line_addr, uint64_t buf_addr, uint64_t cap) {
  if (cap == 0 || cap > SHELL_BUF_MAX) {
    return -EINVAL;
  }
  char* line = static_cast<char*>(KMalloc(SHELL_LINE_MAX + cap));
  if (line == nullptr) {
    return -ENOMEM;
  }
  char* buf = line + SHELL_LINE_MAX;
  size_t len;
  int64_t result = CopyString(proc, line_addr, line, SHELL_LINE_MAX);
  if (result >= 0) {
    if (!ShellRunCaptured(line, buf, cap, &len)) {
      result = -ERANGE;
    } else {
      result = UserCopy(proc->as, buf_addr, buf, len, true)
                   ? static_cast<int64_t>(len)
                   : -EFAULT;
    }
  }
  KFree(line);
  return result;
}

int64_t ErrnoFromConfig(ConfigStatus status) {
  switch (status) {
    case ConfigStatus::kOk:
      return 0;
    case ConfigStatus::kNoFile:
    case ConfigStatus::kMissing:
      return -ENOENT;
    case ConfigStatus::kNoMemory:
      return -ENOMEM;
    case ConfigStatus::kTooLong:
      return -ERANGE;
    case ConfigStatus::kIo:
      return -EIO;
    case ConfigStatus::kTooLarge:
    case ConfigStatus::kMalformed:
      return -EINVAL;
  }
  return -EIO;
}

int64_t SysConfigGet(Process* proc, uint64_t key_addr, uint64_t buf_addr,
                     uint64_t cap) {
  if (!proc->config_access) {
    return -EACCES;
  }
  char key[kConfigKeyMax];
  const int64_t key_len = CopyString(proc, key_addr, key, sizeof(key));
  if (key_len < 0) {
    return key_len;
  }
  if (cap == 0) {
    return -EINVAL;
  }
  char value[kConfigValueMax];
  int64_t result = ErrnoFromConfig(
      ConfigGet(key, value, cap < sizeof(value) ? cap : sizeof(value)));
  if (result == 0) {
    const size_t len = strlen(value);
    result = UserCopy(proc->as, buf_addr, value, len + 1, true)
                 ? static_cast<int64_t>(len)
                 : -EFAULT;
  }
  for (volatile char* c = value; c != value + sizeof(value); ++c) {
    *c = 0;
  }
  return result;
}

void ShrinkHeap(Process* proc, uint64_t top) {
  while (proc->heap_top > top) {
    proc->heap_top -= kPageSize;
    uint64_t phys;
    if (UserTranslate(proc->as, proc->heap_top, false, &phys)) {
      UnmapUserPage(proc->as, proc->heap_top);
      FreePage(phys);
    }
  }
}

int64_t SysBrk(Process* proc, uint64_t addr) {
  if (addr == 0) {
    return static_cast<int64_t>(proc->brk);
  }
  if (addr < kUserHeapBase || addr - kUserHeapBase > kUserHeapMax) {
    return -ENOMEM;
  }
  const uint64_t top = (addr + kPageSize - 1) & ~(kPageSize - 1);
  while (proc->heap_top < top) {
    const uint64_t frame = AllocPage();
    if (frame == 0) {
      ShrinkHeap(proc, (proc->brk + kPageSize - 1) & ~(kPageSize - 1));
      return -ENOMEM;
    }
    memset(PhysToVirt(frame), 0, kPageSize);
    if (!MapUserPage(proc->as, proc->heap_top, frame,
                     kPageWritable | kPageNoExecute)) {
      FreePage(frame);
      ShrinkHeap(proc, (proc->brk + kPageSize - 1) & ~(kPageSize - 1));
      return -ENOMEM;
    }
    proc->heap_top += kPageSize;
  }
  ShrinkHeap(proc, top);
  proc->brk = addr;
  return static_cast<int64_t>(addr);
}

}  // namespace

extern "C" void SyscallDispatch(SyscallFrame* frame) {
  Process* proc = ProcessCurrent();
  int64_t result = -ENOSYS;
  switch (frame->rax) {
    case SYS_EXIT:
      ProcessExit(static_cast<int>(frame->rdi));
    case SYS_WRITE:
      result = SysWrite(proc, frame->rdi, frame->rsi, frame->rdx);
      break;
    case SYS_READ:
      result = SysRead(proc, frame->rdi, frame->rsi, frame->rdx);
      break;
    case SYS_GETPID:
      result = proc->pid;
      break;
    case SYS_SLEEP_MS:
      SleepMs(static_cast<uint32_t>(frame->rdi));
      result = 0;
      break;
    case SYS_UPTIME_MS:
      result = static_cast<int64_t>(TimerGetTicks() * 1000 / TimerFrequency());
      break;
    case SYS_OPEN:
      result = SysOpen(proc, frame->rdi, frame->rsi);
      break;
    case SYS_CLOSE:
      result = SysClose(proc, frame->rdi);
      break;
    case SYS_LSEEK:
      result = SysLseek(proc, frame->rdi, static_cast<int64_t>(frame->rsi), frame->rdx);
      break;
    case SYS_STAT:
      result = SysStat(proc, frame->rdi, frame->rsi);
      break;
    case SYS_READDIR:
      result = SysReadDir(proc, frame->rdi, frame->rsi);
      break;
    case SYS_MKDIR:
      result = SysPathOp(proc, frame->rdi, true);
      break;
    case SYS_UNLINK:
      result = SysPathOp(proc, frame->rdi, false);
      break;
    case SYS_CHDIR:
      result = SysChdir(proc, frame->rdi);
      break;
    case SYS_GETCWD:
      result = SysGetcwd(proc, frame->rdi, frame->rsi);
      break;
    case SYS_SPAWN:
      result = SysSpawn(proc, frame->rdi, frame->rsi);
      break;
    case SYS_WAIT:
      result = SysWait(proc, frame->rdi, 0);
      break;
    case SYS_WAITX:
      result = SysWait(proc, frame->rdi, frame->rsi);
      break;
    case SYS_KCMD:
      result = SysKcmd(proc, frame->rdi, static_cast<int64_t>(frame->rsi));
      break;
    case SYS_NAMES:
      result = SysNames(proc, frame->rdi, frame->rsi, frame->rdx, frame->r10);
      break;
    case SYS_HISTORY_ADD:
      result = SysHistoryAdd(proc, frame->rdi);
      break;
    case SYS_SPAWNX:
      result = SysSpawnx(proc, frame->rdi, static_cast<int64_t>(frame->rsi),
                         static_cast<int64_t>(frame->rdx), frame->r10);
      break;
    case SYS_DNS_RESOLVE:
      result = SysDnsResolve(proc, frame->rdi);
      break;
    case SYS_TCP_CONNECT:
      result = SysConnect(proc, FdKind::kTcp, frame->rdi, frame->rsi, 0,
                          frame->rdx);
      break;
    case SYS_TLS_CONNECT:
      result = SysConnect(proc, FdKind::kTls, frame->rdi, frame->rsi,
                          frame->rdx, frame->r10);
      break;
    case SYS_PIPE:
      result = SysPipe(proc, frame->rdi);
      break;
    case SYS_SHELL:
      result = SysShell(proc, frame->rdi, frame->rsi, frame->rdx);
      break;
    case SYS_CONFIG_GET:
      result = SysConfigGet(proc, frame->rdi, frame->rsi, frame->rdx);
      break;
    case SYS_TERM_RAW:
      result = SysTermRaw(proc, frame->rdi);
      break;
    case SYS_TERM_READ:
      result = SysTermRead(proc, frame->rdi, frame->rsi);
      break;
    case SYS_TERM_SCROLL:
      result = SysTermScroll(static_cast<int64_t>(frame->rdi));
      break;
    case SYS_TERM_SIZE:
      result = (GetLogConsole()->Rows() << 16) | GetLogConsole()->Columns();
      break;
    case SYS_CELL_WIDTH:
      result = LookupGlyph(static_cast<char32_t>(frame->rdi)).cells;
      break;
    case SYS_SVC_HEARTBEAT:
      ProcessHeartbeat();
      result = 0;
      break;
    case SYS_TIME:
      result = static_cast<int64_t>(WallClockUnixSeconds());
      break;
    case SYS_BRK:
      result = SysBrk(proc, frame->rdi);
      break;
    default:
      result = UdrvSyscall(proc, frame->rax, frame->rdi, frame->rsi,
                           frame->rdx, frame->r10);
      break;
  }
  ProcessKillPoint();
  frame->rax = static_cast<uint64_t>(result);
}

void SyscallInit() {
  WriteMsr(kMsrEfer, ReadMsr(kMsrEfer) | kEferSce);
  WriteMsr(kMsrStar, (static_cast<uint64_t>(kKernelSS) << 48) |
                         (static_cast<uint64_t>(kKernelCS) << 32));
  WriteMsr(kMsrLstar, reinterpret_cast<uint64_t>(SyscallEntry));
  WriteMsr(kMsrFmask, kFmask);
}
