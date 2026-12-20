#pragma once

#include "block/block.hpp"
#include "install/install.hpp"

struct SetupResult {
  InstallReport report;
  const BlockDevice* disk;
};

// Interactive installer: asks for keyboard layout, target disk (with a typed
// confirmation), time zone and the optional AI agent keys, then installs and
// offers a reboot. Reads answers with ShellReadLine, so it needs an
// interactive console. Type "quit" at any prompt to cancel. Returns nullptr on
// success, otherwise an error message and its kind. Task context only.
const char* RunSetup(SetupResult* result, ErrorKind* kind);
