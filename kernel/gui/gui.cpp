#include "gui/gui.hpp"

#include "cpu/interrupt_guard.hpp"
#include "gui/clock.hpp"
#include "gui/compositor.hpp"
#include "graphics/screen.hpp"
#include "gui/terminal.hpp"
#include "input/keyboard.hpp"
#include "input/mouse.hpp"
#include "input/readline.hpp"
#include "interrupt/timer.hpp"
#include "shell/printk.hpp"
#include "task/task.hpp"

namespace {

Compositor* g_compositor = nullptr;
WaitQueue g_wait;
volatile bool g_work = false;
volatile bool g_stop = false;
volatile bool g_finished = true;
bool g_running = false;
Console* g_text_console = nullptr;

int g_cursor_x = 0;
int g_cursor_y = 0;
bool g_left_down = false;
Window* g_dragged = nullptr;
int g_grab_x = 0;
int g_grab_y = 0;

int Clamp(int v, int max) {
  return v < 0 ? 0 : (v >= max ? max - 1 : v);
}

void OnKey(char c) {
  Window* focused = g_compositor->focused();
  if (focused != nullptr && focused->on_key != nullptr) {
    focused->on_key(c);
  }
}

void HandleMouse(const MouseEvent& event) {
  const FrameBufferConfig& screen = ScreenConfig();
  g_cursor_x = Clamp(g_cursor_x + event.dx, screen.horizontal_resolution);
  g_cursor_y = Clamp(g_cursor_y + event.dy, screen.vertical_resolution);
  g_compositor->MoveCursor(g_cursor_x, g_cursor_y);

  const bool left = (event.buttons & kMouseButtonLeft) != 0;
  if (left && !g_left_down) {
    Window* hit = g_compositor->WindowAt(g_cursor_x, g_cursor_y);
    if (hit != nullptr) {
      g_compositor->Focus(hit);
      if (hit->TitleBar().Contains(g_cursor_x, g_cursor_y)) {
        g_dragged = hit;
        g_grab_x = g_cursor_x - hit->x;
        g_grab_y = g_cursor_y - hit->y;
      }
    }
  }
  if (!left) {
    g_dragged = nullptr;
  }
  if (g_dragged != nullptr) {
    g_compositor->MoveWindow(g_dragged, g_cursor_x - g_grab_x,
                            g_cursor_y - g_grab_y);
  }
  g_left_down = left;
}

void GuiMain(void* /*arg*/) {
  for (;;) {
    {
      InterruptGuard guard;
      if (!g_work && !g_stop) {
        g_wait.Wait(true);
      }
      g_work = false;
    }
    if (g_stop) {
      break;
    }
    MouseEvent event;
    while (MousePop(&event)) {
      HandleMouse(event);
    }
    g_compositor->Flush();
    SleepTicks(1);
  }
  g_finished = true;
}

}  // namespace

void GuiWake() {
  g_work = true;
  g_wait.WakeAll();
}

bool GuiRunning() {
  return g_running;
}

int GuiWindowCount() {
  return g_compositor != nullptr ? g_compositor->window_count() : 0;
}

bool GuiStart() {
  g_compositor = new Compositor;
  if (g_compositor == nullptr) {
    return false;
  }
  if (!g_compositor->Initialize()) {
    delete g_compositor;
    return false;
  }
  if (!ClockStart(*g_compositor, 700, 60, GuiWake) ||
      !TerminalCreate(*g_compositor, 40, 40, GuiWake)) {
    if (g_compositor->window_count() > 0) {
      ClockStop(*g_compositor);
    }
    g_compositor->Shutdown();
    delete g_compositor;
    return false;
  }

  const FrameBufferConfig& screen = ScreenConfig();
  g_stop = false;
  g_finished = false;
  g_left_down = false;
  g_dragged = nullptr;
  MouseFlush(&g_cursor_x, &g_cursor_y);
  g_cursor_x = Clamp(g_cursor_x, screen.horizontal_resolution);
  g_cursor_y = Clamp(g_cursor_y, screen.vertical_resolution);
  g_compositor->MoveCursor(g_cursor_x, g_cursor_y);

  g_text_console = GetLogConsole();
  Console* terminal = TerminalConsole();
  SetLogConsole(terminal);
  ReadLineSetConsole(terminal);
  SetTimerConsole(terminal);
  SetKeyListener(OnKey);
  SetMouseListener(GuiWake);
  g_running = true;
  g_work = true;
  TaskCreate("gui", GuiMain, nullptr);
  return true;
}

void GuiStop() {
  g_stop = true;
  GuiWake();
  while (!g_finished) {
    SleepTicks(1);
  }
  SetMouseListener(nullptr);
  SetKeyListener(ReadLinePushChar);
  SetLogConsole(g_text_console);
  ReadLineSetConsole(g_text_console);
  SetTimerConsole(g_text_console);
  ClockStop(*g_compositor);
  TerminalDestroy(*g_compositor);
  g_compositor->Shutdown();
  delete g_compositor;
  g_compositor = nullptr;
  ScreenFill(0);
  g_text_console->Repaint();
  g_running = false;
}
