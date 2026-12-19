#include "proc/process.hpp"

#include "cpu/interrupt_guard.hpp"
#include "cpu/segment.hpp"
#include "fs/vfs.hpp"
#include "interrupt/asmfunc.h"
#include "memory/frame.hpp"
#include "memory/heap.hpp"
#include "memory/memory.hpp"
#include "proc/elf.hpp"
#include "shell/printk.hpp"

extern "C" void* memset(void*, int, size_t);
extern "C" void* memcpy(void*, const void*, size_t);
extern "C" [[noreturn]] void EnterUserMode(uint64_t rip, uint64_t rsp);

namespace {

constexpr size_t kMaxArgBytes = 1024;
constexpr size_t kStackImageMax = kMaxArgBytes + (kMaxArgs + 3) * 8 + 16;

constexpr uint32_t kMaxElfFileSize = 1024 * 1024;

Process g_processes[kMaxProcesses];
// TaskKillは割り込み禁止で呼ばれVfsCloseできないので、閉じるfdをここへ溜める
int g_orphan_files[kMaxProcesses * kMaxFds];
int g_orphan_count = 0;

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
      p.exit_code = 0;
      p.faulted = false;
      p.capture = nullptr;
      for (int& fd : p.files) {
        fd = -1;
      }
      p.as = nullptr;
      return &p;
    }
  }
  return nullptr;
}

void CloseFiles(Process* p) {
  for (int& fd : p->files) {
    if (fd >= 0) {
      VfsClose(fd);
      fd = -1;
    }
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
                 const char* const* argv, bool detached, ProcessCapture* capture,
                 const char** error) {
  ProcessReapFiles();
  Process* p = AllocSlot();
  if (p == nullptr) {
    *error = "too many processes";
    return -1;
  }
  p->as = AddressSpaceCreate();
  if (p->as == nullptr) {
    p->in_use = false;
    *error = "out of memory";
    return -1;
  }
  *error = ElfLoad(p->as, elf, len, &p->entry);
  if (*error == nullptr) {
    *error = BuildStack(p->as, argc, argv, &p->user_rsp);
  }
  if (*error != nullptr) {
    AddressSpaceDestroy(p->as);
    p->in_use = false;
    return -1;
  }
  p->detached = detached;
  p->capture = capture;

  InterruptGuard guard;
  Task* task = TaskCreateInSpace(name, ProcessMain, p, p->as->pml4_phys, p);
  if (task == nullptr) {
    AddressSpaceDestroy(p->as);
    p->in_use = false;
    *error = "out of memory";
    return -1;
  }
  p->pid = task->id;
  return static_cast<int>(p->pid);
}

int ProcessSpawnFile(const char* path, int argc, const char* const* argv,
                     bool detached, ProcessCapture* capture,
                     const char** error) {
  VfsStatInfo info;
  FsError err = VfsStat(path, &info);
  if (err == FsError::kOk && (info.is_dir || info.size > kMaxElfFileSize)) {
    err = FsError::kInvalid;
  }
  if (err != FsError::kOk) {
    *error = FsErrorMessage(err);
    return -1;
  }
  uint8_t* image = static_cast<uint8_t*>(KMalloc(info.size));
  if (image == nullptr) {
    *error = "out of memory";
    return -1;
  }
  uint32_t size = 0;
  err = VfsReadFile(path, image, info.size, &size);
  int pid = -1;
  if (err == FsError::kOk) {
    pid = ProcessSpawn(BaseName(path), image, size, argc, argv, detached,
                       capture, error);
  } else {
    *error = FsErrorMessage(err);
  }
  KFree(image);
  return pid;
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
    p->waiters.Wait();
  }
  result->exit_code = p->exit_code;
  result->faulted = p->faulted;
  p->in_use = false;
  return true;
}

Process* ProcessCurrent() {
  return static_cast<Process*>(TaskCurrent()->owner);
}

void ProcessReapFiles() {
  for (;;) {
    int fd;
    {
      InterruptGuard guard;
      if (g_orphan_count == 0) {
        return;
      }
      fd = g_orphan_files[--g_orphan_count];
    }
    VfsClose(fd);
  }
}

void ProcessExit(int exit_code) {
  CloseFiles(ProcessCurrent());
  {
    InterruptGuard guard;
    Task* self = TaskCurrent();
    Process* p = static_cast<Process*>(self->owner);
    // 自分のページテーブルを解放する前に、カーネルのCR3へ戻る
    TaskUseKernelSpace();
    AddressSpaceDestroy(p->as);
    p->as = nullptr;
    self->owner = nullptr;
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

void ProcessOnKill(Task* task) {
  Process* p = static_cast<Process*>(task->owner);
  for (int& fd : p->files) {
    if (fd >= 0) {
      g_orphan_files[g_orphan_count++] = fd;
      fd = -1;
    }
  }
  AddressSpaceDestroy(p->as);
  p->as = nullptr;
  task->owner = nullptr;
  Finish(p, kExitKilled);
}
