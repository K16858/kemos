#include "usb/xhci.hpp"

#include <cstddef>

#include "cpu/interrupt_guard.hpp"
#include "input/keyboard.hpp"
#include "input/mouse.hpp"
#include "interrupt/timer.hpp"
#include "memory/frame.hpp"
#include "memory/memory.hpp"
#include "memory/paging.hpp"
#include "pci/pci.hpp"
#include "shell/printk.hpp"
#include "usb/usb_storage.hpp"

namespace {

constexpr int kRingSize = 256;
constexpr int kMaxDevices = 8;
constexpr int kMaxPorts = 64;
constexpr uint32_t kCtlBufSize = 2048;
constexpr uint32_t kHidBufOffset = 2048;

// Capability registers
constexpr size_t kCapHcsParams1 = 0x04;
constexpr size_t kCapHcsParams2 = 0x08;
constexpr size_t kCapHccParams1 = 0x10;
constexpr size_t kCapDbOff = 0x14;
constexpr size_t kCapRtsOff = 0x18;

// Operational registers
constexpr size_t kOpUsbCmd = 0x00;
constexpr size_t kOpUsbSts = 0x04;
constexpr size_t kOpPageSize = 0x08;
constexpr size_t kOpCrcr = 0x18;
constexpr size_t kOpDcbaap = 0x30;
constexpr size_t kOpConfig = 0x38;
constexpr size_t kOpPortBase = 0x400;

constexpr uint32_t kCmdRun = 1u << 0;
constexpr uint32_t kCmdReset = 1u << 1;
constexpr uint32_t kStsHalted = 1u << 0;
constexpr uint32_t kStsNotReady = 1u << 11;

// Runtime registers, interrupter 0
constexpr size_t kIntErstSz = 0x28;
constexpr size_t kIntErstBa = 0x30;
constexpr size_t kIntErdp = 0x38;
constexpr uint32_t kErdpBusy = 1u << 3;

// PORTSC
constexpr uint32_t kPortConnected = 1u << 0;
constexpr uint32_t kPortEnabled = 1u << 1;
constexpr uint32_t kPortReset = 1u << 4;
constexpr uint32_t kPortPower = 1u << 9;
constexpr uint32_t kPortResetChange = 1u << 21;
constexpr uint32_t kPortChangeBits = 0x7fu << 17;

// TRB types
constexpr uint32_t kTrbNormal = 1;
constexpr uint32_t kTrbSetup = 2;
constexpr uint32_t kTrbData = 3;
constexpr uint32_t kTrbStatus = 4;
constexpr uint32_t kTrbLink = 6;
constexpr uint32_t kTrbEnableSlot = 9;
constexpr uint32_t kTrbAddressDevice = 11;
constexpr uint32_t kTrbConfigureEndpoint = 12;
constexpr uint32_t kTrbEvaluateContext = 13;
constexpr uint32_t kTrbResetEndpoint = 14;
constexpr uint32_t kTrbSetTrDequeue = 16;
constexpr uint32_t kTrbNoOp = 23;
constexpr uint32_t kTrbTransferEvent = 32;
constexpr uint32_t kTrbCommandCompletion = 33;

constexpr uint32_t kTrbToggleCycle = 1u << 1;
constexpr uint32_t kTrbChain = 1u << 4;
constexpr uint32_t kTrbIoc = 1u << 5;
constexpr uint32_t kTrbIsp = 1u << 2;
constexpr uint32_t kTrbIdt = 1u << 6;
constexpr uint32_t kTrbDirIn = 1u << 16;

constexpr uint32_t kCcSuccess = 1;
constexpr uint32_t kCcShortPacket = 13;
constexpr uint32_t kEpStateMask = 7;
constexpr uint32_t kEpStateHalted = 2;
constexpr uint32_t kMaxTdPackets = 31;

constexpr uint8_t kSpeedFull = 1;
constexpr uint8_t kSpeedLow = 2;
constexpr uint8_t kSpeedHigh = 3;

constexpr uint8_t kDescDevice = 1;
constexpr uint8_t kDescConfig = 2;
constexpr uint8_t kDescInterface = 4;
constexpr uint8_t kDescEndpoint = 5;
constexpr uint8_t kDescSsCompanion = 0x30;
constexpr uint8_t kClassMassStorage = 8;
constexpr uint8_t kSubclassScsi = 6;
constexpr uint8_t kProtocolBulkOnly = 0x50;
constexpr int kBulkIn = 0;
constexpr int kBulkOut = 1;
constexpr uint32_t kEpTypeBulkOut = 2;
constexpr uint32_t kEpTypeBulkIn = 6;

struct Trb {
  volatile uint32_t d[4];
};

struct Ring {
  Trb* trb;
  uint64_t phys;
  uint32_t enq;
  uint32_t pcs;
};

struct BulkEp {
  Ring ring;
  uint8_t dci;
  uint8_t burst;
  uint16_t max_packet;
  volatile bool done;
  volatile uint32_t code;
};

struct Device {
  bool used;
  bool keyboard;
  bool mouse;
  bool storage;
  uint8_t storage_iface;
  BulkEp bulk[2];
  uint8_t slot;
  uint8_t port;
  uint8_t speed;
  uint16_t usb_version;
  uint16_t vendor_id;
  uint16_t product_id;
  uint8_t dev_class;
  uint8_t if_class;
  uint8_t if_subclass;
  uint8_t if_protocol;
  uint8_t config_value;
  uint8_t hid_iface;
  uint8_t hid_dci;
  uint8_t hid_interval;
  uint16_t hid_max_packet;
  uint8_t* out_ctx;
  uint8_t* in_ctx;
  uint64_t in_ctx_phys;
  uint8_t* buf;
  uint64_t buf_phys;
  Ring ep0;
  Ring hid;
  uint8_t prev_report[8];
  volatile bool ctl_done;
  volatile uint32_t ctl_code;
  uint64_t ctl_trb;
};

bool g_present = false;
XhciInfo g_info;
volatile uint8_t* g_cap;
volatile uint8_t* g_op;
volatile uint8_t* g_rt;
volatile uint8_t* g_db;
uint8_t g_port_protocol[kMaxPorts];

uint64_t* g_dcbaa;
Ring g_cmd_ring;
Trb* g_event_ring;
uint64_t g_event_ring_phys;
uint32_t g_event_deq;
uint32_t g_event_ccs;

volatile bool g_cmd_done;
volatile uint32_t g_cmd_code;
volatile uint32_t g_cmd_slot;
uint64_t g_cmd_trb;

Device g_devices[kMaxDevices];

uint32_t Rd32(volatile uint8_t* base, size_t off) {
  return *reinterpret_cast<volatile uint32_t*>(base + off);
}

void Wr32(volatile uint8_t* base, size_t off, uint32_t value) {
  *reinterpret_cast<volatile uint32_t*>(base + off) = value;
}

void Wr64(volatile uint8_t* base, size_t off, uint64_t value) {
  Wr32(base, off, static_cast<uint32_t>(value));
  Wr32(base, off + 4, static_cast<uint32_t>(value >> 32));
}

void Barrier() { __asm__ volatile("" ::: "memory"); }

uint64_t Deadline(uint32_t ms) {
  return TimerGetTicks() + (static_cast<uint64_t>(ms) * TimerFrequency() + 999) / 1000 + 1;
}

bool WaitReg(volatile uint8_t* base, size_t off, uint32_t mask, uint32_t value,
             uint32_t ms) {
  const uint64_t deadline = Deadline(ms);
  while ((Rd32(base, off) & mask) != value) {
    if (TimerGetTicks() > deadline) {
      return false;
    }
    __asm__ volatile("pause");
  }
  return true;
}

void ZeroPage(void* page) {
  volatile uint64_t* p = static_cast<volatile uint64_t*>(page);
  for (size_t i = 0; i < kPageSize / sizeof(uint64_t); ++i) {
    p[i] = 0;
  }
}

// Returns the physical address of a zeroed page, or 0. The page is also
// returned as an HHDM pointer.
uint64_t AllocDma(void** virt) {
  const uint64_t phys = AllocPage();
  if (phys == 0) {
    return 0;
  }
  if (!g_info.addr64 && (phys >> 32) != 0) {
    FreePage(phys);
    return 0;
  }
  void* v = PhysToVirt(phys);
  ZeroPage(v);
  *virt = v;
  return phys;
}

bool RingInit(Ring* ring) {
  void* v;
  ring->phys = AllocDma(&v);
  if (ring->phys == 0) {
    return false;
  }
  ring->trb = static_cast<Trb*>(v);
  ring->enq = 0;
  ring->pcs = 1;
  Trb& link = ring->trb[kRingSize - 1];
  link.d[0] = static_cast<uint32_t>(ring->phys);
  link.d[1] = static_cast<uint32_t>(ring->phys >> 32);
  link.d[3] = (kTrbLink << 10) | kTrbToggleCycle;
  return true;
}

// Returns the physical address of the enqueued TRB. `control` excludes the
// cycle bit.
uint64_t RingPush(Ring* ring, uint64_t param, uint32_t status,
                  uint32_t control) {
  Trb& t = ring->trb[ring->enq];
  const uint64_t phys = ring->phys + ring->enq * sizeof(Trb);
  t.d[0] = static_cast<uint32_t>(param);
  t.d[1] = static_cast<uint32_t>(param >> 32);
  t.d[2] = status;
  Barrier();
  t.d[3] = control | ring->pcs;
  if (++ring->enq == kRingSize - 1) {
    ring->trb[kRingSize - 1].d[3] = (kTrbLink << 10) | kTrbToggleCycle |
                                    (control & kTrbChain) | ring->pcs;
    ring->pcs ^= 1;
    ring->enq = 0;
  }
  return phys;
}

void RingDoorbell(uint32_t index, uint32_t target) {
  Barrier();
  Wr32(g_db, index * 4, target);
}

Device* FindDevice(uint32_t slot) {
  for (Device& d : g_devices) {
    if (d.used && d.slot == slot) {
      return &d;
    }
  }
  return nullptr;
}

void HandleReport(Device* d, const volatile uint8_t* report) {
  uint8_t cur[8];
  for (int i = 0; i < 8; ++i) {
    cur[i] = report[i];
  }
  if (cur[2] == 1) {
    return;
  }
  const bool shift = (cur[0] & 0x22) != 0;
  const bool ctrl = (cur[0] & 0x11) != 0;
  for (int i = 2; i < 8; ++i) {
    bool held = false;
    for (int j = 2; j < 8; ++j) {
      held = held || d->prev_report[j] == cur[i];
    }
    if (!held && cur[i] != 0) {
      KeyboardEmitUsage(cur[i], shift, ctrl);
    }
  }
  for (int i = 0; i < 8; ++i) {
    d->prev_report[i] = cur[i];
  }
}

void HandleMouseReport(const volatile uint8_t* report) {
  MouseReport(MouseSource::kUsb, static_cast<int8_t>(report[1]),
              static_cast<int8_t>(report[2]), report[0] & 7);
}

void QueueHidTransfer(Device* d) {
  RingPush(&d->hid, d->buf_phys + kHidBufOffset, 8,
           (kTrbNormal << 10) | kTrbIoc);
  RingDoorbell(d->slot, d->hid_dci);
}

void HandleTransferEvent(const Trb& e) {
  const uint32_t status = e.d[2];
  const uint32_t control = e.d[3];
  const uint32_t code = status >> 24;
  const uint32_t dci = (control >> 16) & 0x1f;
  Device* d = FindDevice(control >> 24);
  if (d == nullptr) {
    return;
  }
  if (dci == 1) {
    const uint64_t trb = e.d[0] | (static_cast<uint64_t>(e.d[1]) << 32);
    if (trb == d->ctl_trb) {
      d->ctl_code = code;
      d->ctl_done = true;
    }
    return;
  }
  if (d->storage) {
    for (BulkEp& ep : d->bulk) {
      if (dci == ep.dci) {
        ep.code = code;
        ep.done = true;
        return;
      }
    }
  }
  if ((d->keyboard || d->mouse) && dci == d->hid_dci) {
    if (code != kCcSuccess && code != kCcShortPacket) {
      printk("xhci: slot %u HID transfer error %u\n", d->slot, code);
      return;
    }
    if (d->keyboard) {
      HandleReport(d, d->buf + kHidBufOffset);
    } else {
      HandleMouseReport(d->buf + kHidBufOffset);
    }
    QueueHidTransfer(d);
  }
}

bool g_processing = false;

void ProcessEvents() {
  {
    InterruptGuard guard;
    if (g_processing) {
      return;
    }
    g_processing = true;
  }
  bool any = false;
  for (;;) {
    const Trb& e = g_event_ring[g_event_deq];
    if ((e.d[3] & 1) != g_event_ccs) {
      break;
    }
    Barrier();
    any = true;
    const uint32_t type = (e.d[3] >> 10) & 0x3f;
    if (type == kTrbCommandCompletion) {
      const uint64_t trb = e.d[0] | (static_cast<uint64_t>(e.d[1]) << 32);
      if (trb == g_cmd_trb) {
        g_cmd_code = e.d[2] >> 24;
        g_cmd_slot = e.d[3] >> 24;
        g_cmd_done = true;
      }
    } else if (type == kTrbTransferEvent) {
      HandleTransferEvent(e);
    }
    if (++g_event_deq == kRingSize) {
      g_event_deq = 0;
      g_event_ccs ^= 1;
    }
  }
  if (any) {
    Wr64(g_rt, kIntErdp,
         (g_event_ring_phys + g_event_deq * sizeof(Trb)) | kErdpBusy);
  }
  g_processing = false;
}

bool WaitFlag(volatile bool* flag, uint32_t ms) {
  const uint64_t deadline = Deadline(ms);
  for (;;) {
    ProcessEvents();
    if (*flag) {
      return true;
    }
    if (TimerGetTicks() > deadline) {
      return false;
    }
    __asm__ volatile("pause");
  }
}

bool RunCommand(uint32_t type, uint64_t param, uint32_t slot, uint32_t* slot_out,
                uint32_t control = 0) {
  g_cmd_done = false;
  g_cmd_trb =
      RingPush(&g_cmd_ring, param, 0, (type << 10) | (slot << 24) | control);
  RingDoorbell(0, 0);
  if (!WaitFlag(&g_cmd_done, 2000)) {
    printk("xhci: command %u timed out\n", type);
    return false;
  }
  if (g_cmd_code != kCcSuccess) {
    printk("xhci: command %u failed, code %u\n", type, g_cmd_code);
    return false;
  }
  if (slot_out != nullptr) {
    *slot_out = g_cmd_slot;
  }
  return true;
}

// Transfers go through d->buf: IN data lands there, OUT data is read from it.
bool ControlTransfer(Device* d, uint8_t request_type, uint8_t request,
                     uint16_t value, uint16_t index, uint16_t length) {
  const bool in = (request_type & 0x80) != 0;
  const uint64_t setup = request_type |
                         (static_cast<uint64_t>(request) << 8) |
                         (static_cast<uint64_t>(value) << 16) |
                         (static_cast<uint64_t>(index) << 32) |
                         (static_cast<uint64_t>(length) << 48);
  const uint32_t transfer_type = length == 0 ? 0 : (in ? 3 : 2);
  RingPush(&d->ep0, setup, 8,
           (kTrbSetup << 10) | kTrbIdt | (transfer_type << 16));
  if (length != 0) {
    RingPush(&d->ep0, d->buf_phys, length,
             (kTrbData << 10) | (in ? kTrbDirIn : 0));
  }
  d->ctl_done = false;
  d->ctl_trb = RingPush(&d->ep0, 0, 0,
                        (kTrbStatus << 10) | kTrbIoc |
                            (length == 0 || !in ? kTrbDirIn : 0));
  RingDoorbell(d->slot, 1);
  if (!WaitFlag(&d->ctl_done, 2000)) {
    printk("xhci: slot %u control transfer timed out\n", d->slot);
    return false;
  }
  if (d->ctl_code != kCcSuccess && d->ctl_code != kCcShortPacket) {
    printk("xhci: slot %u control transfer failed, code %u\n", d->slot,
           d->ctl_code);
    return false;
  }
  return true;
}

bool GetDescriptor(Device* d, uint8_t type, uint8_t index, uint16_t length) {
  return ControlTransfer(d, 0x80, 6, static_cast<uint16_t>(type << 8 | index),
                         0, length);
}

uint32_t ContextSize() { return g_info.context_size; }

uint8_t* CtxAt(uint8_t* base, uint32_t index) {
  return base + index * ContextSize();
}

void WriteCtx(uint8_t* ctx, uint32_t dword, uint32_t value) {
  reinterpret_cast<volatile uint32_t*>(ctx)[dword] = value;
}

uint32_t ReadCtx(const uint8_t* ctx, uint32_t dword) {
  return reinterpret_cast<const volatile uint32_t*>(ctx)[dword];
}

void WriteCtx64(uint8_t* ctx, uint32_t dword, uint64_t value) {
  WriteCtx(ctx, dword, static_cast<uint32_t>(value));
  WriteCtx(ctx, dword + 1, static_cast<uint32_t>(value >> 32));
}

void CopyCtx(uint8_t* dst, const uint8_t* src) {
  for (uint32_t i = 0; i < ContextSize() / 4; ++i) {
    WriteCtx(dst, i, ReadCtx(src, i));
  }
}

uint16_t InitialMaxPacket(uint8_t speed) {
  switch (speed) {
    case kSpeedLow:
    case kSpeedFull:
      return 8;
    case kSpeedHigh:
      return 64;
    default:
      return 512;
  }
}

bool AllocDevice(Device* d, uint8_t slot, uint8_t port, uint8_t speed) {
  void* out;
  void* in;
  void* buf;
  const uint64_t out_phys = AllocDma(&out);
  d->in_ctx_phys = AllocDma(&in);
  d->buf_phys = AllocDma(&buf);
  if (out_phys == 0 || d->in_ctx_phys == 0 || d->buf_phys == 0 ||
      !RingInit(&d->ep0)) {
    return false;
  }
  d->out_ctx = static_cast<uint8_t*>(out);
  d->in_ctx = static_cast<uint8_t*>(in);
  d->buf = static_cast<uint8_t*>(buf);
  d->slot = slot;
  d->port = port;
  d->speed = speed;
  g_dcbaa[slot] = out_phys;
  return true;
}

bool AddressDevice(Device* d) {
  const uint16_t mps = InitialMaxPacket(d->speed);
  WriteCtx(d->in_ctx, 1, 0x3);
  uint8_t* slot_ctx = CtxAt(d->in_ctx, 1);
  WriteCtx(slot_ctx, 0, (static_cast<uint32_t>(d->speed) << 20) | (1u << 27));
  WriteCtx(slot_ctx, 1, static_cast<uint32_t>(d->port) << 16);
  uint8_t* ep0 = CtxAt(d->in_ctx, 2);
  WriteCtx(ep0, 1, (3u << 1) | (4u << 3) | (static_cast<uint32_t>(mps) << 16));
  WriteCtx64(ep0, 2, d->ep0.phys | 1);
  WriteCtx(ep0, 4, 8);
  return RunCommand(kTrbAddressDevice, d->in_ctx_phys, d->slot, nullptr);
}

bool UpdateEp0MaxPacket(Device* d, uint16_t mps) {
  for (uint32_t i = 0; i < 8 * ContextSize() / 4; ++i) {
    WriteCtx(d->in_ctx, i, 0);
  }
  WriteCtx(d->in_ctx, 1, 0x2);
  uint8_t* ep0 = CtxAt(d->in_ctx, 2);
  CopyCtx(ep0, CtxAt(d->out_ctx, 1));
  WriteCtx(ep0, 1, (ReadCtx(ep0, 1) & 0xffffu) | (static_cast<uint32_t>(mps) << 16));
  return RunCommand(kTrbEvaluateContext, d->in_ctx_phys, d->slot, nullptr);
}

bool ConfigureHidEndpoint(Device* d) {
  if (!RingInit(&d->hid)) {
    return false;
  }
  for (uint32_t i = 0; i < 33 * ContextSize() / 4; ++i) {
    WriteCtx(d->in_ctx, i, 0);
  }
  WriteCtx(d->in_ctx, 1, 1u | (1u << d->hid_dci));
  uint8_t* slot_ctx = CtxAt(d->in_ctx, 1);
  CopyCtx(slot_ctx, d->out_ctx);
  WriteCtx(slot_ctx, 0,
           (ReadCtx(slot_ctx, 0) & 0x07ffffffu) |
               (static_cast<uint32_t>(d->hid_dci) << 27));
  uint8_t* ep = CtxAt(d->in_ctx, d->hid_dci + 1);
  WriteCtx(ep, 0, static_cast<uint32_t>(d->hid_interval) << 16);
  WriteCtx(ep, 1,
           (3u << 1) | (7u << 3) | (static_cast<uint32_t>(d->hid_max_packet) << 16));
  WriteCtx64(ep, 2, d->hid.phys | 1);
  WriteCtx(ep, 4, 8u | (static_cast<uint32_t>(d->hid_max_packet) << 16));
  return RunCommand(kTrbConfigureEndpoint, d->in_ctx_phys, d->slot, nullptr);
}

uint8_t EndpointInterval(uint8_t speed, uint8_t b_interval) {
  if (speed >= kSpeedHigh) {
    return b_interval > 0 ? b_interval - 1 : 0;
  }
  uint32_t units = static_cast<uint32_t>(b_interval) * 8;
  uint8_t log = 0;
  while ((units >> (log + 1)) != 0) {
    ++log;
  }
  return log < 3 ? 3 : (log > 10 ? 10 : log);
}

void ParseConfiguration(Device* d, uint16_t total) {
  const uint8_t* p = d->buf;
  uint16_t pos = 0;
  bool in_hid_iface = false;
  bool in_storage_iface = false;
  BulkEp* last_bulk = nullptr;
  bool first_iface = true;
  while (pos + 2 <= total && p[pos] >= 2) {
    const uint8_t len = p[pos];
    const uint8_t type = p[pos + 1];
    if (type == kDescInterface && len >= 9) {
      in_hid_iface = false;
      in_storage_iface = false;
      last_bulk = nullptr;
      if (first_iface) {
        d->if_class = p[pos + 5];
        d->if_subclass = p[pos + 6];
        d->if_protocol = p[pos + 7];
        first_iface = false;
      }
      if (!d->keyboard && !d->mouse && p[pos + 5] == 3 && p[pos + 6] == 1 &&
          (p[pos + 7] == 1 || p[pos + 7] == 2)) {
        d->if_class = 3;
        d->if_subclass = 1;
        d->if_protocol = p[pos + 7];
        d->hid_iface = p[pos + 2];
        in_hid_iface = true;
      }
      if (!d->storage && p[pos + 5] == kClassMassStorage &&
          p[pos + 6] == kSubclassScsi && p[pos + 7] == kProtocolBulkOnly) {
        d->storage_iface = p[pos + 2];
        d->bulk[0].dci = 0;
        d->bulk[1].dci = 0;
        in_storage_iface = true;
      }
    } else if (type == kDescSsCompanion && len >= 3 && last_bulk != nullptr) {
      last_bulk->burst = p[pos + 2];
    } else if (type == kDescEndpoint && len >= 7 && in_storage_iface) {
      const uint8_t address = p[pos + 2];
      if ((p[pos + 3] & 3) == 2) {
        const bool in = (address & 0x80) != 0;
        BulkEp& ep = d->bulk[in ? kBulkIn : kBulkOut];
        ep.dci = static_cast<uint8_t>((address & 0xf) * 2 + (in ? 1 : 0));
        ep.max_packet = static_cast<uint16_t>((p[pos + 4] | (p[pos + 5] << 8)) & 0x7ff);
        last_bulk = &ep;
        d->storage = d->bulk[kBulkIn].dci != 0 && d->bulk[kBulkOut].dci != 0;
      }
    } else if (type == kDescEndpoint && len >= 7 && in_hid_iface) {
      const uint8_t address = p[pos + 2];
      const uint8_t attributes = p[pos + 3];
      if ((address & 0x80) != 0 && (attributes & 3) == 3) {
        d->keyboard = d->if_protocol == 1;
        d->mouse = d->if_protocol == 2;
        d->hid_dci = static_cast<uint8_t>((address & 0xf) * 2 + 1);
        d->hid_max_packet = static_cast<uint16_t>((p[pos + 4] | (p[pos + 5] << 8)) & 0x7ff);
        d->hid_interval = EndpointInterval(d->speed, p[pos + 6]);
        in_hid_iface = false;
      }
    }
    pos = static_cast<uint16_t>(pos + len);
  }
}

bool ConfigureBulkEndpoints(Device* d) {
  const uint8_t last_dci = d->bulk[kBulkIn].dci > d->bulk[kBulkOut].dci
                               ? d->bulk[kBulkIn].dci
                               : d->bulk[kBulkOut].dci;
  for (BulkEp& ep : d->bulk) {
    if (!RingInit(&ep.ring)) {
      return false;
    }
  }
  for (uint32_t i = 0; i < 33 * ContextSize() / 4; ++i) {
    WriteCtx(d->in_ctx, i, 0);
  }
  WriteCtx(d->in_ctx, 1,
           1u | (1u << d->bulk[kBulkIn].dci) | (1u << d->bulk[kBulkOut].dci));
  uint8_t* slot_ctx = CtxAt(d->in_ctx, 1);
  CopyCtx(slot_ctx, d->out_ctx);
  WriteCtx(slot_ctx, 0,
           (ReadCtx(slot_ctx, 0) & 0x07ffffffu) |
               (static_cast<uint32_t>(last_dci) << 27));
  for (int i = 0; i < 2; ++i) {
    const BulkEp& ep = d->bulk[i];
    uint8_t* ctx = CtxAt(d->in_ctx, ep.dci + 1u);
    const uint32_t type = i == kBulkIn ? kEpTypeBulkIn : kEpTypeBulkOut;
    WriteCtx(ctx, 1, (3u << 1) | (type << 3) |
                         (static_cast<uint32_t>(ep.burst) << 8) |
                         (static_cast<uint32_t>(ep.max_packet) << 16));
    WriteCtx64(ctx, 2, ep.ring.phys | 1);
    WriteCtx(ctx, 4, ep.max_packet);
  }
  return RunCommand(kTrbConfigureEndpoint, d->in_ctx_phys, d->slot, nullptr);
}

bool StartStorage(Device* d) {
  if (!ConfigureBulkEndpoints(d) ||
      !ControlTransfer(d, 0x00, 9, d->config_value, 0, 0)) {
    return false;
  }
  return UsbStorageAttach(reinterpret_cast<XhciBulkDevice*>(d));
}

bool StartHid(Device* d) {
  if (!ConfigureHidEndpoint(d)) {
    return false;
  }
  if (!ControlTransfer(d, 0x00, 9, d->config_value, 0, 0) ||
      !ControlTransfer(d, 0x21, 0x0b, 0, d->hid_iface, 0) ||
      !ControlTransfer(d, 0x21, 0x0a, 0, d->hid_iface, 0)) {
    return false;
  }
  QueueHidTransfer(d);
  return true;
}

bool EnumerateDevice(uint8_t port, uint8_t speed) {
  Device* d = nullptr;
  for (Device& candidate : g_devices) {
    if (!candidate.used) {
      d = &candidate;
      break;
    }
  }
  if (d == nullptr) {
    printk("xhci: device table full\n");
    return false;
  }
  uint32_t slot;
  if (!RunCommand(kTrbEnableSlot, 0, 0, &slot)) {
    return false;
  }
  if (!AllocDevice(d, static_cast<uint8_t>(slot), port, speed)) {
    printk("xhci: out of memory for slot %u\n", slot);
    return false;
  }
  d->used = true;
  if (!AddressDevice(d)) {
    return false;
  }

  if (!GetDescriptor(d, kDescDevice, 0, 8)) {
    return false;
  }
  const uint8_t b_max_packet = d->buf[7];
  const uint16_t mps = speed >= 4 ? static_cast<uint16_t>(1u << b_max_packet)
                                  : b_max_packet;
  if (mps != InitialMaxPacket(speed) && !UpdateEp0MaxPacket(d, mps)) {
    return false;
  }
  if (!GetDescriptor(d, kDescDevice, 0, 18)) {
    return false;
  }
  d->usb_version = static_cast<uint16_t>(d->buf[2] | (d->buf[3] << 8));
  d->dev_class = d->buf[4];
  d->vendor_id = static_cast<uint16_t>(d->buf[8] | (d->buf[9] << 8));
  d->product_id = static_cast<uint16_t>(d->buf[10] | (d->buf[11] << 8));

  if (!GetDescriptor(d, kDescConfig, 0, 9)) {
    return false;
  }
  uint16_t total = static_cast<uint16_t>(d->buf[2] | (d->buf[3] << 8));
  d->config_value = d->buf[5];
  if (total > kCtlBufSize) {
    total = kCtlBufSize;
  }
  if (!GetDescriptor(d, kDescConfig, 0, total)) {
    return false;
  }
  ParseConfiguration(d, total);
  if ((d->keyboard || d->mouse) && !StartHid(d)) {
    d->keyboard = false;
    d->mouse = false;
    return false;
  }
  if (d->storage && !StartStorage(d)) {
    d->storage = false;
    return false;
  }
  return true;
}

uint32_t PortReg(int port) {
  return Rd32(g_op, kOpPortBase + (port - 1) * 0x10);
}

void WritePortReg(int port, uint32_t value) {
  Wr32(g_op, kOpPortBase + (port - 1) * 0x10, value);
}

void ScanPort(int port) {
  uint32_t portsc = PortReg(port);
  if ((portsc & kPortConnected) == 0) {
    return;
  }
  WritePortReg(port, kPortPower | kPortChangeBits);
  if (g_port_protocol[port - 1] == 3) {
    if (!WaitReg(g_op, kOpPortBase + (port - 1) * 0x10, kPortEnabled,
                 kPortEnabled, 500)) {
      printk("xhci: port %d: USB3 link did not come up\n", port);
      return;
    }
  } else {
    WritePortReg(port, kPortPower | kPortReset);
    if (!WaitReg(g_op, kOpPortBase + (port - 1) * 0x10, kPortResetChange,
                 kPortResetChange, 500)) {
      printk("xhci: port %d: reset timed out\n", port);
      return;
    }
    WritePortReg(port, kPortPower | kPortChangeBits);
    SleepMs(20);
  }
  portsc = PortReg(port);
  if ((portsc & kPortEnabled) == 0) {
    printk("xhci: port %d: not enabled after reset\n", port);
    return;
  }
  if (!EnumerateDevice(static_cast<uint8_t>(port),
                       static_cast<uint8_t>((portsc >> 10) & 0xf))) {
    printk("xhci: port %d: enumeration failed\n", port);
  }
}

void ParseExtendedCapabilities(uint64_t mmio_size, bool* handoff_timeout) {
  uint32_t off = (Rd32(g_cap, kCapHccParams1) >> 16) * 4;
  while (off != 0 && off + 16 <= mmio_size) {
    const uint32_t header = Rd32(g_cap, off);
    const uint32_t id = header & 0xff;
    if (id == 1) {
      Wr32(g_cap, off, header | (1u << 24));
      if (!WaitReg(g_cap, off, 1u << 16, 0, 1000)) {
        *handoff_timeout = true;
        printk("xhci: BIOS handoff timed out\n");
      }
      const uint32_t ctl = Rd32(g_cap, off + 4);
      Wr32(g_cap, off + 4,
           (ctl & ((3u << 1) | (0xffu << 5) | (7u << 17))) | (7u << 29));
    } else if (id == 2) {
      const uint32_t ports = Rd32(g_cap, off + 8);
      const uint32_t first = ports & 0xff;
      const uint32_t count = (ports >> 8) & 0xff;
      for (uint32_t i = 0; i < count; ++i) {
        const uint32_t index = first - 1 + i;
        if (first != 0 && index < kMaxPorts) {
          g_port_protocol[index] = static_cast<uint8_t>(header >> 24);
        }
      }
    }
    const uint32_t next = (header >> 8) & 0xff;
    if (next == 0) {
      break;
    }
    off += next * 4;
  }
}

}  // namespace

bool InitializeXhci() {
  const PciDevice* pci = PciFindByClass(0x0c, 0x03, 0x30);
  if (pci == nullptr || pci->bars[0].type != PciBarType::kMemory) {
    return false;
  }
  PciClaim(*pci);
  PciEnableMemoryAndBusMaster(*pci);
  void* mmio = MapMmio(pci->bars[0].base, pci->bars[0].size);
  if (mmio == nullptr) {
    printk("xhci: cannot map BAR0\n");
    return false;
  }
  g_cap = static_cast<volatile uint8_t*>(mmio);

  const uint32_t hcs1 = Rd32(g_cap, kCapHcsParams1);
  const uint32_t hcs2 = Rd32(g_cap, kCapHcsParams2);
  const uint32_t hcc1 = Rd32(g_cap, kCapHccParams1);
  g_op = g_cap + (g_cap[0]);
  g_db = g_cap + Rd32(g_cap, kCapDbOff);
  g_rt = g_cap + Rd32(g_cap, kCapRtsOff);

  g_info.bus = pci->bus;
  g_info.device = pci->device;
  g_info.function = pci->function;
  g_info.version = static_cast<uint16_t>(Rd32(g_cap, 0) >> 16);
  g_info.max_slots = static_cast<uint8_t>(hcs1 & 0xff);
  g_info.max_ports = static_cast<uint8_t>(hcs1 >> 24);
  g_info.addr64 = (hcc1 & 1) != 0;
  g_info.context_size = (hcc1 & (1u << 2)) != 0 ? 64 : 32;
  g_info.scratchpads =
      static_cast<uint16_t>(((hcs2 >> 21) & 0x1f) << 5 | ((hcs2 >> 27) & 0x1f));
  g_info.handoff_timeout = false;
  if (g_info.max_ports > kMaxPorts || g_info.scratchpads > 512 ||
      (Rd32(g_op, kOpPageSize) & 1) == 0) {
    printk("xhci: unsupported controller parameters\n");
    return false;
  }

  ParseExtendedCapabilities(pci->bars[0].size, &g_info.handoff_timeout);

  Wr32(g_op, kOpUsbCmd, Rd32(g_op, kOpUsbCmd) & ~kCmdRun);
  if (!WaitReg(g_op, kOpUsbSts, kStsHalted, kStsHalted, 1000)) {
    printk("xhci: controller did not halt\n");
    return false;
  }
  Wr32(g_op, kOpUsbCmd, kCmdReset);
  if (!WaitReg(g_op, kOpUsbCmd, kCmdReset, 0, 1000) ||
      !WaitReg(g_op, kOpUsbSts, kStsNotReady, 0, 1000)) {
    printk("xhci: controller reset timed out\n");
    return false;
  }

  Wr32(g_op, kOpConfig, g_info.max_slots);

  void* v;
  const uint64_t dcbaa_phys = AllocDma(&v);
  if (dcbaa_phys == 0) {
    return false;
  }
  g_dcbaa = static_cast<uint64_t*>(v);
  if (g_info.scratchpads != 0) {
    void* array_virt;
    const uint64_t array_phys = AllocDma(&array_virt);
    if (array_phys == 0) {
      return false;
    }
    for (int i = 0; i < g_info.scratchpads; ++i) {
      void* page;
      const uint64_t phys = AllocDma(&page);
      if (phys == 0) {
        return false;
      }
      static_cast<volatile uint64_t*>(array_virt)[i] = phys;
    }
    g_dcbaa[0] = array_phys;
  }
  Wr64(g_op, kOpDcbaap, dcbaa_phys);

  if (!RingInit(&g_cmd_ring)) {
    return false;
  }
  Wr64(g_op, kOpCrcr, g_cmd_ring.phys | 1);

  g_event_ring_phys = AllocDma(&v);
  void* erst_virt;
  const uint64_t erst_phys = AllocDma(&erst_virt);
  if (g_event_ring_phys == 0 || erst_phys == 0) {
    return false;
  }
  g_event_ring = static_cast<Trb*>(v);
  g_event_deq = 0;
  g_event_ccs = 1;
  volatile uint32_t* erst = static_cast<volatile uint32_t*>(erst_virt);
  erst[0] = static_cast<uint32_t>(g_event_ring_phys);
  erst[1] = static_cast<uint32_t>(g_event_ring_phys >> 32);
  erst[2] = kRingSize;
  Wr32(g_rt, kIntErstSz, 1);
  Wr64(g_rt, kIntErdp, g_event_ring_phys);
  Wr64(g_rt, kIntErstBa, erst_phys);

  Wr32(g_op, kOpUsbCmd, kCmdRun);
  if (!WaitReg(g_op, kOpUsbSts, kStsHalted, 0, 1000)) {
    printk("xhci: controller did not start\n");
    return false;
  }
  g_present = true;

  if (!RunCommand(kTrbNoOp, 0, 0, nullptr)) {
    g_present = false;
    return false;
  }

  bool powered_any = false;
  for (int port = 1; port <= g_info.max_ports; ++port) {
    if ((PortReg(port) & kPortPower) == 0) {
      WritePortReg(port, kPortPower);
      powered_any = true;
    }
  }
  SleepMs(powered_any ? 200 : 100);
  for (int port = 1; port <= g_info.max_ports; ++port) {
    ScanPort(port);
  }
  return true;
}

void XhciPoll() {
  if (g_present) {
    ProcessEvents();
  }
}

bool XhciGetInfo(XhciInfo* info) {
  if (!g_present) {
    return false;
  }
  *info = g_info;
  return true;
}

XhciPortInfo XhciPortAt(int index) {
  const int port = index + 1;
  const uint32_t portsc = PortReg(port);
  XhciPortInfo info;
  info.number = static_cast<uint8_t>(port);
  info.protocol = g_port_protocol[index] == 3 ? 3 : 2;
  info.powered = (portsc & kPortPower) != 0;
  info.connected = (portsc & kPortConnected) != 0;
  info.enabled = (portsc & kPortEnabled) != 0;
  info.speed = static_cast<uint8_t>((portsc >> 10) & 0xf);
  info.portsc = portsc;
  return info;
}

int XhciDeviceCount() {
  int n = 0;
  for (const Device& d : g_devices) {
    n += d.used ? 1 : 0;
  }
  return n;
}

XhciDeviceInfo XhciDeviceAt(int index) {
  for (const Device& d : g_devices) {
    if (d.used && index-- == 0) {
      XhciDeviceInfo info;
      info.slot = d.slot;
      info.port = d.port;
      info.speed = d.speed;
      info.usb_version = d.usb_version;
      info.vendor_id = d.vendor_id;
      info.product_id = d.product_id;
      info.dev_class = d.dev_class;
      info.if_class = d.if_class;
      info.if_subclass = d.if_subclass;
      info.if_protocol = d.if_protocol;
      info.keyboard = d.keyboard;
      info.mouse = d.mouse;
      info.storage = d.storage;
      return info;
    }
  }
  return XhciDeviceInfo{};
}

const char* XhciSpeedName(uint8_t speed) {
  switch (speed) {
    case 1:
      return "full";
    case 2:
      return "low";
    case 3:
      return "high";
    case 4:
      return "super";
    case 5:
      return "super+";
    default:
      return "none";
  }
}

bool XhciAllocDmaPage(uint64_t* phys, void** virt) {
  *phys = AllocDma(virt);
  return *phys != 0;
}

bool XhciBulkTransfer(XhciBulkDevice* dev, bool in, const uint64_t* pages,
                      uint32_t length, uint32_t timeout_ms) {
  Device* d = reinterpret_cast<Device*>(dev);
  BulkEp& ep = d->bulk[in ? kBulkIn : kBulkOut];
  ep.done = false;
  for (uint32_t left = length, i = 0; left != 0; ++i) {
    const uint32_t chunk = left < kPageSize ? left : kPageSize;
    left -= chunk;
    uint32_t packets = (left + ep.max_packet - 1) / ep.max_packet;
    if (packets > kMaxTdPackets) {
      packets = kMaxTdPackets;
    }
    RingPush(&ep.ring, pages[i], chunk | (packets << 17),
             (kTrbNormal << 10) | (in ? kTrbIsp : 0) |
                 (left != 0 ? kTrbChain : kTrbIoc));
  }
  RingDoorbell(d->slot, ep.dci);
  if (!WaitFlag(&ep.done, timeout_ms)) {
    printk("xhci: slot %u bulk transfer timed out\n", d->slot);
    return false;
  }
  if (ep.code != kCcSuccess && ep.code != kCcShortPacket) {
    printk("xhci: slot %u bulk transfer failed, code %u\n", d->slot, ep.code);
    return false;
  }
  return true;
}

bool XhciBulkRecover(XhciBulkDevice* dev) {
  Device* d = reinterpret_cast<Device*>(dev);
  if (!ControlTransfer(d, 0x21, 0xff, 0, d->storage_iface, 0)) {
    return false;
  }
  for (BulkEp& ep : d->bulk) {
    const uint32_t dci_field = static_cast<uint32_t>(ep.dci) << 16;
    const uint8_t* ctx = CtxAt(d->out_ctx, ep.dci + 1u);
    if ((ReadCtx(ctx, 0) & kEpStateMask) == kEpStateHalted) {
      const uint64_t dequeue = ep.ring.phys + ep.ring.enq * sizeof(Trb);
      if (!RunCommand(kTrbResetEndpoint, 0, d->slot, nullptr, dci_field) ||
          !RunCommand(kTrbSetTrDequeue, dequeue | ep.ring.pcs, d->slot, nullptr,
                      dci_field)) {
        return false;
      }
    }
    const uint16_t address = static_cast<uint16_t>(
        ep.dci / 2 | ((ep.dci & 1) != 0 ? 0x80 : 0));
    if (!ControlTransfer(d, 0x02, 1, 0, address, 0)) {
      return false;
    }
  }
  return true;
}
