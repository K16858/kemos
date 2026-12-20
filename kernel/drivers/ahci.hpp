#pragma once

// Polls for completions. Needs the timer running with interrupts enabled
// (waits are bounded by timer ticks). Registers "sd<a..>" as a block device
// for each ATA disk behind an AHCI controller (up to 8 disks). Returns false
// if no usable disk was found.
bool InitializeAhci();
