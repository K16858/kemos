#include "cpu/segment.hpp"

#include "interrupt/asmfunc.h"

namespace {

constexpr uint64_t kDescPresent = 1ull << 47;
constexpr uint64_t kDescSystem = 1ull << 44;
constexpr uint64_t kDescExecutable = 1ull << 43;
constexpr uint64_t kDescReadWrite = 1ull << 41;
constexpr uint64_t kDescLongMode = 1ull << 53;

constexpr uint64_t kDescTSS64Available = 0x9ull << 40;

struct TSS {
  uint32_t reserved0;
  uint64_t rsp[3];
  uint64_t reserved1;
  uint64_t ist[7];
  uint64_t reserved2;
  uint16_t reserved3;
  uint16_t iopb_offset;
} __attribute__((packed));

alignas(16) uint64_t gdt[5];
alignas(16) TSS tss;
alignas(16) uint8_t ist1_stack[8192];

}  // namespace

void SetupSegments() {
  gdt[0] = 0;
  gdt[1] = kDescPresent | kDescSystem | kDescExecutable | kDescReadWrite |
           kDescLongMode;
  gdt[2] = kDescPresent | kDescSystem | kDescReadWrite;

  tss.ist[0] = reinterpret_cast<uint64_t>(ist1_stack + sizeof(ist1_stack));
  tss.iopb_offset = sizeof(tss);
  const uint64_t base = reinterpret_cast<uint64_t>(&tss);
  const uint64_t limit = sizeof(tss) - 1;
  gdt[3] = (limit & 0xffff) | ((base & 0xffffff) << 16) |
           kDescTSS64Available | kDescPresent | (((limit >> 16) & 0xf) << 48) |
           (((base >> 24) & 0xff) << 56);
  gdt[4] = base >> 32;
  LoadGDT(sizeof(gdt) - 1, gdt);
  SetDSAll(0);
  SetCSSS(kKernelCS, kKernelSS);
  LoadTR(kKernelTSS);
}
