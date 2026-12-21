#pragma once

#include "udrv_abi.h"
#include "ulib.h"

static inline long udrv_call(long number, long a1, long a2, long a3, long a4) {
  register long r10 __asm__("r10") = a4;
  long ret;
  __asm__ volatile("syscall"
                   : "=a"(ret)
                   : "a"(number), "D"(a1), "S"(a2), "d"(a3), "r"(r10)
                   : "rcx", "r11", "memory");
  return ret;
}

static inline long cfg_read(unsigned offset, unsigned size) {
  return udrv_call(SYS_DRV_CFG_READ, offset, size, 0, 0);
}

static inline long cfg_write(unsigned offset, unsigned size, unsigned value) {
  return udrv_call(SYS_DRV_CFG_WRITE, offset, size, value, 0);
}

static inline long bar_info(unsigned bar, struct UdrvBarInfo* info) {
  return udrv_call(SYS_DRV_BAR_INFO, bar, (long)info, 0, 0);
}

static inline void* map_bar(unsigned bar) {
  return (void*)udrv_call(SYS_DRV_MAP_BAR, bar, 0, 0, 0);
}

static inline long io_in(unsigned bar, unsigned offset, unsigned size) {
  return udrv_call(SYS_DRV_IO_IN, bar, offset, size, 0);
}

static inline long io_out(unsigned bar, unsigned offset, unsigned size,
                          unsigned value) {
  return udrv_call(SYS_DRV_IO_OUT, bar, offset, size, value);
}

static inline long dma_alloc(unsigned pages, struct UdrvDma* dma) {
  return udrv_call(SYS_DRV_DMA_ALLOC, pages, (long)dma, 0, 0);
}

static inline long irq_enable(void) {
  return udrv_call(SYS_DRV_IRQ_ENABLE, 0, 0, 0, 0);
}

static inline long irq_wait(unsigned long timeout_ms) {
  return udrv_call(SYS_DRV_IRQ_WAIT, (long)timeout_ms, 0, 0, 0);
}

static inline long net_attach(const unsigned char mac[6]) {
  return udrv_call(SYS_DRV_NET_ATTACH, (long)mac, 0, 0, 0);
}

static inline long net_link(unsigned up) {
  return udrv_call(SYS_DRV_NET_LINK, up, 0, 0, 0);
}

static inline long net_rx(const void* frame, unsigned len) {
  return udrv_call(SYS_DRV_NET_RX, (long)frame, len, 0, 0);
}

static inline long net_tx(void* buf, unsigned cap, unsigned long timeout_ms) {
  return udrv_call(SYS_DRV_NET_TX, (long)buf, cap, (long)timeout_ms, 0);
}
