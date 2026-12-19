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
    out.Text("%02x:%02x.%u %04x:%04x class %02x.%02x.%02x rev %02x\n", d.bus,
             d.device, d.function, d.vendor_id, d.device_id, d.class_code,
             d.subclass, d.prog_if, d.revision);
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
    out.Uint("header_type", d.header_type);
    out.Uint("irq_line", d.interrupt_line);
    out.Uint("irq_pin", d.interrupt_pin);
    if (d.header_type == 1) {
      out.Uint("secondary_bus", d.secondary_bus);
    }
    out.Uint("msi", d.msi_offset);
    out.Uint("msix", d.msix_offset);
    out.Uint("pcie", d.pcie_offset);
    if (verbose) {
      out.Text("  irq line=%u pin=%u hdr=%u\n", d.interrupt_line,
               d.interrupt_pin, d.header_type);
      out.Text("  cap msi=0x%x msix=0x%x pcie=0x%x\n", d.msi_offset,
               d.msix_offset, d.pcie_offset);
    }
    out.BeginArray("bars");
    for (int b = 0; b < kPciMaxBars; ++b) {
      const PciBar& bar = d.bars[b];
      if (bar.type == PciBarType::kNone) {
        continue;
      }
      if (verbose) {
        out.Text("  bar%d %s%s base=0x%lx size=0x%lx\n", b, BarKind(bar),
                 bar.prefetchable ? " pf" : "", bar.base, bar.size);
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
