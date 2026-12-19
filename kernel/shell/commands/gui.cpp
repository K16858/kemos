#include "graphics/screen.hpp"
#include "gui/gui.hpp"
#include "input/mouse.hpp"
#include "interrupt/timer.hpp"
#include "shell/command.hpp"
#include "shell/printk.hpp"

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

Status CmdFbBench(const char* args, Output& out) {
  if (args[0] != '\0') {
    return UsageError();
  }
  const FrameBufferConfig& fb = ScreenConfig();
  const uint32_t pixels = fb.pixels_per_scan_line * fb.vertical_resolution;
  const uint64_t duration = TimerFrequency();
  const uint64_t start = TimerGetTicks();
  uint64_t passes = 0;
  while (TimerGetTicks() - start < duration) {
    ScreenFill(passes++ & 1 ? 0x00ff0000 : 0x0000ff00);
  }
  const uint64_t elapsed_us = (TimerGetTicks() - start) * 1000000 / TimerFrequency();
  const uint64_t us_per_fill = elapsed_us / passes;
  const uint64_t mib_per_s = passes * pixels * 4 * 1000000 / elapsed_us / (1024 * 1024);
  uint32_t pat_lo, pat_hi;
  __asm__ volatile("rdmsr" : "=a"(pat_lo), "=d"(pat_hi) : "c"(0x277u));
  const uint64_t pat = pat_lo | (static_cast<uint64_t>(pat_hi) << 32);
  out.Text("%lu fills of %u pixels in %lu us: %lu us/fill, %lu MiB/s, PAT %lx\n",
           passes, pixels, elapsed_us, us_per_fill, mib_per_s, pat);
  out.Hex("pat", pat);
  out.Uint("fills", passes);
  out.Uint("pixels", pixels);
  out.Uint("elapsed_us", elapsed_us);
  out.Uint("us_per_fill", us_per_fill);
  out.Uint("mib_per_s", mib_per_s);
  GetLogConsole()->Repaint();
  return Ok();
}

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
    out.Text("gui stopped\n");
  } else {
    if (GuiRunning()) {
      return Failure("gui is already running");
    }
    if (!GuiStart()) {
      return Failure("gui start failed");
    }
    out.Text("gui started\n");
  }
  out.Bool("running", GuiRunning());
  out.Uint("windows", GuiWindowCount());
  return Ok();
}

const Command kCommands[] = {
    {"mouse", "show mouse position, buttons and packet counts", "mouse",
     CmdMouse},
    {"gui", "start the GUI (gui off returns to the text console)", "gui [off]",
     CmdGui},
    {"fbbench", "time full-screen frame buffer fills (redraws the console)",
     "fbbench", CmdFbBench},
};

}  // namespace

const CommandTable kGuiCommands = {kCommands,
                                   sizeof(kCommands) / sizeof(kCommands[0])};
