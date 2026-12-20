#pragma once

#include <stdint.h>

// ユーザ空間ドライバ用システムコール。割り当てられたPCIデバイスだけが対象で、
// 割り当てが無いプロセスは -EPERM。引数と戻り値の規約は syscall_numbers.h と同じ
enum UdrvSyscall {
  SYS_DRV_CFG_READ = 30,   // cfg_read(offset, size 1/2/4): コンフィグ空間の値
  SYS_DRV_CFG_WRITE = 31,  // cfg_write(offset, size 2/4, value): BAR・MSI/MSI-X領域は書けない
  SYS_DRV_BAR_INFO = 32,   // bar_info(bar, UdrvBarInfo*)
  SYS_DRV_MAP_BAR = 33,    // map_bar(bar): メモリBARを非キャッシュでマップしたユーザアドレス
  SYS_DRV_IO_IN = 34,      // io_in(bar, offset, size 1/2/4): I/O BAR内のポート読み出し
  SYS_DRV_IO_OUT = 35,     // io_out(bar, offset, size 1/2/4, value)
  SYS_DRV_DMA_ALLOC = 36,  // dma_alloc(pages, UdrvDma*): 物理連続バッファ。終了時に解放
  SYS_DRV_IRQ_ENABLE = 37, // irq_enable(): MSIを有効にする。MSI非対応は -ENOSYS
  SYS_DRV_IRQ_WAIT = 38    // irq_wait(timeout_ms): 割り込み回数(2以上は取りこぼし/合流)。0はタイムアウト
};

enum UdrvBarType {
  UDRV_BAR_NONE = 0,
  UDRV_BAR_MEMORY = 1,
  UDRV_BAR_IO = 2
};

struct UdrvBarInfo {
  uint32_t type;
  uint32_t reserved;
  uint64_t base;
  uint64_t size;
};

struct UdrvDma {
  uint64_t user;
  uint64_t phys;
};
