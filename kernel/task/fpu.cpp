#include <cstddef>

#include "task/fpu.hpp"

extern "C" void* memcpy(void*, const void*, size_t);

namespace {

constexpr uint64_t kCr0Mp = 1ull << 1;
constexpr uint64_t kCr0Em = 1ull << 2;
constexpr uint64_t kCr4OsFxsr = 1ull << 9;
constexpr uint64_t kCr4OsXmmExcpt = 1ull << 10;
constexpr uint32_t kDefaultMxcsr = 0x1f80;

alignas(16) uint8_t g_initial[kFpuAreaSize];

}  // namespace

void FpuInit() {
  uint64_t cr0, cr4;
  __asm__ volatile("mov %%cr0, %0" : "=r"(cr0));
  __asm__ volatile("mov %%cr4, %0" : "=r"(cr4));
  cr0 = (cr0 & ~kCr0Em) | kCr0Mp;
  cr4 |= kCr4OsFxsr | kCr4OsXmmExcpt;
  __asm__ volatile("mov %0, %%cr0" : : "r"(cr0));
  __asm__ volatile("mov %0, %%cr4" : : "r"(cr4));
  const uint32_t mxcsr = kDefaultMxcsr;
  __asm__ volatile("fninit; ldmxcsr %0" : : "m"(mxcsr));
  FpuSave(g_initial);
}

void FpuInitArea(uint8_t* area) {
  memcpy(area, g_initial, kFpuAreaSize);
}

void FpuSave(uint8_t* area) {
  __asm__ volatile("fxsave (%0)" : : "r"(area) : "memory");
}

void FpuRestore(const uint8_t* area) {
  __asm__ volatile("fxrstor (%0)" : : "r"(area) : "memory");
}
