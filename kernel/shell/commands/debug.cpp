#include "shell/command.hpp"
#include "shell/printk.hpp"

namespace {

Status CmdFault(const char* args, Output& /*out*/) {
  if (StrEq(args, "pf")) {
    printk("%u\n", *reinterpret_cast<volatile unsigned*>(0xffff800000000000ull));
  } else if (StrEq(args, "ud")) {
    __asm__ volatile("ud2");
  } else if (StrEq(args, "gp")) {
    printk("%u\n", *reinterpret_cast<volatile unsigned*>(0x0000800000000000ull));
  } else if (StrEq(args, "df")) {
    __asm__ volatile("mov %0, %%rsp; int3" : : "r"(0xffff800000000000ull));
  } else {
    return UsageError();
  }
  return Ok();
}

const Command kCommands[] = {
    {"fault", "trigger a CPU exception (halts)", "fault pf|ud|gp|df",
     CmdFault},
};

}  // namespace

const CommandTable kDebugCommands = {kCommands,
                                     sizeof(kCommands) / sizeof(kCommands[0])};
