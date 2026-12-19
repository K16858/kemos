#include <cstdint>
#include <cstddef>
#include <new>

#include "acpi/acpi.hpp"
#include "boot_info.hpp"
#include "cpu/segment.hpp"
#include "drivers/rtc.hpp"
#include "drivers/serial.hpp"
#include "graphics/console.hpp"
#include "graphics/frame_buffer_config.hpp"
#include "graphics/graphics.hpp"
#include "input/keyboard.hpp"
#include "input/readline.hpp"
#include "interrupt/apic.hpp"
#include "interrupt/interrupt.hpp"
#include "interrupt/ioapic.hpp"
#include "interrupt/pic.hpp"
#include "interrupt/timer.hpp"
#include "memory/frame.hpp"
#include "memory/memory.hpp"
#include "memory/paging.hpp"
#include "pci/pci.hpp"
#include "shell/printk.hpp"
#include "shell/shell.hpp"

extern "C" void KernelMain(const BootInfo* boot_info) {
  const FrameBufferConfig& frame_buffer_config = boot_info->frame_buffer_config;
  const MemoryMap& memory_map = boot_info->memory_map;
  const unsigned long long kernel_first = boot_info->kernel_first;
  const unsigned long long kernel_last = boot_info->kernel_last;
  __asm__("cli");
  SetupSegments();
  InitializeMemoryMap(memory_map);
  SetKernelRange(kernel_first, kernel_last);
  InitializeFrameAllocator(frame_buffer_config, kernel_first, kernel_last);

  {
    constexpr int kStackPages = 16;
    const unsigned long long top = AllocPage();
    for (int i = 1; i < kStackPages; ++i) {
      AllocPage();
    }
    if (top != 0) {
      const unsigned long long stack_top =
          reinterpret_cast<unsigned long long>(PhysToVirt(top)) +
          kStackPages * kPageSize;
      __asm__ volatile("mov %0, %%rsp" : : "r"(stack_top) : "memory");
    }
  }

  InitializePaging(frame_buffer_config);

  char pixel_writer_buf[sizeof(RGBResv8BitPerColorPixelWriter)];
  PixelWriter* writer;
  if (frame_buffer_config.pixel_format == kPixelRGBResv8BitPerColor) {
    writer = new (pixel_writer_buf)
        RGBResv8BitPerColorPixelWriter{frame_buffer_config};
  } else {
    writer = new (pixel_writer_buf)
        BGRResv8BitPerColorPixelWriter{frame_buffer_config};
  }

  const PixelColor black{0, 0, 0};
  const PixelColor white{255, 255, 255};
  for (int y = 0;
       y < static_cast<int>(frame_buffer_config.vertical_resolution); ++y) {
    for (int x = 0;
         x < static_cast<int>(frame_buffer_config.horizontal_resolution); ++x) {
      writer->Write(x, y, black);
    }
  }

  SerialInit();
  Console console{*writer, white, black};
  SetLogConsole(&console);
  printk("Hello, KEMOS!\n");

  InitializeAcpi(boot_info->acpi_rsdp);
  InitializePci();

  SetupInterrupt(&console);

  DisablePIC();
  if (!InitializeLocalApic()) {
    printk("local APIC init failed\n");
  }
  if (!InitializeIoApic()) {
    printk("IO APIC init failed\n");
  }
  InitializeKeyboard();
  InitializeTimer();
  InitializeWallClock();
  SetTimerConsole(&console);
  SetKeyListener(ReadLinePushChar);
  InitializeShell(&console);
  __asm__("sti");

  while (1) {
    __asm__("hlt");
    TimerPoll();
    KeyboardPoll();
    SerialPoll();
    ShellPoll();
  }
}
