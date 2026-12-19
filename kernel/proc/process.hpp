#pragma once

#include <cstddef>
#include <cstdint>

#include "memory/paging.hpp"
#include "task/task.hpp"

constexpr size_t kMaxProcesses = 16;
constexpr int kMaxArgs = 16;
constexpr int kMaxFds = 16;
constexpr int kFirstFileFd = 3;
constexpr int kExitKilled = 137;
// ユーザ例外で死んだプロセスの終了コードは 128 + 例外ベクタ番号

// 出力をコンソールへ出さず溜める先(--jsonでrunの出力を1つの文書に収めるため)
struct ProcessCapture {
  char* buf;
  size_t cap;
  size_t len;
  bool truncated;
};

struct ProcessResult {
  int exit_code;
  bool faulted;
};

struct Process {
  bool in_use;
  bool exited;
  // 終了時にスロットを自動解放する。待つ人がいないバックグラウンド用
  bool detached;
  uint32_t pid;
  int exit_code;
  bool faulted;
  ProcessCapture* capture;
  // ユーザfd(3以降)に対応するVFSのfd。未使用は-1
  int files[kMaxFds];
  AddressSpace* as;
  uint64_t entry;
  uint64_t user_rsp;
  WaitQueue waiters;
};

// ELFイメージからプロセスを作って開始する。成功ならpid、失敗なら-1と*errorに理由
int ProcessSpawn(const char* name, const uint8_t* elf, size_t len, int argc,
                 const char* const* argv, bool detached, ProcessCapture* capture,
                 const char** error);
// VFS上のELFファイルを読み込んで、ProcessSpawnと同様に開始する
int ProcessSpawnFile(const char* path, int argc, const char* const* argv,
                     bool detached, ProcessCapture* capture, const char** error);
// 終了を待って結果を返し、スロットを解放する。detachedや未知のpidはfalse
bool ProcessWait(uint32_t pid, ProcessResult* result);
// TaskKillで殺されたプロセスのファイルを閉じる。タスク文脈から呼ぶ
void ProcessReapFiles();
// 実行中のプロセス(ユーザタスク)。カーネルタスクならnullptr
Process* ProcessCurrent();
[[noreturn]] void ProcessExit(int exit_code);
// ユーザモードで例外が起きた時、そのプロセスだけを終了させる
[[noreturn]] void ProcessFault(uint64_t vector, uint64_t error_code,
                               uint64_t rip);
// TaskKillから、ユーザプロセスのタスクを強制終了する時に呼ぶ
void ProcessOnKill(Task* task);
