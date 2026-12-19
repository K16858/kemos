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
