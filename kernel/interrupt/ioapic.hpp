#pragma once

#include <cstdint>

#include "acpi/acpi.hpp"

constexpr int kMaxIoApicRoutes = 16;

struct IoApicDetail {
  uint8_t id;
  uint8_t version;
  uint8_t max_entries;
  uint32_t gsi_base;
};

struct IoApicRoute {
  uint8_t irq;
  uint32_t gsi;
  uint8_t vector;
  bool active_low;
  bool level_triggered;
};

bool InitializeIoApic();
bool IoApicRouteIsaIrq(uint8_t irq, uint8_t vector);
int IoApicCount();
IoApicDetail IoApicGetDetail(int index);
int IoApicRouteCount();
const IoApicRoute& IoApicGetRoute(int index);
