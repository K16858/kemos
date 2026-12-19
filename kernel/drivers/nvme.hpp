#pragma once

// Polls for completions. Needs the timer running with interrupts enabled
// (waits are bounded by timer ticks). Registers "nvme0n1" as a block device
// when a controller with an active namespace is found. Returns false if no
// usable controller was found.
bool InitializeNvme();
