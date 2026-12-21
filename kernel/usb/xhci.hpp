#pragma once

#include <cstdint>

struct XhciInfo {
  uint8_t bus;
  uint8_t device;
  uint8_t function;
  uint16_t version;
  uint8_t max_slots;
  uint8_t max_ports;
  uint8_t context_size;
  uint16_t scratchpads;
  bool addr64;
  bool handoff_timeout;
};

struct XhciPortInfo {
  uint8_t number;
  uint8_t protocol;
  bool powered;
  bool connected;
  bool enabled;
  uint8_t speed;
  uint32_t portsc;
};

struct XhciDeviceInfo {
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
  bool keyboard;
  bool mouse;
  bool storage;
};

// Initializes the first xHCI controller and enumerates the devices attached to
// its root ports. Requires the timer and interrupts. Returns false if there is
// no controller or its initialization failed.
bool InitializeXhci();
// Drains the event ring; delivers HID keyboard reports to the key listener.
void XhciPoll();

bool XhciGetInfo(XhciInfo* info);
XhciPortInfo XhciPortAt(int index);
int XhciDeviceCount();
XhciDeviceInfo XhciDeviceAt(int index);
const char* XhciSpeedName(uint8_t speed);

// A mass storage device's bulk endpoints (the xHCI driver's own device).
struct XhciBulkDevice;

bool XhciAllocDmaPage(uint64_t* phys, void** virt);
// One transfer of `length` bytes held in 4 KiB DMA pages, on the bulk IN or
// OUT endpoint. Blocks for at most `timeout_ms`.
bool XhciBulkTransfer(XhciBulkDevice* dev, bool in, const uint64_t* pages,
                      uint32_t length, uint32_t timeout_ms);
// Bulk-only reset recovery: class reset, then clear any halted endpoint.
bool XhciBulkRecover(XhciBulkDevice* dev);
