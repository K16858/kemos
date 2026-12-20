#include "proc/pipe.hpp"

#include "cpu/interrupt_guard.hpp"
#include "memory/heap.hpp"
#include "proc/syscall_numbers.h"
#include "task/task.hpp"

struct Pipe {
  bool used;
  bool reader_open;
  bool writer_open;
  char* data;
  size_t head;
  size_t count;
  WaitQueue changed;
};

namespace {

constexpr size_t kMaxPipes = 16;
constexpr size_t kPipeBytes = 4096;

Pipe g_pipes[kMaxPipes];

void CloseEnd(Pipe* pipe, bool reader) {
  char* data = nullptr;
  {
    InterruptGuard guard;
    (reader ? pipe->reader_open : pipe->writer_open) = false;
    pipe->changed.WakeAll();
    if (!pipe->reader_open && !pipe->writer_open) {
      data = pipe->data;
      pipe->used = false;
    }
  }
  KFree(data);
}

}  // namespace

Pipe* PipeCreate() {
  char* data = static_cast<char*>(KMalloc(kPipeBytes));
  if (data == nullptr) {
    return nullptr;
  }
  InterruptGuard guard;
  for (Pipe& pipe : g_pipes) {
    if (!pipe.used) {
      pipe.used = true;
      pipe.reader_open = true;
      pipe.writer_open = true;
      pipe.data = data;
      pipe.head = 0;
      pipe.count = 0;
      return &pipe;
    }
  }
  KFree(data);
  return nullptr;
}

void PipeCloseReader(Pipe* pipe) { CloseEnd(pipe, true); }

void PipeCloseWriter(Pipe* pipe) { CloseEnd(pipe, false); }

int64_t PipeRead(Pipe* pipe, void* buf, size_t len) {
  char* out = static_cast<char*>(buf);
  InterruptGuard guard;
  while (pipe->count == 0) {
    if (!pipe->writer_open) {
      return 0;
    }
    if (TaskKillRequested()) {
      return -EINTR;
    }
    pipe->changed.Wait(true);
  }
  size_t n = len < pipe->count ? len : pipe->count;
  for (size_t i = 0; i < n; ++i) {
    out[i] = pipe->data[(pipe->head + i) % kPipeBytes];
  }
  pipe->head = (pipe->head + n) % kPipeBytes;
  pipe->count -= n;
  pipe->changed.WakeAll();
  return static_cast<int64_t>(n);
}

int64_t PipeWrite(Pipe* pipe, const void* buf, size_t len) {
  const char* in = static_cast<const char*>(buf);
  size_t done = 0;
  InterruptGuard guard;
  while (done < len) {
    if (!pipe->reader_open) {
      return -EPIPE;
    }
    if (pipe->count == kPipeBytes) {
      if (TaskKillRequested()) {
        return -EINTR;
      }
      pipe->changed.Wait(true);
      continue;
    }
    size_t n = kPipeBytes - pipe->count;
    if (n > len - done) {
      n = len - done;
    }
    for (size_t i = 0; i < n; ++i) {
      pipe->data[(pipe->head + pipe->count + i) % kPipeBytes] = in[done + i];
    }
    pipe->count += n;
    done += n;
    pipe->changed.WakeAll();
  }
  return static_cast<int64_t>(done);
}
