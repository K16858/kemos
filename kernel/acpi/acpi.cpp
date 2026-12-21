#include "acpi/acpi.hpp"

#include "memory/memory.hpp"
#include "shell/printk.hpp"

namespace {

struct __attribute__((packed)) Rsdp {
  char signature[8];
  uint8_t checksum;
  char oem_id[6];
  uint8_t revision;
  uint32_t rsdt_address;
  uint32_t length;
  uint64_t xsdt_address;
  uint8_t extended_checksum;
  uint8_t reserved[3];
};

struct __attribute__((packed)) SdtHeader {
  char signature[4];
  uint32_t length;
  uint8_t revision;
  uint8_t checksum;
  char oem_id[6];
  char oem_table_id[8];
  uint32_t oem_revision;
  uint32_t creator_id;
  uint32_t creator_revision;
};

struct __attribute__((packed)) MadtHeader {
  SdtHeader header;
  uint32_t local_apic_address;
  uint32_t flags;
};

struct __attribute__((packed)) MadtEntryHeader {
  uint8_t type;
  uint8_t length;
};

struct __attribute__((packed)) MadtLocalApic {
  MadtEntryHeader header;
  uint8_t acpi_id;
  uint8_t apic_id;
  uint32_t flags;
};

struct __attribute__((packed)) MadtIoApic {
  MadtEntryHeader header;
  uint8_t id;
  uint8_t reserved;
  uint32_t address;
  uint32_t gsi_base;
};

struct __attribute__((packed)) MadtIntOverride {
  MadtEntryHeader header;
  uint8_t bus;
  uint8_t source;
  uint32_t gsi;
  uint16_t flags;
};

struct __attribute__((packed)) MadtLocalApicOverride {
  MadtEntryHeader header;
  uint16_t reserved;
  uint64_t address;
};

struct __attribute__((packed)) McfgEntry {
  uint64_t base;
  uint16_t segment;
  uint8_t start_bus;
  uint8_t end_bus;
  uint32_t reserved;
};

struct __attribute__((packed)) TableAddress {
  uint64_t value;
};

struct __attribute__((packed)) GenericAddress {
  uint8_t space_id;
  uint8_t bit_width;
  uint8_t bit_offset;
  uint8_t access_size;
  uint64_t address;
};

struct __attribute__((packed)) Fadt {
  SdtHeader header;
  uint32_t firmware_ctrl;
  uint32_t dsdt;
  uint8_t reserved0[4];
  uint32_t smi_cmd;
  uint8_t acpi_enable;
  uint8_t acpi_disable;
  uint8_t reserved8[10];
  uint32_t pm1a_cnt_blk;
  uint32_t pm1b_cnt_blk;
  uint8_t reserved1[4];
  uint32_t pm_tmr_blk;
  uint8_t reserved2[11];
  uint8_t pm_tmr_len;
  uint8_t reserved3[16];
  uint8_t century;
  uint16_t boot_flags;
  uint8_t reserved4;
  uint32_t flags;
  GenericAddress reset_reg;
  uint8_t reset_value;
  uint8_t reserved5[3];
  uint64_t x_firmware_ctrl;
  uint64_t x_dsdt;
  uint8_t reserved6[24];
  GenericAddress x_pm1a_cnt_blk;
  GenericAddress x_pm1b_cnt_blk;
  uint8_t reserved7[12];
  GenericAddress x_pm_tmr_blk;
};

static_assert(sizeof(Rsdp) == 36);
static_assert(sizeof(SdtHeader) == 36);
static_assert(__builtin_offsetof(Fadt, dsdt) == 40);
static_assert(__builtin_offsetof(Fadt, smi_cmd) == 48);
static_assert(__builtin_offsetof(Fadt, pm1a_cnt_blk) == 64);
static_assert(__builtin_offsetof(Fadt, pm_tmr_blk) == 76);
static_assert(__builtin_offsetof(Fadt, pm_tmr_len) == 91);
static_assert(__builtin_offsetof(Fadt, century) == 108);
static_assert(__builtin_offsetof(Fadt, flags) == 112);
static_assert(__builtin_offsetof(Fadt, reset_reg) == 116);
static_assert(__builtin_offsetof(Fadt, reset_value) == 128);
static_assert(__builtin_offsetof(Fadt, x_dsdt) == 140);
static_assert(__builtin_offsetof(Fadt, x_pm1a_cnt_blk) == 172);
static_assert(sizeof(Fadt) == 220);
static_assert(__builtin_offsetof(Fadt, x_pm_tmr_blk) == 208);

constexpr uint8_t kMadtLocalApic = 0;
constexpr uint8_t kMadtIoApic = 1;
constexpr uint8_t kMadtIntOverride = 2;
constexpr uint8_t kMadtLocalApicOverride = 5;
constexpr uint32_t kFadtTmrValExt = 1u << 8;
constexpr uint32_t kFadtResetRegSup = 1u << 10;
constexpr uint8_t kSpaceSystemIo = 1;

AcpiTableInfo g_tables[kMaxAcpiTables];
int g_num_tables = 0;
MadtInfo g_madt{};
McfgInfo g_mcfg{};
FadtInfo g_fadt{};

bool ChecksumOk(const void* data, uint64_t length) {
  const uint8_t* p = static_cast<const uint8_t*>(data);
  uint8_t sum = 0;
  for (uint64_t i = 0; i < length; ++i) {
    sum = static_cast<uint8_t>(sum + p[i]);
  }
  return sum == 0;
}

bool SignatureEq(const char* a, const char* b, int n) {
  for (int i = 0; i < n; ++i) {
    if (a[i] != b[i]) {
      return false;
    }
  }
  return true;
}

const SdtHeader* MapTable(uint64_t addr) {
  const SdtHeader* header = static_cast<const SdtHeader*>(PhysToVirt(addr));
  if (header->length < sizeof(SdtHeader)) {
    return nullptr;
  }
  if (!ChecksumOk(header, header->length)) {
    return nullptr;
  }
  return header;
}

void ParseMadt(const SdtHeader* header) {
  const MadtHeader* madt = reinterpret_cast<const MadtHeader*>(header);
  if (header->length < sizeof(MadtHeader)) {
    return;
  }
  g_madt.valid = true;
  g_madt.local_apic_address = madt->local_apic_address;
  g_madt.flags = madt->flags;

  const uint8_t* p = reinterpret_cast<const uint8_t*>(header);
  const uint8_t* end = p + header->length;
  p += sizeof(MadtHeader);
  while (p + sizeof(MadtEntryHeader) <= end) {
    const MadtEntryHeader* entry = reinterpret_cast<const MadtEntryHeader*>(p);
    if (entry->length < sizeof(MadtEntryHeader) || p + entry->length > end) {
      break;
    }
    switch (entry->type) {
      case kMadtLocalApic: {
        const MadtLocalApic* e = reinterpret_cast<const MadtLocalApic*>(p);
        if (entry->length >= sizeof(MadtLocalApic) && (e->flags & 3) != 0 &&
            g_madt.num_cpus < kMaxCpus) {
          g_madt.cpus[g_madt.num_cpus++] = {e->acpi_id, e->apic_id, e->flags};
        }
        break;
      }
      case kMadtIoApic: {
        const MadtIoApic* e = reinterpret_cast<const MadtIoApic*>(p);
        if (entry->length >= sizeof(MadtIoApic) &&
            g_madt.num_ioapics < kMaxIoApics) {
          g_madt.ioapics[g_madt.num_ioapics++] = {e->id, e->address,
                                                  e->gsi_base};
        }
        break;
      }
      case kMadtIntOverride: {
        const MadtIntOverride* e =
            reinterpret_cast<const MadtIntOverride*>(p);
        if (entry->length >= sizeof(MadtIntOverride) &&
            g_madt.num_overrides < kMaxIntOverrides) {
          g_madt.overrides[g_madt.num_overrides++] = {e->bus, e->source,
                                                      e->gsi, e->flags};
        }
        break;
      }
      case kMadtLocalApicOverride: {
        const MadtLocalApicOverride* e =
            reinterpret_cast<const MadtLocalApicOverride*>(p);
        if (entry->length >= sizeof(MadtLocalApicOverride)) {
          g_madt.local_apic_address = e->address;
        }
        break;
      }
      default:
        break;
    }
    p += entry->length;
  }
}

void ParseMcfg(const SdtHeader* header) {
  g_mcfg.valid = true;
  const uint8_t* p = reinterpret_cast<const uint8_t*>(header) +
                     sizeof(SdtHeader) + 8;
  const uint8_t* end = reinterpret_cast<const uint8_t*>(header) + header->length;
  while (p + sizeof(McfgEntry) <= end && g_mcfg.num_entries < kMaxEcamEntries) {
    const McfgEntry* e = reinterpret_cast<const McfgEntry*>(p);
    g_mcfg.entries[g_mcfg.num_entries++] = {e->base, e->segment, e->start_bus,
                                            e->end_bus};
    p += sizeof(McfgEntry);
  }
}

void ParseFadt(const SdtHeader* header) {
  const Fadt* fadt = reinterpret_cast<const Fadt*>(header);
  if (header->length < __builtin_offsetof(Fadt, flags) + sizeof(uint32_t)) {
    return;
  }
  g_fadt.valid = true;
  g_fadt.pm_timer_port = fadt->pm_tmr_blk;
  g_fadt.pm_timer_length = fadt->pm_tmr_len;
  g_fadt.century_register = fadt->century;
  g_fadt.flags = fadt->flags;
  g_fadt.pm_timer_32bit = (fadt->flags & kFadtTmrValExt) != 0;
  if (header->length >= sizeof(Fadt) &&
      fadt->x_pm_tmr_blk.space_id == kSpaceSystemIo &&
      fadt->x_pm_tmr_blk.address != 0) {
    g_fadt.pm_timer_port = static_cast<uint32_t>(fadt->x_pm_tmr_blk.address);
  }
  g_fadt.dsdt = fadt->dsdt;
  g_fadt.smi_cmd_port = fadt->smi_cmd;
  g_fadt.acpi_enable = fadt->acpi_enable;
  g_fadt.pm1a_cnt_port = fadt->pm1a_cnt_blk;
  g_fadt.pm1b_cnt_port = fadt->pm1b_cnt_blk;
  g_fadt.reset_supported = false;
  if (header->length >= sizeof(Fadt)) {
    if (fadt->x_dsdt != 0) {
      g_fadt.dsdt = fadt->x_dsdt;
    }
    if (fadt->x_pm1a_cnt_blk.space_id == kSpaceSystemIo &&
        fadt->x_pm1a_cnt_blk.address != 0) {
      g_fadt.pm1a_cnt_port = static_cast<uint32_t>(fadt->x_pm1a_cnt_blk.address);
    }
    if (fadt->x_pm1b_cnt_blk.space_id == kSpaceSystemIo &&
        fadt->x_pm1b_cnt_blk.address != 0) {
      g_fadt.pm1b_cnt_port = static_cast<uint32_t>(fadt->x_pm1b_cnt_blk.address);
    }
    g_fadt.reset_supported = (fadt->flags & kFadtResetRegSup) != 0;
    g_fadt.reset_space = fadt->reset_reg.space_id;
    g_fadt.reset_address = fadt->reset_reg.address;
    g_fadt.reset_value = fadt->reset_value;
  }
}

void RegisterTable(const SdtHeader* header, uint64_t addr) {
  if (g_num_tables >= kMaxAcpiTables) {
    return;
  }
  AcpiTableInfo& info = g_tables[g_num_tables++];
  for (int i = 0; i < 4; ++i) {
    info.signature[i] = header->signature[i];
  }
  info.signature[4] = '\0';
  info.address = addr;
  info.length = header->length;

  if (SignatureEq(header->signature, "APIC", 4)) {
    ParseMadt(header);
  } else if (SignatureEq(header->signature, "MCFG", 4)) {
    ParseMcfg(header);
  } else if (SignatureEq(header->signature, "FACP", 4)) {
    ParseFadt(header);
  }
}

}  // namespace

bool InitializeAcpi(uint64_t rsdp_phys) {
  const Rsdp* rsdp = static_cast<const Rsdp*>(PhysToVirt(rsdp_phys));
  if (!SignatureEq(rsdp->signature, "RSD PTR ", 8) ||
      !ChecksumOk(rsdp, 20) || rsdp->revision < 2 ||
      rsdp->length < sizeof(Rsdp) || !ChecksumOk(rsdp, rsdp->length)) {
    printk("acpi: invalid RSDP\n");
    return false;
  }

  const SdtHeader* xsdt = MapTable(rsdp->xsdt_address);
  if (xsdt == nullptr || !SignatureEq(xsdt->signature, "XSDT", 4)) {
    printk("acpi: invalid XSDT\n");
    return false;
  }

  const TableAddress* entries = reinterpret_cast<const TableAddress*>(
      reinterpret_cast<const uint8_t*>(xsdt) + sizeof(SdtHeader));
  const int count = (xsdt->length - sizeof(SdtHeader)) / sizeof(TableAddress);
  for (int i = 0; i < count; ++i) {
    const uint64_t addr = entries[i].value;
    const SdtHeader* header = MapTable(addr);
    if (header == nullptr) {
      printk("acpi: skip invalid table at 0x%lx\n", addr);
      continue;
    }
    RegisterTable(header, addr);
  }
  return true;
}

int AcpiTableCount() {
  return g_num_tables;
}

const AcpiTableInfo* AcpiTables() {
  return g_tables;
}

const void* FindTable(const char* signature) {
  for (int i = 0; i < g_num_tables; ++i) {
    if (SignatureEq(g_tables[i].signature, signature, 4)) {
      return PhysToVirt(g_tables[i].address);
    }
  }
  return nullptr;
}

const MadtInfo& GetMadt() {
  return g_madt;
}

const McfgInfo& GetMcfg() {
  return g_mcfg;
}

const FadtInfo& GetFadt() {
  return g_fadt;
}
