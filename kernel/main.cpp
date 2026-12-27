#include <cstdint>
#include <cstddef>
#include <new>

#include "acpi/acpi.hpp"
#include "boot_info.hpp"
#include "cpu/segment.hpp"
#include "crypto/random.hpp"
#include "drivers/e1000.hpp"
#include "drivers/input/i2c_touchpad.hpp"
#include "drivers/rtl8168.hpp"
#include "fs/vfs.hpp"
#include "block/partition.hpp"
#include "drivers/ahci.hpp"
#include "drivers/nvme.hpp"
#include "drivers/rtc.hpp"
#include "drivers/serial.hpp"
#include "graphics/console.hpp"
#include "graphics/frame_buffer_config.hpp"
#include "graphics/graphics.hpp"
#include "graphics/screen.hpp"
#include "input/keyboard.hpp"
#include "input/mouse.hpp"
#include "input/readline.hpp"
#include "interrupt/apic.hpp"
#include "interrupt/interrupt.hpp"
#include "interrupt/ioapic.hpp"
#include "interrupt/pic.hpp"
#include "interrupt/timer.hpp"
#include "install/install.hpp"
#include "memory/frame.hpp"
#include "memory/memory.hpp"
#include "memory/paging.hpp"
#include "pci/pci.hpp"
#include "net/dhcp.hpp"
#include "net/net.hpp"
#include "proc/syscall.hpp"
#include "net/netif.hpp"
#include "net/unic.hpp"
#include "net/tcp.hpp"
#include "shell/printk.hpp"
#include "shell/shell.hpp"
#include "svc/svc.hpp"
#include "task/task.hpp"
#include "usb/xhci.hpp"

namespace {

BootInfo g_boot_info;
alignas(Console) char g_console_storage[sizeof(Console)];

void DevicePollMain(void* /*arg*/) {
  for (;;) {
    XhciPoll();
    NetIfPoll();
    TcpPoll();
    SleepTicks(1);
  }
}

[[noreturn]] void KernelMainOnStack() {
  FrameBufferConfig frame_buffer_config = g_boot_info.frame_buffer_config;
  InitializePaging(frame_buffer_config, g_boot_info.acpi_rsdp);
  ReleaseBootMemory(g_boot_info.kernel_file.phys);
  InstallSetBoot(g_boot_info);
  frame_buffer_config.frame_buffer = static_cast<uint8_t*>(PhysToVirt(
      reinterpret_cast<unsigned long long>(frame_buffer_config.frame_buffer)));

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

  InitializeScreen(frame_buffer_config);
  SerialInit();
  Console& console = *new (g_console_storage) Console{
      *writer, white, black,
      static_cast<int>(frame_buffer_config.horizontal_resolution / 8),
      static_cast<int>(frame_buffer_config.vertical_resolution / 16)};
  if (!console.Allocated()) {
    SerialMirror("console: out of memory\r\n", 24);
    for (;;) {
      __asm__ volatile("cli; hlt");
    }
  }
  SetLogConsole(&console);
  printk("Hello, KEMOS!\n");
  SetupInterrupt(&console);

  printk("boot: acpi\n");
  InitializeAcpi(g_boot_info.acpi_rsdp);
  printk("boot: pci\n");
  InitializePci();

  printk("boot: apic\n");
  DisablePIC();
  if (!InitializeLocalApic()) {
    printk("local APIC init failed\n");
  }
  printk("boot: ioapic\n");
  if (!InitializeIoApic()) {
    printk("IO APIC init failed\n");
  }
  printk("boot: scheduler\n");
  InitializeScheduler();
  printk("boot: syscall\n");
  SyscallInit();
  printk("boot: keyboard\n");
  InitializeKeyboard();
  printk("boot: serial\n");
  SerialEnableRx();
  printk("boot: mouse\n");
  InitializeMouse(static_cast<int>(frame_buffer_config.horizontal_resolution),
                  static_cast<int>(frame_buffer_config.vertical_resolution));
  printk("boot: timer\n");
  InitializeTimer();
  printk("boot: net\n");
  InitializeNet();
  printk("boot: clock\n");
  InitializeWallClock();
  printk("boot: random\n");
  InitializeRandom();
  SetTimerConsole(&console);
  SetKeyListener(ReadLinePushChar);
  printk("boot: sti\n");
  __asm__("sti");
  printk("boot: xhci\n");
  InitializeXhci();
  printk("boot: nvme\n");
  InitializeNvme();
  printk("boot: ahci\n");
  InitializeAhci();
  printk("boot: partitions\n");
  InitializePartitions();
  printk("boot: vfs\n");
  InitializeVfs(g_boot_info.boot_partition_guid);
  KeyboardApplyConfig();
  const bool user_nic = UnicConfigured();
  if (user_nic) {
    printk("boot: nic driver in user space\n");
  } else {
    printk("boot: e1000\n");
    InitializeE1000();
    printk("boot: rtl8168\n");
    InitializeRtl8168();
  }
  printk("boot: i2c-hid\n");
  InitializeI2cTouchpad();
  printk("boot: shell\n");
  PrintLiveBanner();
  InitializeShell(&console);
  SvcInit();
  ShellStart();

  TaskCreate("devpoll", DevicePollMain, nullptr);
  StartDhcp(user_nic);
  IdleLoop();
}

}  // namespace

extern "C" void KernelMain(const BootInfo* boot_info) {
  __asm__("cli");
  g_boot_info = *boot_info;
  SetupSegments();
  InitializeMemoryMap(g_boot_info.memory_map);
  SetKernelRange(g_boot_info.kernel_first, g_boot_info.kernel_last);
  InitializeFrameAllocator(g_boot_info.frame_buffer_config,
                           g_boot_info.kernel_first, g_boot_info.kernel_last,
                           g_boot_info.boot_mem_first,
                           g_boot_info.boot_mem_last);

  constexpr int kStackPages = 16;
  const unsigned long long stack_phys = AllocPage();
  for (int i = 1; i < kStackPages; ++i) {
    AllocPage();
  }
  if (stack_phys == 0) {
    for (;;) {
      __asm__ volatile("cli; hlt");
    }
  }
  const unsigned long long stack_top =
      reinterpret_cast<unsigned long long>(PhysToVirt(stack_phys)) +
      kStackPages * kPageSize;
  __asm__ volatile("mov %0, %%rsp; call *%1"
                   :
                   : "r"(stack_top), "r"(KernelMainOnStack)
                   : "memory");
  __builtin_unreachable();
}
