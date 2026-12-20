#include "acpi/acpi.hpp"
#include "shell/command.hpp"

namespace {

Status CmdAcpi(const char* /*args*/, Output& out) {
  const AcpiTableInfo* tables = AcpiTables();
  out.BeginArray("tables");
  for (int i = 0; i < AcpiTableCount(); ++i) {
    out.BeginObject();
    out.Str("signature", tables[i].signature);
    out.Hex("address", tables[i].address);
    out.Uint("length", tables[i].length);
    out.EndObject();
  }
  out.EndArray();

  const MadtInfo& madt = GetMadt();
  if (madt.valid) {
    out.BeginObject("madt");
    out.Hex("lapic", madt.local_apic_address);
    out.BeginArray("cpus");
    for (int i = 0; i < madt.num_cpus; ++i) {
      out.BeginObject();
      out.Uint("acpi_id", madt.cpus[i].acpi_id);
      out.Uint("apic_id", madt.cpus[i].apic_id);
      out.EndObject();
    }
    out.EndArray();
    out.BeginArray("ioapics");
    for (int i = 0; i < madt.num_ioapics; ++i) {
      out.BeginObject();
      out.Uint("id", madt.ioapics[i].id);
      out.Hex("address", madt.ioapics[i].address);
      out.Uint("gsi_base", madt.ioapics[i].gsi_base);
      out.EndObject();
    }
    out.EndArray();
    out.BeginArray("overrides");
    for (int i = 0; i < madt.num_overrides; ++i) {
      out.BeginObject();
      out.Uint("bus", madt.overrides[i].bus);
      out.Uint("irq", madt.overrides[i].source);
      out.Uint("gsi", madt.overrides[i].gsi);
      out.Hex("flags", madt.overrides[i].flags);
      out.EndObject();
    }
    out.EndArray();
    out.EndObject();
  }

  const McfgInfo& mcfg = GetMcfg();
  if (mcfg.valid) {
    out.BeginArray("mcfg");
    for (int i = 0; i < mcfg.num_entries; ++i) {
      out.BeginObject();
      out.Hex("base", mcfg.entries[i].base);
      out.Uint("segment", mcfg.entries[i].segment);
      out.Uint("start_bus", mcfg.entries[i].start_bus);
      out.Uint("end_bus", mcfg.entries[i].end_bus);
      out.EndObject();
    }
    out.EndArray();
  }

  const FadtInfo& fadt = GetFadt();
  if (fadt.valid) {
    out.BeginObject("fadt");
    out.Hex("pm_timer_port", fadt.pm_timer_port);
    out.Uint("pm_timer_length", fadt.pm_timer_length);
    out.Bool("pm_timer_32bit", fadt.pm_timer_32bit);
    out.Uint("century_register", fadt.century_register);
    out.EndObject();
  }
  return Ok();
}

const Command kCommands[] = {
    {"acpi", "list ACPI tables and parsed MADT/MCFG/FADT", "acpi", CmdAcpi},
};

}  // namespace

const CommandTable kAcpiCommands = {kCommands,
                                    sizeof(kCommands) / sizeof(kCommands[0])};
