#include "gui/clock.hpp"

#include "cpu/interrupt_guard.hpp"
#include "drivers/rtc.hpp"
#include "graphics/font.hpp"
#include "interrupt/timer.hpp"
#include "task/task.hpp"

namespace {

constexpr int kWidth = 224;
constexpr int kHeight = 48;
constexpr PixelColor kText{0xff, 0xff, 0xff};

Window* g_window = nullptr;
WindowWriter* g_writer = nullptr;
void (*g_on_update)() = nullptr;
uint32_t g_task_id = 0;

char* PutDigits(char* dst, uint64_t value, int width) {
  for (int i = width - 1; i >= 0; --i) {
    dst[i] = static_cast<char>('0' + value % 10);
    value /= 10;
  }
  return dst + width;
}

char* PutTime(char* dst, uint64_t h, uint64_t m, uint64_t s) {
  dst = PutDigits(dst, h, 2);
  *dst++ = ':';
  dst = PutDigits(dst, m, 2);
  *dst++ = ':';
  return PutDigits(dst, s, 2);
}

void Draw() {
  const uint64_t up = TimerGetTicks() / TimerFrequency();
  char uptime[16] = "up ";
  *PutTime(uptime + 3, up / 3600, up / 60 % 60, up % 60) = '\0';

  const DateTime dt = UnixToDateTime(WallClockUnixSeconds());
  char date[32];
  char* p = PutDigits(date, dt.year, 4);
  *p++ = '-';
  p = PutDigits(p, dt.month, 2);
  *p++ = '-';
  p = PutDigits(p, dt.day, 2);
  *p++ = ' ';
  p = PutTime(p, dt.hour, dt.minute, dt.second);
  *p++ = ' ';
  *p++ = 'U';
  *p++ = 'T';
  *p++ = 'C';
  *p = '\0';

  InterruptGuard guard;
  g_window->buffer.Fill({0, 0, kWidth, kHeight}, 0x00303030);
  g_window->AddDamage({0, 0, kWidth, kHeight});
  WriteString(*g_writer, 8, 6, uptime, kText);
  WriteString(*g_writer, 8, 26, date, kText);
  g_on_update();
}

void ClockMain(void* /*arg*/) {
  for (;;) {
    Draw();
    SleepMs(1000);
  }
}

}  // namespace

bool ClockStart(Compositor& compositor, int x, int y, void (*on_update)()) {
  g_window = compositor.CreateWindow(x, y, kWidth, kHeight, "clock");
  if (g_window == nullptr) {
    return false;
  }
  g_writer = new WindowWriter(*g_window);
  g_on_update = on_update;
  if (g_writer == nullptr) {
    compositor.DestroyWindow(g_window);
    return false;
  }
  g_task_id = TaskCreate("guiclock", ClockMain, nullptr)->id;
  return true;
}

void ClockStop(Compositor& compositor) {
  TaskKill(g_task_id);
  delete g_writer;
  compositor.DestroyWindow(g_window);
}
