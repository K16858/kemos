#pragma once

#include "usb/xhci.hpp"

// Called once the xHCI driver has configured a bulk-only SCSI interface.
// Registers the disk as block device "usbN" and returns true on success.
bool UsbStorageAttach(XhciBulkDevice* dev);
