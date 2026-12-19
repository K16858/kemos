#pragma once

// Polls for completions. Needs the timer running with interrupts enabled
// (waits are bounded by timer ticks). Registers "nvme<N>n1" as a block device
// for each controller (up to 4) with an active namespace. Returns false if no
// usable controller was found.
bool InitializeNvme();
