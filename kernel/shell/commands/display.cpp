#include "cpu/interrupt_guard.hpp"
#include "graphics/screen.hpp"
#include "input/mouse.hpp"
#include "input/readline.hpp"
#include "interrupt/timer.hpp"
#include "memory/heap.hpp"
#include "shell/command.hpp"
#include "shell/printk.hpp"

namespace {

Status CmdMouse(const char* args, Output& out) {
  if (args[0] != '\0') {
    return UsageError();
  }
  const MouseStats s = MouseGetStats();
  out.Uint("x", s.x);
  out.Uint("y", s.y);
  out.Uint("buttons", s.buttons);
  out.Bool("ps2", s.ps2);
  out.Uint("ps2_packets", s.ps2_packets);
  out.Uint("usb_reports", s.usb_reports);
  out.Uint("i2c_reports", s.i2c_reports);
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
  out.Hex("pat", pat);
  out.Uint("fills", passes);
  out.Uint("pixels", pixels);
  out.Uint("elapsed_us", elapsed_us);
  out.Uint("us_per_fill", us_per_fill);
  out.Uint("mib_per_s", mib_per_s);
  GetLogConsole()->Repaint();
  return Ok();
}

// 出力で画面が動くので、先に全体を複製してから出す
Status CmdScreen(const char* args, Output& out) {
  if (args[0] != '\0') {
    return UsageError();
  }
  const Console* console = GetLogConsole();
  const int height = console->Rows();
  const int width = console->Columns();
  const size_t stride = width * 4 + 1;
  char* rows = static_cast<char*>(KMalloc(height * stride));
  if (rows == nullptr) {
    return Failure("out of memory", ErrorKind::kNoMemory);
  }
  int cursor_row, cursor_column;
  bool cursor_enabled;
  int view_offset;
  static char preedit[256], popup[512], ime[8];
  {
    InterruptGuard guard;
    for (int row = 0; row < height; ++row) {
      char* text = rows + row * stride;
      size_t len = 0;
      size_t used = 0;
      for (int col = 0; col < width; ++col) {
        const char32_t c = console->Cell(row, col);
        if (c == Console::kWideTail) {
          continue;
        }
        used += Utf8Encode(c == 0 ? ' ' : c, text + used);
        len = c == 0 ? len : used;
      }
      text[len] = '\0';
    }
    cursor_row = console->CursorRow();
    cursor_column = console->CursorColumn();
    cursor_enabled = console->CursorEnabled();
    view_offset = console->ViewOffset();
    snprintk(preedit, sizeof(preedit), "%s", console->Preedit());
    snprintk(popup, sizeof(popup), "%s", console->Popup());
    snprintk(ime, sizeof(ime), "%s", console->Status());
  }
  out.Uint("view_offset", view_offset);
  out.Uint("columns", width);
  out.Uint("cursor_row", cursor_row);
  out.Uint("cursor_column", cursor_column);
  out.Bool("cursor_enabled", cursor_enabled);
  out.Str("ime", ime);
  out.Str("preedit", preedit);
  out.Str("popup", popup);
  out.BeginArray("rows");
  for (int row = 0; row < height; ++row) {
    out.Str(nullptr, rows + row * stride);
  }
  out.EndArray();
  KFree(rows);
  return Ok();
}

int HexDigit(char c) {
  if (c >= '0' && c <= '9') {
    return c - '0';
  }
  if (c >= 'a' && c <= 'f') {
    return c - 'a' + 10;
  }
  return -1;
}

Status PushHexKeys(const char* args, bool raw) {
  if (args[0] == '\0') {
    return UsageError();
  }
  if (ReadLineRaw() != raw) {
    return Failure(raw ? "console is not in raw mode"
                       : "console is in raw mode",
                   ErrorKind::kBusy);
  }
  for (const char* p = args; *p != '\0'; p += 2) {
    const int hi = HexDigit(p[0]);
    const int lo = hi < 0 ? -1 : HexDigit(p[1]);
    if (lo < 0) {
      return UsageError();
    }
    const char c = static_cast<char>(hi << 4 | lo);
    if (!raw) {
      ReadLinePushChar(c);
    } else if (!ReadLinePushRaw(c)) {
      return Failure("input queue full", ErrorKind::kBusy);
    }
  }
  return Ok();
}

Status CmdRawkeys(const char* args, Output& /*out*/) {
  return PushHexKeys(args, true);
}

Status CmdKeys(const char* args, Output& /*out*/) {
  return PushHexKeys(args, false);
}

const Command kCommands[] = {
    {"mouse", "show mouse position, buttons and packet counts", "mouse",
     CmdMouse},
    {"fbbench", "time full-screen frame buffer fills (redraws the console)",
     "fbbench", CmdFbBench},
    {"screen", "show the console text and cursor", "screen", CmdScreen},
    {"rawkeys", "send hex-encoded bytes to a process reading the raw console",
     "rawkeys <hex>", CmdRawkeys},
    {"keys", "type hex-encoded bytes into the line editor as keyboard input",
     "keys <hex>", CmdKeys},
};

}  // namespace

const CommandTable kDisplayCommands = {kCommands,
                                       sizeof(kCommands) / sizeof(kCommands[0])};
