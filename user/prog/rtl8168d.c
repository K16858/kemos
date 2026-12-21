#include "nicloop.h"

enum {
  REG_IDR0 = 0x00,
  REG_DTCCR = 0x10,
  REG_TNPDS = 0x20,
  REG_CR = 0x37,
  REG_TXPOLL = 0x38,
  REG_IMR = 0x3c,
  REG_ISR = 0x3e,
  REG_TCR = 0x40,
  REG_RCR = 0x44,
  REG_9346CR = 0x50,
  REG_PHYSTATUS = 0x6c,
  REG_RMS = 0xda,
  REG_CPCMD = 0xe0,
  REG_RDSAR = 0xe4,
  REG_MTPS = 0xec,
  DTCCR_RESET = 1 << 0,
  CR_RST = 1 << 4,
  CR_RE = 1 << 3,
  CR_TE = 1 << 2,
  TXPOLL_NPQ = 1 << 6,
  CR9346_UNLOCK = 0xc0,
  CR9346_LOCK = 0x00,
  PHYSTATUS_LINK = 1 << 1,
  TCR_XID_MASK = 0x7cf00000,
  TCR_IFG = 3 << 24,
  TCR_MXDMA_UNLIMITED = 7 << 8,
  TCR_AUTO_FIFO = 1 << 7,
  RCR_ACCEPT_PHYS = 1 << 1,
  RCR_ACCEPT_BROADCAST = 1 << 3,
  RCR_RXFIFO_NOTHRESH = 7 << 13,
  RCR_MXDMA_UNLIMITED = 7 << 8,
  CPCMD_PCI_DAC = 1 << 4,
  CPCMD_RX_CHKSUM = 1 << 5,
  CPCMD_RX_VLAN = 1 << 6,
  MTPS_MAX = 0x3b,
  DESC_OWN = 1u << 31,
  DESC_EOR = 1u << 30,
  DESC_FS = 1u << 29,
  DESC_LS = 1u << 28,
  RX_ERROR_SUMMARY = 1 << 21,
  RX_LENGTH_MASK = 0x3fff,
  FCS_LEN = 4,
  MIN_FRAME = 60,
  RX_COUNT = 64,
  TX_COUNT = 16,
  BUF_SIZE = 2048,
  PAGE = 4096,
  RX_RING_PAGE = 0,
  TX_RING_PAGE = 1,
  TALLY_PAGE = 2,
  RX_BUF_PAGE = 3,
  TX_BUF_PAGE = RX_BUF_PAGE + RX_COUNT * BUF_SIZE / PAGE,
  DMA_PAGES = TX_BUF_PAGE + TX_COUNT * BUF_SIZE / PAGE,
  SPIN = 1000000
};

struct Desc {
  unsigned opts1, opts2;
  unsigned long addr;
};

static volatile unsigned char* regs;
static struct UdrvDma dma;
static volatile struct Desc* rx_ring;
static volatile struct Desc* tx_ring;
static unsigned rx_next, tx_tail;

static unsigned char rd8(unsigned reg) { return regs[reg]; }
static unsigned short rd16(unsigned reg) { return *(volatile unsigned short*)(regs + reg); }
static unsigned rd32(unsigned reg) { return *(volatile unsigned*)(regs + reg); }
static void wr8(unsigned reg, unsigned char v) { regs[reg] = v; }
static void wr16(unsigned reg, unsigned short v) { *(volatile unsigned short*)(regs + reg) = v; }
static void wr32(unsigned reg, unsigned v) { *(volatile unsigned*)(regs + reg) = v; }

static unsigned char* page_at(unsigned page) {
  return (unsigned char*)dma.user + page * PAGE;
}

static unsigned char* rx_buf(unsigned i) {
  return page_at(RX_BUF_PAGE) + i * BUF_SIZE;
}

static unsigned char* tx_buf(unsigned i) {
  return page_at(TX_BUF_PAGE) + i * BUF_SIZE;
}

static int reset(void) {
  wr16(REG_IMR, 0);
  wr8(REG_CR, CR_RST);
  for (int i = 0; i < SPIN; ++i) {
    if ((rd8(REG_CR) & CR_RST) == 0) {
      return 1;
    }
  }
  return 0;
}

static int tally_reset(void) {
  unsigned long phys = dma.phys + TALLY_PAGE * PAGE;
  wr32(REG_DTCCR + 4, (unsigned)(phys >> 32));
  wr32(REG_DTCCR, (unsigned)phys | DTCCR_RESET);
  for (int i = 0; i < SPIN; ++i) {
    if ((rd32(REG_DTCCR) & DTCCR_RESET) == 0) {
      return 1;
    }
  }
  return 0;
}

static void setup_rings(void) {
  rx_ring = (volatile struct Desc*)page_at(RX_RING_PAGE);
  tx_ring = (volatile struct Desc*)page_at(TX_RING_PAGE);
  unsigned long rx_phys = dma.phys + RX_RING_PAGE * PAGE;
  unsigned long tx_phys = dma.phys + TX_RING_PAGE * PAGE;
  unsigned long rx_bufs = dma.phys + RX_BUF_PAGE * PAGE;
  unsigned long tx_bufs = dma.phys + TX_BUF_PAGE * PAGE;
  for (unsigned i = 0; i < RX_COUNT; ++i) {
    rx_ring[i].addr = rx_bufs + i * BUF_SIZE;
    rx_ring[i].opts2 = 0;
    rx_ring[i].opts1 = DESC_OWN | (i == RX_COUNT - 1 ? DESC_EOR : 0) | BUF_SIZE;
  }
  for (unsigned i = 0; i < TX_COUNT; ++i) {
    tx_ring[i].addr = tx_bufs + i * BUF_SIZE;
    tx_ring[i].opts2 = 0;
    tx_ring[i].opts1 = i == TX_COUNT - 1 ? DESC_EOR : 0;
  }
  wr32(REG_TNPDS + 4, (unsigned)(tx_phys >> 32));
  wr32(REG_TNPDS, (unsigned)tx_phys);
  wr32(REG_RDSAR + 4, (unsigned)(rx_phys >> 32));
  wr32(REG_RDSAR, (unsigned)rx_phys);
}

static void poll_rx(void) {
  for (;;) {
    volatile struct Desc* d = &rx_ring[rx_next];
    unsigned opts1 = d->opts1;
    if (opts1 & DESC_OWN) {
      return;
    }
    unsigned len = opts1 & RX_LENGTH_MASK;
    if ((opts1 & DESC_FS) && (opts1 & DESC_LS) &&
        (opts1 & RX_ERROR_SUMMARY) == 0 && len >= 14 + FCS_LEN) {
      net_rx(rx_buf(rx_next), len - FCS_LEN);
    }
    d->opts1 = DESC_OWN | (rx_next == RX_COUNT - 1 ? DESC_EOR : 0) | BUF_SIZE;
    rx_next = (rx_next + 1) % RX_COUNT;
  }
}

static int send(const unsigned char* frame, unsigned len) {
  volatile struct Desc* d = &tx_ring[tx_tail];
  if (d->opts1 & DESC_OWN) {
    return 0;
  }
  unsigned char* buf = tx_buf(tx_tail);
  memcpy(buf, frame, len);
  if (len < MIN_FRAME) {
    memset(buf + len, 0, MIN_FRAME - len);
    len = MIN_FRAME;
  }
  d->opts1 = DESC_OWN | DESC_FS | DESC_LS |
             (tx_tail == TX_COUNT - 1 ? DESC_EOR : 0) | len;
  tx_tail = (tx_tail + 1) % TX_COUNT;
  wr8(REG_TXPOLL, TXPOLL_NPQ);
  return 1;
}

static int link_up(void) { return (rd8(REG_PHYSTATUS) & PHYSTATUS_LINK) != 0; }

static int find_memory_bar(void) {
  struct UdrvBarInfo info;
  for (unsigned bar = 0; bar < 6; ++bar) {
    if (bar_info(bar, &info) == 0 && info.type == UDRV_BAR_MEMORY) {
      return bar;
    }
  }
  return -1;
}

int main(void) {
  long id = cfg_read(0, 4);
  if (id < 0) {
    return nic_fail("rtl8168d", "cfg_read", id);
  }
  if ((unsigned)id != 0x816810ec) {
    printf("rtl8168d: unsupported device %x:%x\n", (unsigned)id & 0xffff,
           (unsigned)id >> 16);
    return 1;
  }
  int bar = find_memory_bar();
  if (bar < 0) {
    printf("rtl8168d: no memory BAR\n");
    return 1;
  }
  long err = cfg_write(4, 2, cfg_read(4, 2) | 0x7);
  if (err < 0) {
    return nic_fail("rtl8168d", "cfg_write", err);
  }
  regs = map_bar(bar);
  if ((long)regs < 0) {
    return nic_fail("rtl8168d", "map_bar", (long)regs);
  }
  if (!reset()) {
    printf("rtl8168d: reset timed out\n");
    return 1;
  }
  printf("rtl8168d: XID %x\n", (rd32(REG_TCR) & TCR_XID_MASK) >> 20);
  unsigned char mac[6];
  for (int i = 0; i < 6; ++i) {
    mac[i] = rd8(REG_IDR0 + i);
  }
  err = dma_alloc(DMA_PAGES, &dma);
  if (err < 0) {
    return nic_fail("rtl8168d", "dma_alloc", err);
  }
  wr8(REG_9346CR, CR9346_UNLOCK);
  setup_rings();
  wr16(REG_RMS, BUF_SIZE);
  wr8(REG_MTPS, MTPS_MAX);
  wr16(REG_CPCMD, (rd16(REG_CPCMD) | CPCMD_PCI_DAC) &
                      ~(CPCMD_RX_CHKSUM | CPCMD_RX_VLAN));
  wr8(REG_CR, CR_RE | CR_TE);
  wr32(REG_TCR, TCR_IFG | TCR_MXDMA_UNLIMITED | TCR_AUTO_FIFO);
  wr32(REG_RCR, RCR_ACCEPT_PHYS | RCR_ACCEPT_BROADCAST | RCR_RXFIFO_NOTHRESH |
                    RCR_MXDMA_UNLIMITED);
  wr8(REG_9346CR, CR9346_LOCK);
  wr16(REG_IMR, 0);
  wr16(REG_ISR, 0xffff);
  if (!tally_reset()) {
    printf("rtl8168d: tally reset timed out\n");
  }
  static const struct NicOps ops = {poll_rx, send, link_up};
  return nic_run("rtl8168d", mac, &ops);
}
