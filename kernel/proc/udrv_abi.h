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
  SYS_DRV_IRQ_WAIT = 38,   // irq_wait(timeout_ms): 割り込み回数(2以上は取りこぼし/合流)。0はタイムアウト
  SYS_DRV_NET_ATTACH = 39, // net_attach(mac6): eth0をこのドライバのNICとして登録。リンクはダウンで始まる。他が接続中は -EBUSY
  SYS_DRV_NET_LINK = 40,   // net_link(up): リンク状態を伝える
  SYS_DRV_NET_RX = 41,     // net_rx(frame, len): 受信フレームをスタックへ渡す(FCS無し、14〜1514バイト)。キュー満杯は -EAGAIN
  SYS_DRV_NET_TX = 42      // net_tx(buf, cap, timeout_ms): 送信すべきフレームを1件buf(cap>=1514)へ取り出し、長さを返す。timeout_msまで待ち、無ければ0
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
