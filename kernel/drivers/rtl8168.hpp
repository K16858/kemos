#pragma once

// Realtek RTL8111/8168 Gigabit Ethernet driver (polling, C+ descriptors).
// Binds to the first 10ec:8168 device; prints one boot line per init step.
void InitializeRtl8168();
