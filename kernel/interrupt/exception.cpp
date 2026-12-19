#include <cstdint>

#include "interrupt/asmfunc.h"
#include "proc/process.hpp"
#include "shell/machine.hpp"
#include "shell/printk.hpp"
#include "task/task.hpp"

extern "C" [[noreturn]] void ExceptionHandler_C(uint64_t vector, uint64_t error_code,
                                                uint64_t rip, uint64_t cs,
                                                uint64_t rflags, uint64_t rsp) {
  if ((cs & 3) == 3) {
    ProcessFault(vector, error_code, rip);
  }
  MachineAbort();
  // スタックがガードページを越えると#PFのフレームを積めず#DF(IST1)になる
  const Task* overflowed = nullptr;
  if (vector == 8) {
    overflowed = TaskFindByStackGuard(rsp);
  }
  if (overflowed == nullptr && (vector == 8 || vector == 14)) {
    overflowed = TaskFindByStackGuard(GetCR2());
  }
  if (overflowed != nullptr) {
    printk("kernel stack overflow in task %s\n", overflowed->name);
  }
  printk("EXCEPTION %lu\n", vector);
  printk("error code: 0x%lx\n", error_code);
  printk("RIP: 0x%lx\n", rip);
  printk("CS: 0x%lx\n", cs);
  printk("RFLAGS: 0x%lx\n", rflags);
  if (vector == 14) {
    printk("CR2: 0x%lx\n", GetCR2());
  }
  for (;;) {
    __asm__ volatile("cli; hlt");
  }
}
