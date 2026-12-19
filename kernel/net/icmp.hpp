#pragma once

#include <cstdint>

enum class PingResult { kReply, kTimeout, kSendFailed };

// Registers the ICMP handler (answers echo requests).
void InitializeIcmp();

// Task context only. Sends one echo request and waits for the matching reply.
// `rtt_ms` has the 10 ms resolution of the timer tick (and the reply is only
// noticed on the next devpoll tick).
PingResult IcmpEcho(const uint8_t dst[4], uint16_t seq, uint32_t timeout_ms,
                    uint32_t* rtt_ms);
