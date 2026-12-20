#pragma once

#include "json.h"
#include "message.h"

typedef struct {
  const char* name;
  const char* description;
  // 引数のJSON Schema(JSONオブジェクト)
  const char* schema;
  int needs_approval;
} ToolDef;

extern const ToolDef kTools[];
extern const int kToolCount;

const ToolDef* tool_find(const char* name);
// 承認画面に出す1〜2行(末尾に改行を含まない)
void tool_describe(const ToolCall* call, Buf* out);
// 実行して結果の文章を返す(呼び出し側がfree)。失敗は*is_errorを立てる
char* tool_run(const ToolCall* call, int* is_error);
// 設定ファイルのAPIキーを守るため、このパスの読み書きは拒否する(/etc/kemos.conf はカーネルが拒否する)
void tool_protect(const char* path);
