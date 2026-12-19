#include "cpu/segment.hpp"

#include "interrupt/asmfunc.h"

namespace {

constexpr uint64_t kDescPresent = 1ull << 47;
constexpr uint64_t kDescSystem = 1ull << 44;
constexpr uint64_t kDescExecutable = 1ull << 43;
constexpr uint64_t kDescReadWrite = 1ull << 41;
constexpr uint64_t kDescLongMode = 1ull << 53;

alignas(16) uint64_t gdt[3];

}  // namespace

void SetupSegments() {
  gdt[0] = 0;
  gdt[1] = kDescPresent | kDescSystem | kDescExecutable | kDescReadWrite |
           kDescLongMode;
  gdt[2] = kDescPresent | kDescSystem | kDescReadWrite;
  LoadGDT(sizeof(gdt) - 1, gdt);
  SetDSAll(0);
  SetCSSS(kKernelCS, kKernelSS);
}
