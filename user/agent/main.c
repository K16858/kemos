#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "config.h"
#include "json.h"
#include "message.h"
#include "provider.h"
#include "tools.h"

#define ROUNDS_MAX 20
#define LINE_MAX 4096
#define SHOW_RESULT_MAX 160

static int confirm(void) {
  char line[16];
  printf("approve? [y/N] ");
  fflush(stdout);
  if (fgets(line, sizeof(line), stdin) == NULL) {
    return 0;
  }
  return line[0] == 'y' || line[0] == 'Y';
}

static void show_result(const char* text) {
  printf("  -> ");
  for (size_t i = 0; text[i] != '\0' && i < SHOW_RESULT_MAX; ++i) {
    putchar(text[i] == '\n' ? ' ' : text[i]);
  }
  printf(strlen(text) > SHOW_RESULT_MAX ? "...\n" : "\n");
}

static void run_call(const Config* cfg, const ToolCall* call, Conversation* conversation) {
  Buf description = {0};
  tool_describe(call, &description);
  printf("[tool] %s\n", description.data);
  buf_free(&description);

  const ToolDef* def = tool_find(call->name);
  Message result = {0};
  result.role = MSG_TOOL;
  result.call_id = strdup(call->id);
  result.name = strdup(call->name);
  if (def != NULL && def->needs_approval && cfg->approval_required && !confirm()) {
    result.text = strdup("error: denied by the user");
    result.is_error = 1;
  } else {
    result.text = tool_run(call, &result.is_error);
  }
  show_result(result.text);
  conversation_push(conversation, result);
}

// ユーザの1発言に答え切るまで、モデルへの送信とツール実行を繰り返す。成功なら0
static int answer(const Config* cfg, Conversation* conversation, const char* text) {
  int mark = conversation->count;
  Message user = {0};
  user.role = MSG_USER;
  user.text = strdup(text);
  conversation_push(conversation, user);
  for (int round = 0; round < ROUNDS_MAX; ++round) {
    Message reply;
    const char* error = provider_chat(cfg, conversation, &reply);
    if (error == NULL && reply.call_count == 0 && (reply.text == NULL || reply.text[0] == '\0')) {
      message_free(&reply);
      error = "empty response";
    }
    if (error != NULL) {
      conversation_truncate(conversation, mark);
      printf("agent: %s\n", error);
      return 1;
    }
    if (reply.text != NULL && reply.text[0] != '\0') {
      printf("%s\n", reply.text);
    }
    if (reply.truncated) {
      printf("agent: the reply was cut off at ai_max_tokens\n");
    }
    const int calls = reply.call_count;
    const ToolCall* call = reply.calls;
    conversation_push(conversation, reply);
    if (calls == 0) {
      return 0;
    }
    for (int i = 0; i < calls; ++i) {
      run_call(cfg, &call[i], conversation);
    }
  }
  conversation_truncate(conversation, mark);
  printf("agent: stopped after %d tool rounds\n", ROUNDS_MAX);
  return 1;
}

static int usage(void) {
  printf("usage: agent [-c config-file] [-p prompt...]\n");
  return 2;
}

int main(int argc, char** argv) {
  const char* config_path = NULL;
  int first_prompt_arg = argc;
  for (int i = 1; i < argc; ++i) {
    if (strcmp(argv[i], "-c") == 0 && i + 1 < argc) {
      config_path = argv[++i];
    } else if (strcmp(argv[i], "-p") == 0 && i + 1 < argc) {
      first_prompt_arg = i + 1;
      break;
    } else {
      return usage();
    }
  }

  Config cfg;
  const char* error = config_load(config_path, &cfg);
  if (error != NULL) {
    printf("agent: %s\n", error);
    return 1;
  }
  if (config_path != NULL) {
    tool_protect(config_path);
  }
  Conversation conversation = {0};

  if (first_prompt_arg < argc) {
    Buf prompt = {0};
    for (int i = first_prompt_arg; i < argc; ++i) {
      if (i > first_prompt_arg) {
        buf_putc(&prompt, ' ');
      }
      buf_puts(&prompt, argv[i]);
    }
    return answer(&cfg, &conversation, prompt.data);
  }

  printf("agent: %s %s, tool approval %s. Type exit to quit.\n", provider_name(cfg.provider),
         cfg.model, cfg.approval_required ? "required" : "off");
  char* line = malloc(LINE_MAX);
  for (;;) {
    printf("you> ");
    fflush(stdout);
    long n = read(0, line, LINE_MAX - 1);
    if (n <= 0) {
      return 0;
    }
    line[n] = '\0';
    line[strcspn(line, "\n")] = '\0';
    if (strcmp(line, "exit") == 0) {
      return 0;
    }
    if (line[0] != '\0') {
      answer(&cfg, &conversation, line);
    }
  }
}
