#include "interrupt/apic.hpp"
#include "interrupt/interrupt.hpp"
#include "interrupt/ioapic.hpp"
#include "interrupt/timer.hpp"
#include "shell/command.hpp"

namespace {

Status CmdApic(const char* /*args*/, Output& out) {
  const uint32_t lapic_id = LocalApicId();
  const uint32_t lapic_version = LocalApicVersion();
  const uint32_t timer_hz = TimerLapicFrequency();
  out.Text("lapic id=%u version=0x%x\n", lapic_id, lapic_version);
  out.Text("lapic timer %u Hz (div 16), tick %u Hz\n", timer_hz,
           TimerFrequency());
  out.BeginObject("lapic");
  out.Uint("id", lapic_id);
  out.Hex("version", lapic_version);
  out.Uint("timer_hz", timer_hz);
  out.Uint("tick_hz", TimerFrequency());
  out.EndObject();

  out.BeginArray("ioapics");
  for (int i = 0; i < IoApicCount(); ++i) {
    const IoApicDetail d = IoApicGetDetail(i);
    out.Text("ioapic id=%u version=0x%x entries=%u gsi_base=%u\n", d.id,
             d.version, d.max_entries + 1u, d.gsi_base);
    out.BeginObject();
    out.Uint("id", d.id);
    out.Hex("version", d.version);
    out.Uint("entries", d.max_entries + 1u);
    out.Uint("gsi_base", d.gsi_base);
    out.EndObject();
  }
  out.EndArray();

  out.BeginArray("routes");
  for (int i = 0; i < IoApicRouteCount(); ++i) {
    const IoApicRoute& r = IoApicGetRoute(i);
    out.Text("irq %u -> gsi %u -> vector 0x%x %s %s\n", r.irq, r.gsi, r.vector,
             r.active_low ? "active-low" : "active-high",
             r.level_triggered ? "level" : "edge");
    out.BeginObject();
    out.Uint("irq", r.irq);
    out.Uint("gsi", r.gsi);
    out.Hex("vector", r.vector);
    out.Bool("active_low", r.active_low);
    out.Bool("level", r.level_triggered);
    out.EndObject();
  }
  out.EndArray();

  out.BeginArray("vectors");
  for (int v = kDynamicVectorFirst; v <= kDynamicVectorLast; ++v) {
    const DynamicVector& d = DynamicVectorAt(v);
    if (d.handler == nullptr) {
      continue;
    }
    out.Text("vector 0x%x hits %lu\n", v, d.count);
    out.BeginObject();
    out.Hex("vector", v);
    out.Uint("hits", d.count);
    out.EndObject();
  }
  out.EndArray();
  return Ok();
}

const Command kCommands[] = {
    {"apic", "show local APIC, IO APIC and interrupt routing", "apic", CmdApic},
};

}  // namespace

const CommandTable kApicCommands = {kCommands,
                                    sizeof(kCommands) / sizeof(kCommands[0])};
