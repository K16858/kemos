#include "nicloop.h"

enum {
  REG_CTRL = 0x0000,
  REG_STATUS = 0x0008,
  REG_EERD = 0x0014,
  REG_ICR = 0x00c0,
  REG_IMC = 0x00d8,
  REG_RCTL = 0x0100,
  REG_TCTL = 0x0400,
  REG_TIPG = 0x0410,
  REG_RDBAL = 0x2800,
  REG_RDBAH = 0x2804,
  REG_RDLEN = 0x2808,
  REG_RDH = 0x2810,
  REG_RDT = 0x2818,
  REG_TDBAL = 0x3800,
  REG_TDBAH = 0x3804,
  REG_TDLEN = 0x3808,
  REG_TDH = 0x3810,
  REG_TDT = 0x3818,
  REG_MTA = 0x5200,
  REG_RAL0 = 0x5400,
  REG_RAH0 = 0x5404,
  MTA_ENTRIES = 128,
  CTRL_SLU = 1 << 6,
  CTRL_RST = 1 << 26,
  STATUS_LU = 1 << 1,
  RCTL_EN = 1 << 1,
  RCTL_BAM = 1 << 15,
  RCTL_SECRC = 1 << 26,
  TCTL_EN = 1 << 1,
  TCTL_PSP = 1 << 3,
  TCTL_CT = 0x0f << 4,
  TCTL_COLD = 0x40 << 12,
  TIPG_DEFAULT = 0x0060200a,
  RAH_AV = 1u << 31,
  TX_CMD = 0x0b,
  DESC_DD = 1,
  RX_EOP = 2,
  RX_COUNT = 64,
  TX_COUNT = 16,
  BUF_SIZE = 2048,
  PAGE = 4096,
  RX_RING_PAGE = 0,
  TX_RING_PAGE = 1,
  RX_BUF_PAGE = 2,
  TX_BUF_PAGE = RX_BUF_PAGE + RX_COUNT * BUF_SIZE / PAGE,
  DMA_PAGES = TX_BUF_PAGE + TX_COUNT * BUF_SIZE / PAGE,
  SPIN = 1000000,
  DEV_82540EM = 0x100e,
  DEV_82574L = 0x10d3
};

struct RxDesc {
  unsigned long addr;
  unsigned short length, checksum;
  unsigned char status, errors;
  unsigned short special;
};

struct TxDesc {
  unsigned long addr;
  unsigned short length;
  unsigned char cso, cmd, status, css;
  unsigned short special;
};

static volatile unsigned* regs;
static struct UdrvDma dma;
static volatile struct RxDesc* rx_ring;
static volatile struct TxDesc* tx_ring;
static unsigned rx_next, tx_tail;
static int eerd_e1000e;

static unsigned rd(unsigned reg) { return regs[reg / 4]; }
static void wr(unsigned reg, unsigned value) { regs[reg / 4] = value; }

static unsigned char* rx_buf(unsigned i) {
  return (unsigned char*)dma.user + RX_BUF_PAGE * PAGE + i * BUF_SIZE;
}

static unsigned char* tx_buf(unsigned i) {
  return (unsigned char*)dma.user + TX_BUF_PAGE * PAGE + i * BUF_SIZE;
}

static unsigned long buf_phys(unsigned page, unsigned i) {
  return dma.phys + page * PAGE + i * BUF_SIZE;
}

static int reset(void) {
  wr(REG_IMC, 0xffffffffu);
  wr(REG_RCTL, 0);
  wr(REG_TCTL, 0);
  wr(REG_CTRL, rd(REG_CTRL) | CTRL_RST);
  for (int i = 0; i < SPIN; ++i) {
    if ((rd(REG_CTRL) & CTRL_RST) == 0) {
      wr(REG_IMC, 0xffffffffu);
      rd(REG_ICR);
      return 1;
    }
  }
  return 0;
}

static int read_eeprom(unsigned word, unsigned short* value) {
  wr(REG_EERD, 1u | (word << (eerd_e1000e ? 2 : 8)));
  unsigned done = eerd_e1000e ? 1u << 1 : 1u << 4;
  for (int i = 0; i < SPIN; ++i) {
    unsigned v = rd(REG_EERD);
    if (v & done) {
      *value = v >> 16;
      return 1;
    }
  }
  return 0;
}

static int read_mac(unsigned char mac[6]) {
  unsigned ral = rd(REG_RAL0), rah = rd(REG_RAH0);
  if (ral != 0 || (rah & 0xffff) != 0) {
    for (int i = 0; i < 4; ++i) {
      mac[i] = ral >> (8 * i);
    }
    mac[4] = rah;
    mac[5] = rah >> 8;
    return 1;
  }
  for (unsigned w = 0; w < 3; ++w) {
    unsigned short v;
    if (!read_eeprom(w, &v)) {
      return 0;
    }
    mac[2 * w] = v;
    mac[2 * w + 1] = v >> 8;
  }
  wr(REG_RAL0, mac[0] | mac[1] << 8 | mac[2] << 16 | (unsigned)mac[3] << 24);
  wr(REG_RAH0, mac[4] | mac[5] << 8 | RAH_AV);
  return 1;
}

static void setup_rings(void) {
  rx_ring = (volatile struct RxDesc*)(dma.user + RX_RING_PAGE * PAGE);
  tx_ring = (volatile struct TxDesc*)(dma.user + TX_RING_PAGE * PAGE);
  unsigned long rx_phys = dma.phys + RX_RING_PAGE * PAGE;
  unsigned long tx_phys = dma.phys + TX_RING_PAGE * PAGE;
  for (unsigned i = 0; i < RX_COUNT; ++i) {
    rx_ring[i].addr = buf_phys(RX_BUF_PAGE, i);
    rx_ring[i].status = 0;
  }
  for (unsigned i = 0; i < TX_COUNT; ++i) {
    tx_ring[i].addr = buf_phys(TX_BUF_PAGE, i);
    tx_ring[i].cmd = 0;
    tx_ring[i].status = DESC_DD;
  }
  wr(REG_RDBAL, (unsigned)rx_phys);
  wr(REG_RDBAH, (unsigned)(rx_phys >> 32));
  wr(REG_RDLEN, RX_COUNT * sizeof(struct RxDesc));
  wr(REG_RDH, 0);
  wr(REG_RDT, RX_COUNT - 1);
  wr(REG_RCTL, RCTL_EN | RCTL_BAM | RCTL_SECRC);
  wr(REG_TDBAL, (unsigned)tx_phys);
  wr(REG_TDBAH, (unsigned)(tx_phys >> 32));
  wr(REG_TDLEN, TX_COUNT * sizeof(struct TxDesc));
  wr(REG_TDH, 0);
  wr(REG_TDT, 0);
  wr(REG_TIPG, TIPG_DEFAULT);
  wr(REG_TCTL, TCTL_EN | TCTL_PSP | TCTL_CT | TCTL_COLD);
}

static void poll_rx(void) {
  for (;;) {
    volatile struct RxDesc* d = &rx_ring[rx_next];
    if ((d->status & DESC_DD) == 0) {
      return;
    }
    if ((d->status & RX_EOP) && d->errors == 0 && d->length >= 14) {
      net_rx(rx_buf(rx_next), d->length);
    }
    d->status = 0;
    wr(REG_RDT, rx_next);
    rx_next = (rx_next + 1) % RX_COUNT;
  }
}

static int send(const unsigned char* frame, unsigned len) {
  volatile struct TxDesc* d = &tx_ring[tx_tail];
  if ((d->status & DESC_DD) == 0) {
    return 0;
  }
  memcpy(tx_buf(tx_tail), frame, len);
  d->length = len;
  d->cmd = TX_CMD;
  d->status = 0;
  tx_tail = (tx_tail + 1) % TX_COUNT;
  wr(REG_TDT, tx_tail);
  return 1;
}

static int link_up(void) { return (rd(REG_STATUS) & STATUS_LU) != 0; }

int main(void) {
  long id = cfg_read(0, 4);
  if (id < 0) {
    return nic_fail("e1000d", "cfg_read", id);
  }
  unsigned device = (unsigned)id >> 16;
  if ((id & 0xffff) != 0x8086 || (device != DEV_82540EM && device != DEV_82574L)) {
    printf("e1000d: unsupported device %x:%x\n", (unsigned)id & 0xffff, device);
    return 1;
  }
  eerd_e1000e = device == DEV_82574L;
  long err = cfg_write(4, 2, cfg_read(4, 2) | 0x7);
  if (err < 0) {
    return nic_fail("e1000d", "cfg_write", err);
  }
  regs = map_bar(0);
  if ((long)regs < 0) {
    return nic_fail("e1000d", "map_bar", (long)regs);
  }
  if (!reset()) {
    printf("e1000d: reset timed out\n");
    return 1;
  }
  wr(REG_CTRL, rd(REG_CTRL) | CTRL_SLU);
  unsigned char mac[6];
  if (!read_mac(mac)) {
    printf("e1000d: cannot read MAC\n");
    return 1;
  }
  for (int i = 0; i < MTA_ENTRIES; ++i) {
    wr(REG_MTA + 4 * i, 0);
  }
  err = dma_alloc(DMA_PAGES, &dma);
  if (err < 0) {
    return nic_fail("e1000d", "dma_alloc", err);
  }
  setup_rings();
  static const struct NicOps ops = {poll_rx, send, link_up};
  return nic_run("e1000d", mac, &ops);
}
