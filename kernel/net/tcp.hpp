#pragma once

#include <cstddef>
#include <cstdint>

constexpr int kTcpErrTimeout = -1;
constexpr int kTcpErrReset = -2;
constexpr int kTcpErrNoResource = -3;
constexpr int kTcpErrClosed = -4;
constexpr int kTcpErrUnreachable = -5;
constexpr int kTcpErrBadHandle = -6;
constexpr int kTcpErrNoEntropy = -7;

// Registers the TCP handler with the IP layer.
void InitializeTcp();

// Retransmission and TIME_WAIT timers; called every tick from devpoll.
void TcpPoll();

// Task context only. Active open: waits up to `timeout_ms` for the handshake.
// Returns a handle (>= 0) or a negative kTcpErr*.
int TcpConnect(const uint8_t ip[4], uint16_t port, uint32_t timeout_ms);

// Blocks until all `len` bytes are queued in the send buffer. Returns `len` or
// a negative kTcpErr*.
int TcpSend(int handle, const uint8_t* buf, size_t len);

// Returns bytes received (> 0), 0 once the peer closed and everything was
// read, or a negative kTcpErr* (kTcpErrTimeout when nothing arrived in time).
int TcpRecv(int handle, uint8_t* buf, size_t max, uint32_t timeout_ms);

// Releases the handle; the FIN handshake finishes in the background.
void TcpClose(int handle);

const char* TcpErrorName(int error);
