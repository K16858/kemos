#pragma once

#include <cstddef>
#include <cstdint>

// Bounded in-kernel byte pipe with one reader end and one writer end. Read
// returns 0 once the writer end is closed and the data is drained. Write
// fails with -EPIPE once the reader end is closed. Task context only;
// blocking calls return -EINTR when the task is killed.
struct Pipe;

// nullptr when out of memory or slots
Pipe* PipeCreate();
// Closes one end; the pipe is freed when both ends are closed.
void PipeCloseReader(Pipe* pipe);
void PipeCloseWriter(Pipe* pipe);
// Waits for at least one byte (or EOF). Returns the count, 0 at EOF or a
// negative errno.
int64_t PipeRead(Pipe* pipe, void* buf, size_t len);
// Writes all len bytes, waiting for room. Returns len or a negative errno.
int64_t PipeWrite(Pipe* pipe, const void* buf, size_t len);
