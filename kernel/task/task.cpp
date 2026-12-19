#include "task/task.hpp"

#include <new>

#include "cpu/interrupt_guard.hpp"
#include "cpu/segment.hpp"
#include "interrupt/timer.hpp"
#include "memory/frame.hpp"
#include "memory/heap.hpp"
#include "memory/memory.hpp"
#include "memory/paging.hpp"
#include "proc/process.hpp"
#include "interrupt/asmfunc.h"

extern "C" void SwitchContext(Task* from, Task* to);

namespace {

constexpr unsigned long long kStackPages = 4;
constexpr uint64_t kInitialRflags = 0x2;
constexpr int kMaxStackSlots = 256;
constexpr uint64_t kSlotPages = kStackPages + 1;

Task g_idle;
Task* g_current = nullptr;
Task* g_all = nullptr;
TaskQueue g_run_queue;
Task* g_zombies = nullptr;
uint32_t g_next_id = 1;
int g_slice = 0;
uint64_t g_loaded_cr3 = 0;
bool g_stack_slot_used[kMaxStackSlots];

uint64_t SlotBase(int slot) {
  return kStackRegionBase + static_cast<uint64_t>(slot) * kSlotPages * kPageSize;
}

void UnmapStack(int slot, unsigned long long pages) {
  for (unsigned long long i = 0; i < pages; ++i) {
    const uint64_t virt = SlotBase(slot) + (1 + i) * kPageSize;
    uint64_t phys;
    Translate(virt, &phys);
    UnmapPage(virt);
    FreePage(phys);
  }
  g_stack_slot_used[slot] = false;
}

// ガードページを残して4ページをフレームからマップする。スロットが尽きるかメモリ不足なら-1
int AllocStack() {
  InterruptGuard guard;
  int slot = 0;
  while (slot < kMaxStackSlots && g_stack_slot_used[slot]) {
    ++slot;
  }
  if (slot == kMaxStackSlots) {
    return -1;
  }
  g_stack_slot_used[slot] = true;
  for (unsigned long long i = 0; i < kStackPages; ++i) {
    const uint64_t frame = AllocPage();
    if (frame == 0 ||
        !MapPage(SlotBase(slot) + (1 + i) * kPageSize, frame,
                 kPageWritable | kPageNoExecute)) {
      if (frame != 0) {
        FreePage(frame);
      }
      UnmapStack(slot, i);
      return -1;
    }
  }
  return slot;
}

void CopyName(char* dst, const char* src) {
  size_t i = 0;
  for (; i + 1 < kTaskNameMax && src[i] != '\0'; ++i) {
    dst[i] = src[i];
  }
  dst[i] = '\0';
}

void MakeReady(Task* task) {
  task->state = TaskState::kReady;
  g_run_queue.Push(task);
}

void Schedule() {
  Task* prev = g_current;
  if (prev->state == TaskState::kRunning) {
    prev->state = TaskState::kReady;
    if (prev != &g_idle) {
      g_run_queue.Push(prev);
    }
  }
  Task* next = g_run_queue.Pop();
  if (next == nullptr) {
    next = &g_idle;
  }
  next->state = TaskState::kRunning;
  g_slice = kTimeSliceTicks;
  if (next == prev) {
    return;
  }
  g_current = next;
  const uint64_t cr3 = next->cr3 != 0 ? next->cr3 : PagingCR3();
  if (cr3 != g_loaded_cr3) {
    LoadCR3(cr3);
    g_loaded_cr3 = cr3;
  }
  SetKernelStack(next->stack == nullptr
                     ? 0
                     : reinterpret_cast<uint64_t>(next->stack) +
                           kStackPages * kPageSize);
  FpuSave(FpuArea(prev));
  FpuRestore(FpuArea(next));
  SwitchContext(prev, next);
}

bool Interrupted(const Task* task) {
  return task->kill_pending && task->locks_held == 0;
}

void Trampoline() {
  __asm__ volatile("sti");
  Task* self = g_current;
  self->entry(self->arg);
  TaskExit();
}

void UnlinkAll(Task* task) {
  for (Task** link = &g_all; *link != nullptr; link = &(*link)->all_next) {
    if (*link == task) {
      *link = task->all_next;
      return;
    }
  }
}

void Retire(Task* task) {
  UnlinkAll(task);
  task->state = TaskState::kDead;
  task->next = g_zombies;
  g_zombies = task;
}

void ReapZombies() {
  for (;;) {
    InterruptGuard guard;
    Task* task = g_zombies;
    if (task == nullptr) {
      return;
    }
    g_zombies = task->next;
    UnmapStack(task->stack_slot, kStackPages);
    KFree(task);
  }
}

}  // namespace

void TaskQueue::Push(Task* task) {
  task->next = nullptr;
  if (tail_ == nullptr) {
    head_ = task;
  } else {
    tail_->next = task;
  }
  tail_ = task;
}

Task* TaskQueue::Pop() {
  Task* task = head_;
  if (task != nullptr) {
    head_ = task->next;
    if (head_ == nullptr) {
      tail_ = nullptr;
    }
    task->next = nullptr;
  }
  return task;
}

void TaskQueue::Remove(Task* task) {
  Task* prev = nullptr;
  for (Task* t = head_; t != nullptr; prev = t, t = t->next) {
    if (t != task) {
      continue;
    }
    if (prev == nullptr) {
      head_ = t->next;
    } else {
      prev->next = t->next;
    }
    if (tail_ == t) {
      tail_ = prev;
    }
    t->next = nullptr;
    return;
  }
}

void WaitQueue::Wait(bool interruptible) {
  InterruptGuard guard;
  Task* self = g_current;
  if (interruptible) {
    TaskKillPoint();
    if (Interrupted(self)) {
      return;
    }
  }
  self->waiting_on = this;
  self->wait_interruptible = interruptible;
  queue_.Push(self);
  Block();
  if (interruptible) {
    TaskKillPoint();
  }
}

bool WaitQueue::WakeOne() {
  InterruptGuard guard;
  Task* task = queue_.Pop();
  if (task == nullptr) {
    return false;
  }
  task->waiting_on = nullptr;
  Wake(task);
  return true;
}

void WaitQueue::WakeAll() {
  while (WakeOne()) {
  }
}

void Mutex::Lock() {
  InterruptGuard guard;
  while (locked_) {
    waiters_.Wait(false);
  }
  locked_ = true;
  ++g_current->locks_held;
}

void Mutex::Unlock() {
  InterruptGuard guard;
  locked_ = false;
  --g_current->locks_held;
  waiters_.WakeOne();
}

void InitializeScheduler() {
  FpuInit();
  CopyName(g_idle.name, "idle");
  g_idle.id = 0;
  g_idle.state = TaskState::kRunning;
  g_loaded_cr3 = PagingCR3();
  g_current = &g_idle;
  g_all = &g_idle;
  g_slice = kTimeSliceTicks;
}

Task* TaskCreate(const char* name, TaskEntry entry, void* arg) {
  return TaskCreateInSpace(name, entry, arg, 0, nullptr);
}

Task* TaskCreateInSpace(const char* name, TaskEntry entry, void* arg,
                        uint64_t cr3, void* owner) {
  ReapZombies();
  const int stack_slot = AllocStack();
  if (stack_slot < 0) {
    return nullptr;
  }
  void* mem = KMalloc(sizeof(Task));
  if (mem == nullptr) {
    InterruptGuard guard;
    UnmapStack(stack_slot, kStackPages);
    return nullptr;
  }
  Task* task = new (mem) Task{};
  task->stack = reinterpret_cast<uint8_t*>(SlotBase(stack_slot) + kPageSize);
  task->stack_slot = stack_slot;
  CopyName(task->name, name);
  task->entry = entry;
  task->arg = arg;
  task->cr3 = cr3;
  task->owner = owner;
  FpuInitArea(FpuArea(task));

  // 下位から rflags, r15, r14, r13, r12, rbx, rbp, 戻り先, ダミー戻り先
  uint64_t* sp = reinterpret_cast<uint64_t*>(task->stack + kStackPages * kPageSize);
  *--sp = 0;
  *--sp = reinterpret_cast<uint64_t>(Trampoline);
  for (int i = 0; i < 6; ++i) {
    *--sp = 0;
  }
  *--sp = kInitialRflags;
  task->rsp = reinterpret_cast<uint64_t>(sp);

  InterruptGuard guard;
  task->id = g_next_id++;
  Task** link = &g_all;
  while (*link != nullptr) {
    link = &(*link)->all_next;
  }
  *link = task;
  MakeReady(task);
  return task;
}

const Task* TaskFindByStackGuard(uint64_t addr) {
  for (const Task* t = g_all; t != nullptr; t = t->all_next) {
    if (t->stack != nullptr) {
      const uint64_t guard = reinterpret_cast<uint64_t>(t->stack) - kPageSize;
      if (addr >= guard && addr < guard + kPageSize) {
        return t;
      }
    }
  }
  return nullptr;
}

void TaskUseKernelSpace() {
  InterruptGuard guard;
  g_current->cr3 = 0;
  LoadCR3(PagingCR3());
  g_loaded_cr3 = PagingCR3();
}

Task* TaskCurrent() {
  return g_current;
}

void Yield() {
  InterruptGuard guard;
  Schedule();
  TaskKillPoint();
}

void TaskExit() {
  __asm__ volatile("cli");
  Retire(g_current);
  Schedule();
  __builtin_unreachable();
}

int TaskKill(uint32_t id) {
  InterruptGuard guard;
  Task* task = g_all;
  while (task != nullptr && task->id != id) {
    task = task->all_next;
  }
  if (task == nullptr) {
    return 1;
  }
  if (task == &g_idle || task == g_current) {
    return 2;
  }
  task->kill_pending = true;
  if (Interrupted(task)) {
    if (task->waiting_on != nullptr && task->wait_interruptible) {
      task->waiting_on->Remove(task);
      task->waiting_on = nullptr;
    }
    if (task->waiting_on == nullptr) {
      Wake(task);
    }
  }
  return 0;
}

bool TaskKillRequested() {
  return g_current->kill_pending;
}

void TaskKillPoint() {
  Task* self = g_current;
  if (Interrupted(self) && self->owner == nullptr) {
    TaskExit();
  }
}

void SleepTicks(uint64_t ticks) {
  if (ticks == 0) {
    Yield();
    return;
  }
  if (g_current == &g_idle) {
    // idle は止まれないので、起動時の初期化用にここで待つ
    const uint64_t end = TimerGetTicks() + ticks;
    while (TimerGetTicks() < end) {
      __asm__ volatile("sti; hlt");
    }
    return;
  }
  InterruptGuard guard;
  TaskKillPoint();
  if (Interrupted(g_current)) {
    return;
  }
  g_current->wake_tick = TimerGetTicks() + ticks;
  g_current->state = TaskState::kSleeping;
  Schedule();
  TaskKillPoint();
}

void Block() {
  g_current->state = TaskState::kBlocked;
  Schedule();
}

void Wake(Task* task) {
  InterruptGuard guard;
  if (task->state == TaskState::kBlocked ||
      task->state == TaskState::kSleeping) {
    MakeReady(task);
  }
}

void SchedulerTick(uint64_t now) {
  ++g_current->ticks_run;
  for (Task* t = g_all; t != nullptr; t = t->all_next) {
    if (t->state == TaskState::kSleeping && t->wake_tick <= now) {
      MakeReady(t);
    }
  }
  if (g_current == &g_idle) {
    if (!g_run_queue.Empty()) {
      Schedule();
    }
  } else if (--g_slice <= 0) {
    Schedule();
  }
}

void IdleLoop() {
  for (;;) {
    ReapZombies();
    __asm__ volatile("cli");
    if (g_run_queue.Empty()) {
      __asm__ volatile("sti; hlt");
    } else {
      __asm__ volatile("sti");
      Yield();
    }
  }
}

size_t TaskSnapshot(TaskInfo* out, size_t max) {
  InterruptGuard guard;
  size_t n = 0;
  for (Task* t = g_all; t != nullptr && n < max; t = t->all_next) {
    out[n].id = t->id;
    CopyName(out[n].name, t->name);
    out[n].state = t->state;
    out[n].ticks_run = t->ticks_run;
    out[n].progress = t->progress;
    out[n].user = t->owner != nullptr;
    ++n;
  }
  return n;
}

const char* TaskStateName(TaskState state) {
  switch (state) {
    case TaskState::kReady:
      return "ready";
    case TaskState::kRunning:
      return "running";
    case TaskState::kSleeping:
      return "sleeping";
    case TaskState::kBlocked:
      return "blocked";
    case TaskState::kDead:
      return "dead";
  }
  return "?";
}
