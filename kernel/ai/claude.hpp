#pragma once

#include <cstddef>
#include <cstdint>

constexpr size_t kClaudeTextMax = 16384;

struct ClaudeReply {
  char text[kClaudeTextMax];  // text blocks of the answer, concatenated
  char stop_reason[32];       // empty when the API sent none
  bool has_usage;
  uint64_t input_tokens;
  uint64_t output_tokens;
  // Set on failure: a human-readable message (never contains the API key).
  char error[320];
  bool api_error;  // the server answered with an error object
};

// Task context only. Sends `prompt` as one user message (non-streaming
// Messages API) using /etc/kemos.conf: ai_model and ai_max_tokens (required),
// anthropic_api_key (required) and ai_endpoint (optional, http://host[:port],
// plain HTTP, for a local mock). Without ai_endpoint the request targets
// api.anthropic.com over TLS, which does not exist yet: it fails with
// "TLS not available". Returns true on success; otherwise reply.error is set.
bool ClaudeAsk(const char* prompt, ClaudeReply& reply);
