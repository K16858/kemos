#include "acpi/power.hpp"
#include "shell/command.hpp"

namespace {

Status CmdReboot(const char* args, Output& /*out*/) {
  if (args[0] != '\0') {
    return UsageError();
  }
  return Failure(AcpiReboot());
}

Status CmdShutdown(const char* args, Output& /*out*/) {
  if (args[0] != '\0') {
    return UsageError();
  }
  return Failure(AcpiShutdown());
}

const Command kCommands[] = {
    {"reboot", "restart the machine", "reboot", CmdReboot},
    {"shutdown", "power off the machine (ACPI S5)", "shutdown", CmdShutdown},
};

}  // namespace

const CommandTable kPowerCommands = {kCommands,
                                     sizeof(kCommands) / sizeof(kCommands[0])};
