#pragma once

#include <cstddef>
#include <cstdint>

#include "task/fpu.hpp"

enum class TaskState { kReady, kRunning, kSleeping, kBlocked, kDead };

class WaitQueue;

using TaskEntry = void (*)(void* arg);

constexpr size_t kTaskNameMax = 16;
constexpr int kTimeSliceTicks = 2;

struct Task {
  uint64_t rsp;  // SwitchContext が先頭を直接参照する
  uint8_t* stack;
  int stack_slot;
  uint32_t id;
  char name[kTaskNameMax];
  TaskState state;
  uint64_t wake_tick;
  uint64_t ticks_run;
  volatile uint64_t progress;
  TaskEntry entry;
  void* arg;
  Task* next;  // 実行キュー / 待ちキュー / ゾンビ一覧のいずれか1つ
  Task* all_next;
  WaitQueue* waiting_on;
  bool wait_interruptible;
  bool kill_pending;
  uint32_t locks_held;
  uint64_t cr3;  // 0ならカーネルのアドレス空間
  void* owner;   // ユーザプロセスのタスクならそのProcess
  uint8_t fpu_raw[kFpuAreaSize + 16];  // fxsave用。16バイト境界はFpuArea()で揃える
};

// addrがいずれかのタスクのスタックガードページ内なら、そのタスクを返す
const Task* TaskFindByStackGuard(uint64_t addr);

inline uint8_t* FpuArea(Task* task) {
  return reinterpret_cast<uint8_t*>(
      (reinterpret_cast<uintptr_t>(task->fpu_raw) + 15) & ~uintptr_t{15});
}

// 割り込み禁止下でのみ操作する単方向FIFO
class TaskQueue {
 public:
  bool Empty() const { return head_ == nullptr; }
  void Push(Task* task);
  Task* Pop();
  void Remove(Task* task);

 private:
  Task* head_ = nullptr;
  Task* tail_ = nullptr;
};

class WaitQueue {
 public:
  // 呼び出し側が条件確認から続けて割り込み禁止のまま呼べば取りこぼさない。
  // interruptibleなら、Mutexを持たない間はkillで早期に戻る(カーネルタスクはその場で終了)
  void Wait(bool interruptible);
  bool WakeOne();
  void WakeAll();
  void Remove(Task* task) { queue_.Remove(task); }

 private:
  TaskQueue queue_;
};

// タスクを眠らせる排他。IRQハンドラからは使えない
class Mutex {
 public:
  void Lock();
  void Unlock();

 private:
  bool locked_ = false;
  WaitQueue waiters_;
};

class MutexLock {
 public:
  explicit MutexLock(Mutex& mutex) : mutex_(mutex) { mutex_.Lock(); }
  ~MutexLock() { mutex_.Unlock(); }
  MutexLock(const MutexLock&) = delete;
  MutexLock& operator=(const MutexLock&) = delete;

 private:
  Mutex& mutex_;
};

struct TaskInfo {
  uint32_t id;
  char name[kTaskNameMax];
  TaskState state;
  uint64_t ticks_run;
  uint64_t progress;
  bool user;
};

void InitializeScheduler();
Task* TaskCreate(const char* name, TaskEntry entry, void* arg);
// cr3 が非0なら、そのタスクの実行中はそのアドレス空間へ切り替える
Task* TaskCreateInSpace(const char* name, TaskEntry entry, void* arg,
                        uint64_t cr3, void* owner);
// 実行中タスクをカーネルのアドレス空間へ戻す。現在のアドレス空間を破棄する前に呼ぶ
void TaskUseKernelSpace();
Task* TaskCurrent();
void Yield();
[[noreturn]] void TaskExit();
// 0: ok, 1: 該当なし, 2: idle/実行中タスクは対象外
// 終了は遅延する: 印を付けて起こすだけで、タスクは安全な点で自分から終わる
// (ユーザタスクはユーザモードへ戻る時、カーネルタスクはTaskKillPointなどの境界)
int TaskKill(uint32_t id);
bool TaskKillRequested();
// カーネルタスクの安全な終了点。Mutexを持たずkill要求があればタスクを終える
void TaskKillPoint();
void SleepTicks(uint64_t ticks);
// 現在のタスクを Blocked にして切り替える。割り込み禁止で呼ぶこと
void Block();
// IRQハンドラからも呼べる。Sleeping/Blocked のタスクを実行可能にする
void Wake(Task* task);
// タイマ割り込みから呼ぶ。EOI後であること
void SchedulerTick(uint64_t now);
[[noreturn]] void IdleLoop();
size_t TaskSnapshot(TaskInfo* out, size_t max);
const char* TaskStateName(TaskState state);
