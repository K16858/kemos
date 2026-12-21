#pragma once

#include <cstddef>
#include <cstdint>

#include "fs/vfs.hpp"
#include "memory/paging.hpp"
#include "task/task.hpp"

struct PciDevice;
struct UserDriver;

constexpr size_t kMaxProcesses = 16;
constexpr int kMaxArgs = 16;
constexpr int kMaxFds = 16;
constexpr int kFirstFileFd = 3;
constexpr int kExitKilled = 137;
// ヒープは固定アドレスから伸び、上限はサイズで決まる
constexpr uint64_t kUserHeapBase = 0x10000000ull;
constexpr uint64_t kUserHeapMax = 64ull * 1024 * 1024;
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

struct ProcessStatus {
  bool exited;
  int exit_code;
  bool faulted;
  uint64_t heartbeat_tick;
};

struct TlsStream;
struct Pipe;

enum class FdKind : uint8_t { kFree, kFile, kTcp, kTls, kPipeRead, kPipeWrite };

struct FdEntry {
  FdKind kind;
  // kFile: VFSのfd、kTcp: TCPのhandle
  int handle;
  TlsStream* tls;
  uint32_t timeout_ms;
  Pipe* pipe;
};

// 起動するプロセスの標準入出力(fd 0, 1)。kFreeならコンソール。成功したspawnは
// これらを引き取り(プロセス終了時に閉じる)、失敗した場合は呼び出し側が閉じる
struct ProcessStdio {
  FdEntry in;
  FdEntry out;
};

struct Process {
  bool in_use;
  bool exited;
  // 終了時にスロットを自動解放する。待つ人がいないバックグラウンド用
  bool detached;
  uint32_t pid;
  // spawnしたプロセス。親が終了するとnullptrになり、子は終了時に自動解放される
  Process* parent;
  int exit_code;
  bool faulted;
  // コンソールをrawモードにしている。終了時に解除する
  bool raw_mode;
  ProcessCapture* capture;
  // 最後にSYS_SVC_HEARTBEATを呼んだ時刻(起動時もここに記録する)
  uint64_t heartbeat_tick;
  // コンソールの run で起動されたエージェントだけがSYS_CONFIG_GETを使える
  bool config_access;
  // コンソールのシェル。SYS_KCMDを使え、agentを起動できる
  bool console_shell;
  // 割り当てられたPCIデバイスの状態。無ければnullptr
  UserDriver* drv;
  // ユーザfd(3以降)の実体
  FdEntry fds[kMaxFds];
  char cwd[kVfsPathMax];
  AddressSpace* as;
  uint64_t entry;
  uint64_t user_rsp;
  // ヒープ末尾(brk)と、マップ済みページの末尾(ページ境界)
  uint64_t brk;
  uint64_t heap_top;
  WaitQueue waiters;
};

constexpr const char* kAgentProgram = "agent";
constexpr const char* kShellProgram = "ksh";

// ELFイメージからプロセスを作って開始する。parentがあれば出力先(capture)は親のものを引き継ぐ。成功ならpid、失敗なら負のerrnoと*errorに理由
// agentはコンソールのシェル以外のユーザプロセスの文脈からは起動できない(-EACCES)。consoleは人間のコンソールの run からの起動で、agentだけがconfig_accessを、シェルだけがconsole_shellを得る
int ProcessSpawn(const char* name, const uint8_t* elf, size_t len, int argc,
                 const char* const* argv, bool detached, Process* parent,
                 ProcessCapture* capture, const char** error,
                 const PciDevice* grant = nullptr, bool console = false,
                 const ProcessStdio* stdio = nullptr);
// VFS上のELFファイルを読み込んで、ProcessSpawnと同様に開始する
int ProcessSpawnFile(const char* path, int argc, const char* const* argv,
                     bool detached, Process* parent, ProcessCapture* capture,
                     const char** error, const PciDevice* grant = nullptr,
                     bool console = false, const ProcessStdio* stdio = nullptr);
// 終了を待って結果を返し、スロットを解放する。detachedや未知のpidはfalse
// captureを指す全プロセスから外す。以後の出力はコンソールへ出る
void ProcessDetachCapture(const ProcessCapture* capture);
bool ProcessWait(uint32_t pid, ProcessResult* result);
// 待たずに状態を見る。detachedや未知のpidはfalse
bool ProcessPoll(uint32_t pid, ProcessStatus* status);
// 実行中のプロセスの生存を記録する
void ProcessHeartbeat();
// 実行中のプロセス(ユーザタスク)。カーネルタスクならnullptr
Process* ProcessCurrent();
[[noreturn]] void ProcessExit(int exit_code);
// ユーザモードで例外が起きた時、そのプロセスだけを終了させる
[[noreturn]] void ProcessFault(uint64_t vector, uint64_t error_code,
                               uint64_t rip);
// ユーザモードへ戻る直前に呼ぶ。kill要求があればこのプロセスを終了させる
void ProcessKillPoint();
