#include "proc/syscall.hpp"

#include <cstddef>
#include <cstdint>

#include "cpu/segment.hpp"
#include "interrupt/timer.hpp"
#include "memory/paging.hpp"
#include "proc/process.hpp"
#include "proc/syscall_numbers.h"
#include "shell/printk.hpp"
#include "shell/shell.hpp"

extern "C" void SyscallEntry();

namespace {

constexpr uint32_t kMsrEfer = 0xC0000080;
constexpr uint32_t kMsrStar = 0xC0000081;
constexpr uint32_t kMsrLstar = 0xC0000082;
constexpr uint32_t kMsrFmask = 0xC0000084;
constexpr uint64_t kEferSce = 1;
// 入口でIF(割り込み)・DF・TFを落とす
constexpr uint64_t kFmask = (1u << 9) | (1u << 10) | (1u << 8);

constexpr int64_t kError = -1;
constexpr size_t kWriteChunk = 128;
constexpr size_t kReadMax = 128;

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

int64_t SysWrite(Process* proc, uint64_t fd, uint64_t buf, uint64_t len) {
  if (fd != 1 && fd != 2) {
    return kError;
  }
  char chunk[kWriteChunk + 1];
  uint64_t done = 0;
  while (done < len) {
    size_t n = len - done < kWriteChunk ? len - done : kWriteChunk;
    if (!UserCopy(proc->as, buf + done, chunk, n, false)) {
      return kError;
    }
    for (size_t i = 0; i < n; ++i) {
      if (chunk[i] == '\0') {
        chunk[i] = '?';
      }
    }
    chunk[n] = '\0';
    if (proc->capture != nullptr) {
      Capture(proc->capture, chunk, n);
    } else {
      printk("%s", chunk);
    }
    done += n;
  }
  return static_cast<int64_t>(done);
}

// 1行読む。行末の '\n' を含めて返し、len に収まらない分は捨てる
int64_t SysRead(Process* proc, uint64_t fd, uint64_t buf, uint64_t len) {
  if (fd != 0) {
    return kError;
  }
  char line[kReadMax + 1];
  ShellReadLine(line, kReadMax);
  size_t n = 0;
  while (line[n] != '\0') {
    ++n;
  }
  line[n++] = '\n';
  if (n > len) {
    n = len;
  }
  if (!UserCopy(proc->as, buf, line, n, true)) {
    return kError;
  }
  return static_cast<int64_t>(n);
}

}  // namespace

extern "C" void SyscallDispatch(SyscallFrame* frame) {
  Process* proc = ProcessCurrent();
  int64_t result = kError;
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
  }
  frame->rax = static_cast<uint64_t>(result);
}

void SyscallInit() {
  WriteMsr(kMsrEfer, ReadMsr(kMsrEfer) | kEferSce);
  WriteMsr(kMsrStar, (static_cast<uint64_t>(kKernelSS) << 48) |
                         (static_cast<uint64_t>(kKernelCS) << 32));
  WriteMsr(kMsrLstar, reinterpret_cast<uint64_t>(SyscallEntry));
  WriteMsr(kMsrFmask, kFmask);
}
