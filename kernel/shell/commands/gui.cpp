#include "input/mouse.hpp"
#include "shell/command.hpp"

namespace {

Status CmdMouse(const char* args, Output& out) {
  if (args[0] != '\0') {
    return UsageError();
  }
  const MouseStats s = MouseGetStats();
  out.Text("pos %d,%d buttons %c%c%c ps2 %s packets %lu usb reports %lu dropped %lu\n",
           s.x, s.y, (s.buttons & kMouseButtonLeft) ? 'L' : '-',
           (s.buttons & kMouseButtonMiddle) ? 'M' : '-',
           (s.buttons & kMouseButtonRight) ? 'R' : '-', s.ps2 ? "yes" : "no",
           s.ps2_packets, s.usb_reports, s.dropped);
  out.Uint("x", s.x);
  out.Uint("y", s.y);
  out.Uint("buttons", s.buttons);
  out.Bool("ps2", s.ps2);
  out.Uint("ps2_packets", s.ps2_packets);
  out.Uint("usb_reports", s.usb_reports);
  out.Uint("dropped", s.dropped);
  return Ok();
}

const Command kCommands[] = {
    {"mouse", "show mouse position, buttons and packet counts", "mouse",
     CmdMouse},
};

}  // namespace

const CommandTable kGuiCommands = {kCommands,
                                   sizeof(kCommands) / sizeof(kCommands[0])};
