#include "input/mouse.hpp"

#include <cstddef>

#include "cpu/interrupt_guard.hpp"
#include "input/ps2_mouse.hpp"

namespace {

constexpr size_t kQueueSize = 128;

MouseEvent g_queue[kQueueSize];
size_t g_head = 0;
size_t g_tail = 0;
void (*g_listener)() = nullptr;
MouseStats g_stats;
int g_width = 0;
int g_height = 0;

int Clamp(int v, int max) {
  return v < 0 ? 0 : (v >= max ? max - 1 : v);
}

}  // namespace

void InitializeMouse(int width, int height) {
  g_width = width;
  g_height = height;
  g_stats = {};
  g_stats.x = width / 2;
  g_stats.y = height / 2;
  g_stats.ps2 = InitializePs2Mouse();
}

void MouseReport(MouseSource source, int dx, int dy, uint8_t buttons) {
  InterruptGuard guard;
  if (source == MouseSource::kPs2) {
    ++g_stats.ps2_packets;
  } else if (source == MouseSource::kUsb) {
    ++g_stats.usb_reports;
  } else {
    ++g_stats.i2c_reports;
  }
  g_stats.x = Clamp(g_stats.x + dx, g_width);
  g_stats.y = Clamp(g_stats.y + dy, g_height);
  g_stats.buttons = buttons;
  const size_t next = (g_head + 1) % kQueueSize;
  if (next == g_tail) {
    ++g_stats.dropped;
  } else {
    g_queue[g_head] = {dx, dy, buttons};
    g_head = next;
  }
  if (g_listener != nullptr) {
    g_listener();
  }
}

bool MousePop(MouseEvent* event) {
  InterruptGuard guard;
  if (g_tail == g_head) {
    return false;
  }
  *event = g_queue[g_tail];
  g_tail = (g_tail + 1) % kQueueSize;
  return true;
}

void MouseFlush(int* x, int* y) {
  InterruptGuard guard;
  g_tail = g_head;
  *x = g_stats.x;
  *y = g_stats.y;
}

void SetMouseListener(void (*listener)()) {
  g_listener = listener;
}

MouseStats MouseGetStats() {
  InterruptGuard guard;
  return g_stats;
}
