#include "interrupt/interrupt.hpp"

#include "cpu/segment.hpp"
#include "crypto/random.hpp"
#include "interrupt/apic.hpp"
#include "interrupt/asmfunc.h"

namespace {

union InterruptDescriptorAttribute {
  uint16_t data;
  struct {
    uint16_t interrupt_stack_table : 3;
    uint16_t : 5;
    uint16_t type : 4;
    uint16_t : 1;
    uint16_t descriptor_privilege_level : 2;
    uint16_t present : 1;
  } __attribute__((packed)) bits;
} __attribute__((packed));

struct InterruptDescriptor {
  uint16_t offset_low;
  uint16_t segment_selector;
  InterruptDescriptorAttribute attr;
  uint16_t offset_middle;
  uint32_t offset_high;
  uint32_t reserved;
} __attribute__((packed));

alignas(16) InterruptDescriptor idt[256];

DynamicVector g_dynamic[kDynamicVectorLast - kDynamicVectorFirst + 1];

Console* g_console = nullptr;

void SetIDTEntry(InterruptDescriptor& desc, InterruptDescriptorAttribute attr,
                 uint64_t offset, uint16_t segment_selector) {
  desc.attr = attr;
  desc.offset_low = static_cast<uint16_t>(offset & 0xffffu);
  desc.offset_middle = static_cast<uint16_t>((offset >> 16) & 0xffffu);
  desc.offset_high = static_cast<uint32_t>(offset >> 32);
  desc.segment_selector = segment_selector;
  desc.reserved = 0;
}

InterruptDescriptorAttribute MakeAttr(uint16_t type, uint16_t dpl,
                                      uint16_t ist = 0) {
  InterruptDescriptorAttribute attr{};
  attr.bits.interrupt_stack_table = ist;
  attr.bits.type = type;
  attr.bits.descriptor_privilege_level = dpl;
  attr.bits.present = 1;
  return attr;
}

}  // namespace

extern "C" void IntHandlerInt40_C() {
  if (g_console != nullptr) {
    g_console->PutString("int 0x40\n");
  }
}

extern "C" void DynamicInterruptDispatch(uint64_t vector) {
  DynamicVector& v = g_dynamic[vector - kDynamicVectorFirst];
  ++v.count;
  RandomAddInterruptTiming();
  if (v.handler != nullptr) {
    v.handler(v.ctx);
  }
  LocalApicEoi();
}

int AllocateInterruptVector(InterruptHandler handler, void* ctx) {
  for (int vector = kDynamicVectorFirst; vector <= kDynamicVectorLast;
       ++vector) {
    DynamicVector& v = g_dynamic[vector - kDynamicVectorFirst];
    if (v.handler == nullptr) {
      v.ctx = ctx;
      v.count = 0;
      v.handler = handler;
      return vector;
    }
  }
  return -1;
}

void FreeInterruptVector(int vector) {
  g_dynamic[vector - kDynamicVectorFirst].handler = nullptr;
}

const DynamicVector& DynamicVectorAt(int vector) {
  return g_dynamic[vector - kDynamicVectorFirst];
}

void SetupInterrupt(Console* console) {
  g_console = console;

  for (int i = 0; i < 256; ++i) {
    idt[i].offset_low = 0;
    idt[i].segment_selector = 0;
    idt[i].attr.data = 0;
    idt[i].offset_middle = 0;
    idt[i].offset_high = 0;
    idt[i].reserved = 0;
  }

  for (int i = 0; i < 32; ++i) {
    SetIDTEntry(idt[i], MakeAttr(14, 0, i == 8 ? 1 : 0), ExceptionStubs[i],
                kKernelCS);
  }
  for (int i = kDynamicVectorFirst; i <= kDynamicVectorLast; ++i) {
    SetIDTEntry(idt[i], MakeAttr(14, 0), DynamicStubs[i - kDynamicVectorFirst],
                kKernelCS);
  }
  SetIDTEntry(idt[kInterruptVectorNumber], MakeAttr(14, 0),
              reinterpret_cast<uint64_t>(IntHandlerInt40), kKernelCS);
  SetIDTEntry(idt[kInterruptVectorTimer], MakeAttr(14, 0),
              reinterpret_cast<uint64_t>(IntHandlerTimer), kKernelCS);
  SetIDTEntry(idt[kInterruptVectorKeyboard], MakeAttr(14, 0),
              reinterpret_cast<uint64_t>(IntHandlerKeyboard), kKernelCS);
  const int pic_spurious[] = {kInterruptVectorPicSpurious1,
                              kInterruptVectorPicSpurious2};
  for (int vector : pic_spurious) {
    SetIDTEntry(idt[vector], MakeAttr(14, 0),
                reinterpret_cast<uint64_t>(IntHandlerSpurious), kKernelCS);
  }
  SetIDTEntry(idt[kInterruptVectorSpurious], MakeAttr(14, 0),
              reinterpret_cast<uint64_t>(IntHandlerSpurious), kKernelCS);
  LoadIDT(sizeof(idt) - 1, reinterpret_cast<void*>(idt));
}
