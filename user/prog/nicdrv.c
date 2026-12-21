#include <stdio.h>
#include <string.h>

#include "udrv.h"

enum {
  REG_ICR = 0x00c0,
  REG_ICS = 0x00c8,
  REG_IMS = 0x00d0,
  REG_TCTL = 0x0400,
  REG_TDBAL = 0x3800,
  REG_TDBAH = 0x3804,
  REG_TDLEN = 0x3808,
  REG_TDH = 0x3810,
  REG_TDT = 0x3818,
  REG_RAL0 = 0x5400,
  REG_RAH0 = 0x5404,
  ICR_LSC = 1 << 2,
  TCTL_EN = 1 << 1,
  TX_CMD = 0x0b,
  DESC_DD = 1,
  RING_BYTES = 128,
  PACKET_OFFSET = 1024,
  PACKET_LEN = 60
};

struct TxDesc {
  unsigned long addr;
  unsigned short length;
  unsigned char cso, cmd, status, css;
  unsigned short special;
};

static volatile unsigned* regs;

static unsigned rd(unsigned reg) { return regs[reg / 4]; }
static void wr(unsigned reg, unsigned value) { regs[reg / 4] = value; }

static int fail(const char* what, long err) {
  printf("nicdrv: %s failed: %s\n", what, strerror(err));
  return 1;
}

int main(void) {
  long id = cfg_read(0, 4);
  if (id < 0) {
    return fail("cfg_read", id);
  }
  printf("nicdrv: pci id %x:%x\n", (unsigned)id & 0xffff, (unsigned)id >> 16);

  long err = cfg_write(4, 2, cfg_read(4, 2) | 0x7);
  if (err < 0) {
    return fail("cfg_write", err);
  }

  struct UdrvBarInfo info;
  err = bar_info(0, &info);
  if (err < 0) {
    return fail("bar_info", err);
  }
  regs = map_bar(0);
  if ((long)regs < 0) {
    return fail("map_bar", (long)regs);
  }
  unsigned ral = rd(REG_RAL0), rah = rd(REG_RAH0);
  printf("nicdrv: mac");
  for (int i = 0; i < 6; ++i) {
    unsigned b = (i < 4 ? ral >> (8 * i) : rah >> (8 * (i - 4))) & 0xff;
    printf("%c%c%c", i == 0 ? ' ' : ':', "0123456789abcdef"[b >> 4],
           "0123456789abcdef"[b & 15]);
  }
  printf("\n");

  for (unsigned bar = 1; bar < 6; ++bar) {
    if (bar_info(bar, &info) == 0 && info.type == UDRV_BAR_IO) {
      io_out(bar, 0, 4, REG_RAL0);
      printf("nicdrv: io %s\n",
             io_in(bar, 4, 4) == (long)ral ? "match" : "mismatch");
    }
  }

  struct UdrvDma dma;
  err = dma_alloc(1, &dma);
  if (err < 0) {
    return fail("dma_alloc", err);
  }
  struct TxDesc* ring = (struct TxDesc*)dma.user;
  unsigned char* packet = (unsigned char*)dma.user + PACKET_OFFSET;
  memset(packet, 0xff, PACKET_LEN);
  ring[0].addr = dma.phys + PACKET_OFFSET;
  ring[0].length = PACKET_LEN;
  ring[0].cmd = TX_CMD;
  ring[0].status = 0;
  wr(REG_TDBAL, (unsigned)dma.phys);
  wr(REG_TDBAH, (unsigned)(dma.phys >> 32));
  wr(REG_TDLEN, RING_BYTES);
  wr(REG_TDH, 0);
  wr(REG_TDT, 0);
  wr(REG_TCTL, TCTL_EN);
  wr(REG_TDT, 1);
  for (int i = 0; i < 100 && (((volatile struct TxDesc*)ring)[0].status & DESC_DD) == 0; ++i) {
    sleep_ms(10);
  }
  printf("nicdrv: dma %s\n",
         (((volatile struct TxDesc*)ring)[0].status & DESC_DD) ? "done" : "timeout");

  err = irq_enable();
  if (err == -ENOSYS) {
    printf("nicdrv: irq unsupported\n");
    return 0;
  }
  if (err < 0) {
    return fail("irq_enable", err);
  }
  wr(REG_IMS, ICR_LSC);
  wr(REG_ICS, ICR_LSC);
  long count = irq_wait(1000);
  rd(REG_ICR);
  irq_wait(0);
  printf("nicdrv: irq %s\n", count > 0 ? "ok" : "none");
  printf("nicdrv: idle wait %ld\n", irq_wait(50));
  return 0;
}
