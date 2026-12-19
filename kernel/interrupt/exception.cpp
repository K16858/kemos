#include <cstdint>

#include "interrupt/asmfunc.h"
#include "proc/process.hpp"
#include "shell/machine.hpp"
#include "shell/printk.hpp"

extern "C" [[noreturn]] void ExceptionHandler_C(uint64_t vector, uint64_t error_code,
                                                uint64_t rip, uint64_t cs,
                                                uint64_t rflags) {
  if ((cs & 3) == 3) {
    ProcessFault(vector, error_code, rip);
  }
  MachineAbort();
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
