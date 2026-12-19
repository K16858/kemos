#include "gui/terminal.hpp"

#include "input/readline.hpp"

namespace {

struct Terminal {
  Terminal(Window& window)
      : window(&window),
        writer(window),
        console(writer, {255, 255, 255}, {0, 0, 0}) {}

  Window* window;
  WindowWriter writer;
  Console console;
};

Terminal* g_terminal = nullptr;

}  // namespace

bool TerminalCreate(Compositor& compositor, int x, int y,
                    void (*on_update)()) {
  Window* window =
      compositor.CreateWindow(x, y, 8 * Console::kColumns,
                              16 * Console::kRows, "terminal");
  if (window == nullptr) {
    return false;
  }
  g_terminal = new Terminal(*window);
  if (g_terminal == nullptr) {
    compositor.DestroyWindow(window);
    return false;
  }
  window->on_key = ReadLinePushChar;
  g_terminal->console.SetUpdateHook(on_update);
  return true;
}

void TerminalDestroy(Compositor& compositor) {
  compositor.DestroyWindow(g_terminal->window);
  delete g_terminal;
  g_terminal = nullptr;
}

Console* TerminalConsole() {
  return &g_terminal->console;
}

Window* TerminalWindow() {
  return g_terminal->window;
}
