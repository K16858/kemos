#include "shell/command.hpp"
#include "usb/xhci.hpp"

namespace {

Status CmdUsb(const char* args, Output& out) {
  if (args[0] != '\0') {
    return UsageError();
  }
  XhciInfo info;
  if (!XhciGetInfo(&info)) {
    return Failure("no xHCI controller", ErrorKind::kNoDevice);
  }

  out.Text("xHCI %02x:%02x.%u version %x.%02x slots %u ports %u ctx %u scratch %u%s\n",
           info.bus, info.device, info.function, info.version >> 8,
           info.version & 0xff, info.max_slots, info.max_ports,
           info.context_size, info.scratchpads,
           info.handoff_timeout ? " (BIOS handoff timed out)" : "");
  out.BeginObject("controller");
  out.Uint("bus", info.bus);
  out.Uint("device", info.device);
  out.Uint("function", info.function);
  out.Hex("version", info.version);
  out.Uint("max_slots", info.max_slots);
  out.Uint("max_ports", info.max_ports);
  out.Uint("context_size", info.context_size);
  out.Uint("scratchpads", info.scratchpads);
  out.Bool("addr64", info.addr64);
  out.Bool("handoff_timeout", info.handoff_timeout);
  out.EndObject();

  out.BeginArray("ports");
  for (int i = 0; i < info.max_ports; ++i) {
    const XhciPortInfo p = XhciPortAt(i);
    out.Text("port %2u usb%u %s%s%s %s portsc=%08x\n", p.number, p.protocol,
             p.powered ? "powered " : "off ", p.connected ? "connected " : "",
             p.enabled ? "enabled" : "", p.connected ? XhciSpeedName(p.speed) : "",
             p.portsc);
    out.BeginObject();
    out.Uint("port", p.number);
    out.Uint("usb", p.protocol);
    out.Bool("powered", p.powered);
    out.Bool("connected", p.connected);
    out.Bool("enabled", p.enabled);
    out.Str("speed", p.connected ? XhciSpeedName(p.speed) : "none");
    out.Hex("portsc", p.portsc);
    out.EndObject();
  }
  out.EndArray();

  out.BeginArray("devices");
  for (int i = 0; i < XhciDeviceCount(); ++i) {
    const XhciDeviceInfo d = XhciDeviceAt(i);
    out.Text("dev slot %u port %u %s usb %x.%02x %04x:%04x class %02x if %02x.%02x.%02x%s%s\n",
             d.slot, d.port, XhciSpeedName(d.speed), d.usb_version >> 8,
             d.usb_version & 0xff, d.vendor_id, d.product_id, d.dev_class,
             d.if_class, d.if_subclass, d.if_protocol,
             d.keyboard ? " keyboard" : "", d.mouse ? " mouse" : "");
    out.BeginObject();
    out.Uint("slot", d.slot);
    out.Uint("port", d.port);
    out.Str("speed", XhciSpeedName(d.speed));
    out.Hex("usb_version", d.usb_version);
    out.Hex("vendor", d.vendor_id);
    out.Hex("product", d.product_id);
    out.Uint("class", d.dev_class);
    out.Uint("if_class", d.if_class);
    out.Uint("if_subclass", d.if_subclass);
    out.Uint("if_protocol", d.if_protocol);
    out.Bool("keyboard", d.keyboard);
    out.Bool("mouse", d.mouse);
    out.EndObject();
  }
  out.EndArray();
  return Ok();
}

const Command kCommands[] = {
    {"usb", "show xHCI controller, ports and USB devices", "usb", CmdUsb},
};

}  // namespace

const CommandTable kUsbCommands = {kCommands,
                                   sizeof(kCommands) / sizeof(kCommands[0])};
