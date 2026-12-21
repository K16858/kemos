#include "proc/process.hpp"

#include <cstring>

#include "cpu/interrupt_guard.hpp"
#include "cpu/segment.hpp"
#include "fs/vfs.hpp"
#include "input/readline.hpp"
#include "interrupt/asmfunc.h"
#include "interrupt/timer.hpp"
#include "memory/frame.hpp"
#include "memory/heap.hpp"
#include "memory/memory.hpp"
#include "net/tcp.hpp"
#include "net/tls.hpp"
#include "proc/elf.hpp"
#include "proc/errno_map.hpp"
#include "proc/pipe.hpp"
#include "proc/udrv.hpp"
#include "shell/printk.hpp"

extern "C" void* memset(void*, int, size_t);
extern "C" void* memcpy(void*, const void*, size_t);
extern "C" [[noreturn]] void EnterUserMode(uint64_t rip, uint64_t rsp);

namespace {

constexpr size_t kMaxArgBytes = 1024;
constexpr size_t kStackImageMax = kMaxArgBytes + (kMaxArgs + 3) * 8 + 16;

constexpr uint32_t kMaxElfFileSize = 1024 * 1024;

Process g_processes[kMaxProcesses];

uint64_t AlignUp16(uint64_t v) {
  return (v + 15) & ~15ull;
}

size_t StrLen(const char* s) {
  size_t n = 0;
  while (s[n] != '\0') {
    ++n;
  }
  return n;
}

Process* AllocSlot() {
  InterruptGuard guard;
  for (Process& p : g_processes) {
    if (!p.in_use) {
      p.in_use = true;
      p.exited = false;
      p.detached = false;
      p.pid = 0;
      p.parent = nullptr;
      p.exit_code = 0;
      p.faulted = false;
      p.raw_mode = false;
      p.capture = nullptr;
      p.heartbeat_tick = 0;
      p.config_access = false;
      p.console_shell = false;
      p.drv = nullptr;
      for (FdEntry& fd : p.fds) {
        fd.kind = FdKind::kFree;
      }
      p.as = nullptr;
      p.brk = kUserHeapBase;
      p.heap_top = kUserHeapBase;
      return &p;
    }
  }
  return nullptr;
}

void CloseFiles(Process* p) {
  for (FdEntry& fd : p->fds) {
    if (fd.kind == FdKind::kFile) {
      VfsClose(fd.handle);
    } else if (fd.kind == FdKind::kTcp) {
      TcpClose(fd.handle);
    } else if (fd.kind == FdKind::kTls) {
      TlsClose(fd.tls);
    } else if (fd.kind == FdKind::kPipeRead) {
      PipeCloseReader(fd.pipe);
    } else if (fd.kind == FdKind::kPipeWrite) {
      PipeCloseWriter(fd.pipe);
    }
    fd.kind = FdKind::kFree;
  }
}

const char* BaseName(const char* path) {
  const char* base = path;
  for (const char* c = path; *c != '\0'; ++c) {
    if (*c == '/') {
      base = c + 1;
    }
  }
  return base;
}

void OrphanChildren(Process* parent) {
  for (Process& child : g_processes) {
    if (!child.in_use || child.parent != parent) {
      continue;
    }
    child.parent = nullptr;
    child.detached = true;
    if (child.exited) {
      child.in_use = false;
    }
  }
}

void Finish(Process* p, int exit_code) {
  p->exited = true;
  p->exit_code = exit_code & 0xff;
  p->waiters.WakeAll();
  if (p->detached) {
    p->in_use = false;
  }
}

// SysV ABIの初期スタックを作る: [sp]=argc, argv[0..], NULL, envp(NULL)、その上に文字列
const char* BuildStack(AddressSpace* as, int argc, const char* const* argv,
                       uint64_t* sp_out) {
  if (argc < 0 || argc > kMaxArgs) {
    return "too many arguments";
  }
  size_t string_bytes = 0;
  for (int i = 0; i < argc; ++i) {
    string_bytes += StrLen(argv[i]) + 1;
  }
  if (string_bytes > kMaxArgBytes) {
    return "arguments too long";
  }
  const uint64_t strings_size = AlignUp16(string_bytes);
  const uint64_t words_size = AlignUp16((argc + 3) * 8);
  const uint64_t strings_base = kUserStackTop - strings_size;
  const uint64_t sp = strings_base - words_size;

  uint8_t image[kStackImageMax];
  memset(image, 0, sizeof(image));
  uint64_t* words = reinterpret_cast<uint64_t*>(image);
  words[0] = static_cast<uint64_t>(argc);
  size_t offset = 0;
  for (int i = 0; i < argc; ++i) {
    const size_t n = StrLen(argv[i]) + 1;
    memcpy(image + words_size + offset, argv[i], n);
    words[1 + i] = strings_base + offset;
    offset += n;
  }

  for (uint64_t page = kUserStackTop - kUserStackSize; page < kUserStackTop;
       page += kPageSize) {
    const uint64_t frame = AllocPage();
    if (frame == 0) {
      return "out of memory";
    }
    memset(PhysToVirt(frame), 0, kPageSize);
    if (!MapUserPage(as, page, frame, kPageWritable | kPageNoExecute)) {
      FreePage(frame);
      return "out of memory";
    }
  }
  if (!UserCopy(as, sp, image, words_size + strings_size, true)) {
    return "stack setup failed";
  }
  *sp_out = sp;
  return nullptr;
}

void PrintFault(const Process* p, uint64_t vector, uint64_t error_code,
                uint64_t rip) {
  printk("[pid %u %s] user fault: vector %lu error 0x%lx rip 0x%lx", p->pid,
         TaskCurrent()->name, vector, error_code, rip);
  if (vector == 14) {
    printk(" addr 0x%lx", GetCR2());
  }
  printk(" -- process killed\n");
}

void ProcessMain(void* arg) {
  const Process* p = static_cast<const Process*>(arg);
  EnterUserMode(p->entry, p->user_rsp);
}

}  // namespace

int ProcessSpawn(const char* name, const uint8_t* elf, size_t len, int argc,
                 const char* const* argv, bool detached, Process* parent,
                 ProcessCapture* capture, const char** error,
                 const PciDevice* grant, bool console,
                 const ProcessStdio* stdio) {
  const bool is_agent = strcmp(name, kAgentProgram) == 0;
  const Process* spawner = ProcessCurrent();
  const bool trusted = spawner == nullptr || spawner->console_shell;
  if (is_agent && !trusted) {
    *error = "the agent cannot be started by a program";
    return -EACCES;
  }
  Process* p = AllocSlot();
  if (p == nullptr) {
    *error = "too many processes";
    return -EAGAIN;
  }
  if (grant != nullptr) {
    p->drv = UdrvCreate(*grant);
    if (p->drv == nullptr) {
      p->in_use = false;
      *error = "device busy";
      return -EBUSY;
    }
  }
  p->as = AddressSpaceCreate();
  if (p->as == nullptr) {
    UdrvRelease(p);
    p->in_use = false;
    *error = "out of memory";
    return -ENOMEM;
  }
  *error = ElfLoad(p->as, elf, len, &p->entry);
  if (*error == nullptr) {
    *error = BuildStack(p->as, argc, argv, &p->user_rsp);
  }
  if (*error != nullptr) {
    UdrvRelease(p);
    AddressSpaceDestroy(p->as);
    p->in_use = false;
    return -EINVAL;
  }
  VfsGetCwd(p->cwd);
  if (stdio != nullptr) {
    p->fds[0] = stdio->in;
    p->fds[1] = stdio->out;
  }
  p->detached = detached;
  p->config_access = console && is_agent;
  p->console_shell = console && trusted && strcmp(name, kShellProgram) == 0;

  InterruptGuard guard;
  p->heartbeat_tick = TimerGetTicks();
  p->parent = parent;
  p->capture = parent != nullptr ? parent->capture : capture;
  Task* task = TaskCreateInSpace(name, ProcessMain, p, p->as->pml4_phys, p);
  if (task == nullptr) {
    UdrvRelease(p);
    AddressSpaceDestroy(p->as);
    p->in_use = false;
    *error = "out of memory";
    return -ENOMEM;
  }
  p->pid = task->id;
  return static_cast<int>(p->pid);
}

int ProcessSpawnFile(const char* path, int argc, const char* const* argv,
                     bool detached, Process* parent, ProcessCapture* capture,
                     const char** error, const PciDevice* grant, bool console,
                     const ProcessStdio* stdio) {
  VfsStatInfo info;
  FsError err = VfsStat(path, &info);
  if (err == FsError::kOk && (info.is_dir || info.size > kMaxElfFileSize)) {
    err = FsError::kInvalid;
  }
  if (err != FsError::kOk) {
    *error = FsErrorMessage(err);
    return ErrnoFromFs(err);
  }
  uint8_t* image = static_cast<uint8_t*>(KMalloc(info.size));
  if (image == nullptr) {
    *error = "out of memory";
    return -ENOMEM;
  }
  uint32_t size = 0;
  err = VfsReadFile(path, image, info.size, &size);
  int pid = ErrnoFromFs(err);
  if (err == FsError::kOk) {
    pid = ProcessSpawn(BaseName(path), image, size, argc, argv, detached,
                       parent, capture, error, grant, console, stdio);
  } else {
    *error = FsErrorMessage(err);
  }
  KFree(image);
  return pid;
}

void ProcessDetachCapture(const ProcessCapture* capture) {
  InterruptGuard guard;
  for (Process& p : g_processes) {
    if (p.in_use && p.capture == capture) {
      p.capture = nullptr;
    }
  }
}

bool ProcessWait(uint32_t pid, ProcessResult* result) {
  InterruptGuard guard;
  Process* p = nullptr;
  for (Process& candidate : g_processes) {
    if (candidate.in_use && !candidate.detached && candidate.pid == pid) {
      p = &candidate;
    }
  }
  if (p == nullptr) {
    return false;
  }
  while (!p->exited) {
    if (TaskKillRequested()) {
      return false;
    }
    p->waiters.Wait(true);
  }
  result->exit_code = p->exit_code;
  result->faulted = p->faulted;
  p->in_use = false;
  return true;
}

bool ProcessPoll(uint32_t pid, ProcessStatus* status) {
  InterruptGuard guard;
  for (const Process& p : g_processes) {
    if (p.in_use && !p.detached && p.pid == pid) {
      *status = {p.exited, p.exit_code, p.faulted, p.heartbeat_tick};
      return true;
    }
  }
  return false;
}

void ProcessHeartbeat() {
  InterruptGuard guard;
  ProcessCurrent()->heartbeat_tick = TimerGetTicks();
}

Process* ProcessCurrent() {
  return static_cast<Process*>(TaskCurrent()->owner);
}

void ProcessKillPoint() {
  if (TaskKillRequested()) {
    ProcessExit(kExitKilled);
  }
}

void ProcessExit(int exit_code) {
  if (ProcessCurrent()->raw_mode) {
    ReadLineSetRaw(false);
  }
  CloseFiles(ProcessCurrent());
  UdrvRelease(ProcessCurrent());
  {
    InterruptGuard guard;
    Task* self = TaskCurrent();
    Process* p = static_cast<Process*>(self->owner);
    // 自分のページテーブルを解放する前に、カーネルのCR3へ戻る
    TaskUseKernelSpace();
    AddressSpaceDestroy(p->as);
    p->as = nullptr;
    self->owner = nullptr;
    OrphanChildren(p);
    Finish(p, exit_code);
  }
  TaskExit();
}

void ProcessFault(uint64_t vector, uint64_t error_code, uint64_t rip) {
  Process* p = ProcessCurrent();
  p->faulted = true;
  if (p->capture == nullptr) {
    PrintFault(p, vector, error_code, rip);
  }
  ProcessExit(128 + static_cast<int>(vector));
}
