#pragma once

// ユーザプログラム(AIエージェント)からの実行で拒否するコマンド。拒否の一覧はここだけに置く。
// 拒否ならその理由、許可ならnullptrを返す。argsは--json除去済み
const char* ProgramOriginRefusal(const char* cmd, const char* args);
