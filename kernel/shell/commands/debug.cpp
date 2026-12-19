#include "interrupt/interrupt.hpp"
#include "interrupt/timer.hpp"
#include "memory/paging.hpp"
#include "pci/pci.hpp"
#include "shell/command.hpp"
#include "shell/printk.hpp"
#include "task/task.hpp"

namespace {

uint64_t Recurse(uint64_t depth) {
  volatile char pad[256];
  pad[0] = static_cast<char>(depth);
  if (depth == ~0ull) {
    return 0;
  }
  return Recurse(depth + 1) + pad[0];
}

void StackOverflowTask(void* /*arg*/) { Recurse(0); }

Status CmdFault(const char* args, Output& /*out*/) {
  if (StrEq(args, "pf")) {
    printk("%u\n", *reinterpret_cast<volatile unsigned*>(0));
  } else if (StrEq(args, "ud")) {
    __asm__ volatile("ud2");
  } else if (StrEq(args, "gp")) {
    printk("%u\n", *reinterpret_cast<volatile unsigned*>(0x0000800000000000ull));
  } else if (StrEq(args, "df")) {
    __asm__ volatile("mov %0, %%rsp; int3" : : "r"(0xffff800000000000ull));
  } else if (StrEq(args, "stack")) {
    if (TaskCreate("stackfault", StackOverflowTask, nullptr) == nullptr) {
      return Failure("out of memory", ErrorKind::kNoMemory);
    }
  } else {
    return UsageError();
  }
  return Ok();
}

constexpr uint16_t kVendorIntel = 0x8086;
constexpr uint32_t kRegIcr = 0xc0;
constexpr uint32_t kRegIcs = 0xc8;
constexpr uint32_t kRegIms = 0xd0;
constexpr uint32_t kRegImc = 0xd8;
constexpr uint32_t kRegIvar = 0xe4;
constexpr uint32_t kIcrLinkStatusChange = 1u << 2;
constexpr uint32_t kRegGpie = 0x1514;
constexpr uint32_t kGpieMultipleMsix = 1u << 4;
constexpr uint32_t kIcrOther = 1u << 24;
constexpr uint32_t kIvarOtherValid = 1u << 19;
constexpr uint32_t kIvarOtherShift = 16;
constexpr int kIrqWaitSteps = 10;
constexpr uint32_t kIrqWaitStepMs = 10;

volatile uint32_t g_irq_count = 0;
int g_irq_vector = -1;

void CountingHandler(void* /*ctx*/) { g_irq_count = g_irq_count + 1; }

// Raises the e1000/e1000e link status change cause on demand and checks that
// it arrives as a message-signalled interrupt.
Status CmdIrqTest(const char* args, Output& out) {
  const bool msix = StrEq(args, "msix");
  if (!msix && !StrEq(args, "msi") && args[0] != '\0') {
    return UsageError();
  }

  const PciDevice* nic = nullptr;
  for (int i = 0; i < PciDeviceCount() && nic == nullptr; ++i) {
    const PciDevice& d = PciDeviceAt(i);
    if (d.class_code == 0x02 && d.subclass == 0x00 &&
        d.vendor_id == kVendorIntel) {
      nic = &d;
    }
  }
  if (nic == nullptr) {
    return Failure("no Intel NIC found");
  }
  const PciBar& bar = nic->bars[0];
  if (bar.type != PciBarType::kMemory) {
    return Failure("NIC BAR0 is not memory");
  }
  volatile uint32_t* regs =
      static_cast<volatile uint32_t*>(MapMmio(bar.base, bar.size));
  if (regs == nullptr) {
    return Failure("cannot map NIC registers");
  }

  if (g_irq_vector < 0) {
    g_irq_vector = AllocateInterruptVector(CountingHandler, nullptr);
    if (g_irq_vector < 0) {
      return Failure("no free interrupt vector");
    }
  }
  PciEnableMemoryAndBusMaster(*nic);
  regs[kRegImc / 4] = 0xffffffffu;
  if (msix) {
    regs[kRegGpie / 4] = kGpieMultipleMsix;
    regs[kRegIvar / 4] = kIvarOtherValid | (0u << kIvarOtherShift);
    if (!PciEnableMsix(*nic, 0, static_cast<uint8_t>(g_irq_vector))) {
      return Failure("MSI-X setup failed (no capability?)");
    }
  } else if (!PciEnableMsi(*nic, static_cast<uint8_t>(g_irq_vector))) {
    return Failure("device has no MSI capability");
  }
  (void)regs[kRegIcr / 4];
  SleepMs(kIrqWaitStepMs);

  const uint32_t before = g_irq_count;
  regs[kRegIms / 4] = kIcrLinkStatusChange | (msix ? kIcrOther : 0);
  regs[kRegIcs / 4] = kIcrLinkStatusChange;
  for (int i = 0; i < kIrqWaitSteps && g_irq_count == before; ++i) {
    SleepMs(kIrqWaitStepMs);
  }
  const uint32_t after = g_irq_count;
  regs[kRegImc / 4] = 0xffffffffu;
  const uint32_t icr = regs[kRegIcr / 4];

  const bool fired = after != before;
  out.Text("irqtest %s: vector 0x%x count %u -> %u icr=0x%x %s\n",
           msix ? "msix" : "msi", g_irq_vector, before, after, icr,
           fired ? "OK" : "FAILED");
  out.Str("mode", msix ? "msix" : "msi");
  out.Uint("vector", g_irq_vector);
  out.Uint("before", before);
  out.Uint("after", after);
  out.Hex("icr", icr);
  out.Bool("fired", fired);
  return Ok();
}

const Command kCommands[] = {
    {"irqtest", "test MSI/MSI-X delivery with an Intel NIC",
     "irqtest [msi|msix]", CmdIrqTest},
    {"fault", "trigger a CPU exception (halts)", "fault pf|ud|gp|df|stack",
     CmdFault},
};

}  // namespace

const CommandTable kDebugCommands = {kCommands,
                                     sizeof(kCommands) / sizeof(kCommands[0])};
