#pragma once

#include <stddef.h>
#include <stdint.h>

#include "syscall_numbers.h"

static inline long syscall3(long number, long a1, long a2, long a3) {
  long ret;
  __asm__ volatile("syscall"
                   : "=a"(ret)
                   : "a"(number), "D"(a1), "S"(a2), "d"(a3)
                   : "rcx", "r11", "memory");
  return ret;
}

static inline long syscall4(long number, long a1, long a2, long a3, long a4) {
  long ret;
  register long r10 __asm__("r10") = a4;
  __asm__ volatile("syscall"
                   : "=a"(ret)
                   : "a"(number), "D"(a1), "S"(a2), "d"(a3), "r"(r10)
                   : "rcx", "r11", "memory");
  return ret;
}

// KEMOS固有のシステムコール。失敗は-errnoをそのまま返す(標準関数はerrnoを設定して-1を返す)
long sleep_ms(unsigned long ms);
unsigned long uptime_ms(void);
long readdir(int fd, struct UserDirent* entry);
// fdの残りをすべて読み、NUL終端したmalloc済みバッファを返す(*lenは本体の長さ)。失敗はNULL
char* read_all(int fd, size_t* len);
// ディレクトリの全エントリをmalloc済みの配列で返す(*countは件数、0件でも非NULL)。失敗はNULLでerrnoを設定する
struct UserDirent* read_dir_all(const char* path, size_t* count);
long spawn(const char* path, const char* const* argv);
long wait(long pid);
// argv[0]を名前として起動する(/を含めばパス、無ければ/bin/<名前>か組み込みプログラム)。in_fd/out_fdは子のfd 0/1になり(閉じられる)、-1ならコンソール。pidを返す
long spawnx(const char* const* argv, int in_fd, int out_fd, unsigned long flags);
// waitに加えて、例外で死んだなら*faultedを1にする
long waitx(long pid, int* faulted);
// IPv4アドレスは a<<24|b<<16|c<<8|d。timeout_msは接続とそのfdの受信待ちの上限
long dns_resolve(const char* name);
long tcp_connect(unsigned long ip, unsigned port, unsigned long timeout_ms);
long tls_connect(unsigned long ip, unsigned port, const char* host,
                 unsigned long timeout_ms);

// コンソールの run で起動したエージェントだけが使える。値をNUL終端でbufへ書き、長さを返す。ほかは-EACCES
long config_get(const char* key, char* buf, unsigned long cap);

long svc_heartbeat(void);

// 1でコンソールをrawモードにする: read(0)は行編集なしのバイト列(矢印はESC [ A など、Enterは\r、Backspaceは0x7f)を返し、
// 出力はVT100の一部(CSI H/J/K/m/?25h/?25l)を解釈する。プロセス終了で解除される
long term_raw(int on);
// rawモード中に、fd 0がパイプなどに差し替わっていてもコンソールのキー入力を読む。-EINVALはrawモードでない
long term_read(char* buf, unsigned long cap);
// コンソールの大きさ。rows<<16|cols
long term_size(void);
// コンソールの表示をlines行過去へ動かす(負は新しい方へ)。0なら最下部へ戻す
long term_scroll(int lines);
// コードポイントのコンソールでの表示幅(1か2セル)
long cell_width(unsigned long codepoint);

// シェルの1行を実行し、結果のJSONをbuf(cap<=SHELL_BUF_MAX)へ書いて長さを返す。収まらなければ-ERANGE
long shell_run(const char* line, char* buf, unsigned long cap);

// パイプを作る。fds[0]が読み端、fds[1]が書き端のfd
long pipe_open(int fds[2]);

// コンソールのシェル専用。カーネルのコマンド1行を実行し、出力をout_fd(-1ならコンソール)へ書く。成功は0、失敗は1
long kcmd(const char* line, int out_fd);
// コンソールのシェル専用。NAMES_*の一覧(カーネルのコマンド、組み込みプログラム、履歴)のindex番目を返す。終端は-ENOENT
long names(int kind, unsigned long index, char* buf, unsigned long cap);
long history_add(const char* line);
