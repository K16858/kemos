#include "ai/claude.hpp"
#include "shell/command.hpp"

namespace {

ClaudeReply g_reply;

Status CmdAi(const char* args, Output& out) {
  if (args[0] == '\0') {
    return UsageError();
  }
  if (!ClaudeAsk(args, g_reply)) {
    return Failure(g_reply.error);
  }
  out.Text("%s\n", g_reply.text);
  out.Text("[stop_reason %s", g_reply.stop_reason);
  if (g_reply.has_usage) {
    out.Text(", tokens in %lu out %lu", g_reply.input_tokens,
             g_reply.output_tokens);
  }
  out.Text("]\n");
  out.Str("text", g_reply.text);
  out.Str("stop_reason", g_reply.stop_reason);
  if (g_reply.has_usage) {
    out.BeginObject("usage");
    out.Uint("input_tokens", g_reply.input_tokens);
    out.Uint("output_tokens", g_reply.output_tokens);
    out.EndObject();
  }
  return Ok();
}

const Command kCommands[] = {
    {"ai", "ask Claude (Messages API, config in /etc/kemos.conf)", "ai <prompt>",
     CmdAi},
};

}  // namespace

const CommandTable kAiCommands = {kCommands,
                                  sizeof(kCommands) / sizeof(kCommands[0])};
