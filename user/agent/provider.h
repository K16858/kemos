#pragma once

#include "config.h"
#include "message.h"

extern const char kSystemPrompt[];

// 会話を送って次のアシスタントのメッセージをreplyへ受け取る。成功ならNULL、失敗なら理由
const char* provider_chat(const Config* cfg, const Conversation* conversation, Message* reply);
