#include "acpi/power.hpp"

#include <cstdint>

#include "acpi/acpi.hpp"
#include "interrupt/asmfunc.h"
#include "interrupt/timer.hpp"
#include "memory/memory.hpp"
#include "memory/paging.hpp"

namespace {

constexpr uint8_t kSpaceMemory = 0;
constexpr uint8_t kSpaceIo = 1;
constexpr uint16_t kKbdStatusPort = 0x64;
constexpr uint8_t kKbdInputFull = 0x02;
constexpr uint8_t kKbdPulseReset = 0xfe;
constexpr uint16_t kResetControlPort = 0xcf9;
constexpr uint8_t kResetSystem = 0x02;
constexpr uint8_t kResetFull = 0x04;
constexpr uint16_t kSlpEn = 1u << 13;
constexpr uint16_t kSciEn = 1u << 0;
constexpr uint32_t kAcpiEnableWaitMs = 3000;
constexpr uint32_t kAcpiEnablePollMs = 10;
constexpr uint8_t kAmlBytePrefix = 0x0a;
constexpr uint8_t kAmlPackageOp = 0x12;
constexpr uint32_t kSignatureLength = 4;
constexpr uint32_t kHeaderLength = 36;
constexpr uint32_t kPowerOffWaitMs = 1000;

struct SleepType {
  uint8_t a;
  uint8_t b;
};

bool ReadAmlInt(const uint8_t*& p, const uint8_t* end, uint8_t* value) {
  if (p >= end) {
    return false;
  }
  if (*p == kAmlBytePrefix) {
    if (p + 1 >= end) {
      return false;
    }
    *value = p[1];
    p += 2;
    return true;
  }
  if (*p > 1) {
    return false;
  }
  *value = *p++;
  return true;
}

// \_S5 is `Name(_S5, Package(){SLP_TYPa, SLP_TYPb, ...})`
bool FindS5(const uint8_t* aml, uint32_t length, SleepType* type) {
  static const uint8_t kName[kSignatureLength] = {'_', 'S', '5', '_'};
  const uint8_t* end = aml + length;
  for (const uint8_t* p = aml + kHeaderLength; p + kSignatureLength + 2 < end;
       ++p) {
    bool match = true;
    for (uint32_t i = 0; i < kSignatureLength; ++i) {
      match = match && p[i] == kName[i];
    }
    if (!match || p[kSignatureLength] != kAmlPackageOp) {
      continue;
    }
    const uint8_t* q = p + kSignatureLength + 1;
    q += 1 + (*q >> 6);
    ++q;
    if (ReadAmlInt(q, end, &type->a) && ReadAmlInt(q, end, &type->b)) {
      return true;
    }
  }
  return false;
}

bool FindSleepType(SleepType* type) {
  const FadtInfo& fadt = GetFadt();
  if (fadt.dsdt != 0) {
    const uint8_t* dsdt = static_cast<const uint8_t*>(PhysToVirt(fadt.dsdt));
    const uint32_t length = *reinterpret_cast<const uint32_t*>(dsdt + 4);
    if (FindS5(dsdt, length, type)) {
      return true;
    }
  }
  const AcpiTableInfo* tables = AcpiTables();
  for (int i = 0; i < AcpiTableCount(); ++i) {
    const char* sig = tables[i].signature;
    if (sig[0] == 'S' && sig[1] == 'S' && sig[2] == 'D' && sig[3] == 'T' &&
        FindS5(static_cast<const uint8_t*>(PhysToVirt(tables[i].address)),
               tables[i].length, type)) {
      return true;
    }
  }
  return false;
}

const char* EnableAcpi(const FadtInfo& fadt) {
  const uint16_t port = static_cast<uint16_t>(fadt.pm1a_cnt_port);
  if ((IoIn16(port) & kSciEn) != 0) {
    return nullptr;
  }
  if (fadt.smi_cmd_port == 0 || fadt.acpi_enable == 0) {
    return "SCI_EN is clear and the FADT has no ACPI enable command";
  }
  IoOut8(static_cast<uint16_t>(fadt.smi_cmd_port), fadt.acpi_enable);
  for (uint32_t waited = 0; waited < kAcpiEnableWaitMs;
       waited += kAcpiEnablePollMs) {
    if ((IoIn16(port) & kSciEn) != 0) {
      return nullptr;
    }
    SleepMs(kAcpiEnablePollMs);
  }
  return "SCI_EN did not become set after the ACPI enable command";
}

bool ResetViaFadt(const FadtInfo& fadt) {
  if (!fadt.valid || !fadt.reset_supported) {
    return false;
  }
  if (fadt.reset_space == kSpaceIo) {
    IoOut8(static_cast<uint16_t>(fadt.reset_address), fadt.reset_value);
    return true;
  }
  if (fadt.reset_space == kSpaceMemory) {
    volatile uint8_t* reg =
        static_cast<volatile uint8_t*>(MapMmio(fadt.reset_address, 1));
    if (reg == nullptr) {
      return false;
    }
    *reg = fadt.reset_value;
    return true;
  }
  return false;
}

void ResetViaCf9() {
  IoOut8(kResetControlPort, kResetSystem);
  IoOut8(kResetControlPort, kResetSystem | kResetFull);
}

void ResetViaKbc() {
  while ((IoIn8(kKbdStatusPort) & kKbdInputFull) != 0) {
  }
  IoOut8(kKbdStatusPort, kKbdPulseReset);
}

}  // namespace

const char* AcpiReboot() {
  const FadtInfo& fadt = GetFadt();
  if (ResetViaFadt(fadt)) {
    SleepMs(kPowerOffWaitMs);
  }
  ResetViaCf9();
  SleepMs(kPowerOffWaitMs);
  ResetViaKbc();
  SleepMs(kPowerOffWaitMs);
  return "the FADT reset register, port 0xCF9 and the keyboard controller all had no effect";
}

const char* AcpiShutdown() {
  const FadtInfo& fadt = GetFadt();
  if (!fadt.valid || fadt.pm1a_cnt_port == 0) {
    return "no PM1a control block in the FADT";
  }
  SleepType type;
  if (!FindSleepType(&type)) {
    return "\\_S5 not found in the DSDT or SSDTs";
  }
  if (const char* error = EnableAcpi(fadt)) {
    return error;
  }
  IoOut16(static_cast<uint16_t>(fadt.pm1a_cnt_port),
          static_cast<uint16_t>(type.a << 10) | kSlpEn);
  if (fadt.pm1b_cnt_port != 0) {
    IoOut16(static_cast<uint16_t>(fadt.pm1b_cnt_port),
            static_cast<uint16_t>(type.b << 10) | kSlpEn);
  }
  SleepMs(kPowerOffWaitMs);
  return "the S5 request had no effect";
}
