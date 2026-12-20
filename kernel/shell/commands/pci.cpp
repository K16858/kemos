#include "pci/pci.hpp"
#include "shell/command.hpp"

namespace {

const char* BarKind(const PciBar& bar) {
  if (bar.type == PciBarType::kIo) {
    return "io";
  }
  return bar.is_64bit ? "mem64" : "mem32";
}

Status CmdLspci(const char* args, Output& out) {
  const bool verbose = StrEq(args, "-v");
  if (!verbose && args[0] != '\0') {
    return UsageError();
  }

  out.BeginArray("devices");
  for (int i = 0; i < PciDeviceCount(); ++i) {
    const PciDevice& d = PciDeviceAt(i);
    out.BeginObject();
    out.Uint("segment", d.segment);
    out.Uint("bus", d.bus);
    out.Uint("device", d.device);
    out.Uint("function", d.function);
    out.Hex("vendor", d.vendor_id);
    out.Hex("device_id", d.device_id);
    out.Uint("class", d.class_code);
    out.Uint("subclass", d.subclass);
    out.Uint("prog_if", d.prog_if);
    out.Uint("revision", d.revision);
    if (!verbose) {
      out.EndObject();
      continue;
    }
    out.Uint("header_type", d.header_type);
    out.Uint("irq_line", d.interrupt_line);
    out.Uint("irq_pin", d.interrupt_pin);
    if (d.header_type == 1) {
      out.Uint("secondary_bus", d.secondary_bus);
    }
    out.Uint("msi", d.msi_offset);
    out.Uint("msix", d.msix_offset);
    out.Uint("pcie", d.pcie_offset);
    out.BeginArray("bars");
    for (int b = 0; b < kPciMaxBars; ++b) {
      const PciBar& bar = d.bars[b];
      if (bar.type == PciBarType::kNone) {
        continue;
      }
      out.BeginObject();
      out.Uint("index", b);
      out.Str("type", BarKind(bar));
      out.Bool("prefetchable", bar.prefetchable);
      out.Hex("base", bar.base);
      out.Hex("size", bar.size);
      out.EndObject();
    }
    out.EndArray();
    out.EndObject();
  }
  out.EndArray();
  return Ok();
}

const Command kCommands[] = {
    {"lspci", "list PCI functions (-v: BARs and capabilities)", "lspci [-v]",
     CmdLspci},
};

}  // namespace

const CommandTable kPciCommands = {kCommands,
                                   sizeof(kCommands) / sizeof(kCommands[0])};
