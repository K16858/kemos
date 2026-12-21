#pragma once

#include <cstdint>

constexpr int kMaxAcpiTables = 64;
constexpr int kMaxCpus = 64;
constexpr int kMaxIoApics = 8;
constexpr int kMaxIntOverrides = 16;
constexpr int kMaxEcamEntries = 8;

struct AcpiTableInfo {
  char signature[5];
  uint64_t address;
  uint32_t length;
};

struct LocalApicInfo {
  uint8_t acpi_id;
  uint8_t apic_id;
  uint32_t flags;
};

struct IoApicInfo {
  uint8_t id;
  uint32_t address;
  uint32_t gsi_base;
};

struct IntOverrideInfo {
  uint8_t bus;
  uint8_t source;
  uint32_t gsi;
  uint16_t flags;
};

struct MadtInfo {
  bool valid;
  uint64_t local_apic_address;
  uint32_t flags;
  int num_cpus;
  LocalApicInfo cpus[kMaxCpus];
  int num_ioapics;
  IoApicInfo ioapics[kMaxIoApics];
  int num_overrides;
  IntOverrideInfo overrides[kMaxIntOverrides];
};

struct EcamInfo {
  uint64_t base;
  uint16_t segment;
  uint8_t start_bus;
  uint8_t end_bus;
};

struct McfgInfo {
  bool valid;
  int num_entries;
  EcamInfo entries[kMaxEcamEntries];
};

struct FadtInfo {
  bool valid;
  uint32_t pm_timer_port;
  uint8_t pm_timer_length;
  bool pm_timer_32bit;
  uint8_t century_register;
  uint32_t flags;
  uint64_t dsdt;
  uint32_t smi_cmd_port;
  uint8_t acpi_enable;
  uint32_t pm1a_cnt_port;
  uint32_t pm1b_cnt_port;
  bool reset_supported;
  uint8_t reset_space;
  uint64_t reset_address;
  uint8_t reset_value;
};

bool InitializeAcpi(uint64_t rsdp_phys);
int AcpiTableCount();
const AcpiTableInfo* AcpiTables();
const void* FindTable(const char* signature);
const MadtInfo& GetMadt();
const McfgInfo& GetMcfg();
const FadtInfo& GetFadt();
