#include "gui/gui.hpp"
#include "shell/command.hpp"

namespace {

Status CmdGui(const char* args, Output& out) {
  const bool off = StrEq(args, "off");
  if (args[0] != '\0' && !off) {
    return UsageError();
  }
  if (off) {
    if (!GuiRunning()) {
      return Failure("gui is not running");
    }
    GuiStop();
  } else {
    if (GuiRunning()) {
      return Failure("gui is already running");
    }
    if (!GuiStart()) {
      return Failure("gui start failed");
    }
  }
  out.Bool("running", GuiRunning());
  out.Uint("windows", GuiWindowCount());
  return Ok();
}

const Command kCommands[] = {
    {"gui", "start the GUI (gui off returns to the text console)", "gui [off]",
     CmdGui},
};

}  // namespace

const CommandTable kEditionCommands = {kCommands,
                                     sizeof(kCommands) / sizeof(kCommands[0])};

extern const char* const kEditionName = "desktop";
