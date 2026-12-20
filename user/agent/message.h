#pragma once

typedef struct {
  char* id;
  char* name;
  // 引数のJSONオブジェクト(常に正しいJSON)。元が壊れていたら"{}"でbad_argsを立てる
  char* args;
  int bad_args;
  // Geminiのthought signature。無ければNULL
  char* signature;
} ToolCall;

typedef enum { MSG_USER, MSG_ASSISTANT, MSG_TOOL } MessageRole;

// MSG_USER: text / MSG_ASSISTANT: text + calls / MSG_TOOL: text(結果) + call_id + name + is_error
typedef struct {
  MessageRole role;
  char* text;
  ToolCall* calls;
  int call_count;
  char* call_id;
  char* name;
  int is_error;
  // MSG_ASSISTANT: 出力上限で打ち切られた
  int truncated;
} Message;

typedef struct {
  Message* items;
  int count;
  int cap;
} Conversation;

void message_free(Message* m);
void conversation_push(Conversation* c, Message m);
// 先頭count件だけ残す
void conversation_truncate(Conversation* c, int count);
