#pragma once

#include <cstdint>

// Disables interrupts for its lifetime and restores the previous RFLAGS.IF
// state on destruction, so guards nest. On a single core this is the lock.
class InterruptGuard {
 public:
  InterruptGuard() {
    __asm__ volatile("pushfq; popq %0; cli" : "=r"(flags_)::"memory");
  }
  ~InterruptGuard() {
    __asm__ volatile("pushq %0; popfq" ::"r"(flags_) : "memory", "cc");
  }
  InterruptGuard(const InterruptGuard&) = delete;
  InterruptGuard& operator=(const InterruptGuard&) = delete;

 private:
  uint64_t flags_;
};
