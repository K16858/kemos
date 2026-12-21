#pragma once

#include <stdint.h>

// カーネルとユーザプログラムで共有する。引数は rdi, rsi, rdx, r10, r8, r9、
// 番号は rax、戻り値は rax。失敗は -E*(下のErrno)
enum SyscallNumber {
  SYS_EXIT = 0,      // exit(code)
  SYS_WRITE = 1,     // write(fd, buf, len): fd 1/2 はコンソール、3以降はファイルまたはソケット。書いたバイト数を返す
  SYS_READ = 2,      // read(fd, buf, len): fd 0 はコンソールから1行('\n'込み。rawモードでは読めたバイト列)、3以降はファイルまたはソケット(読めるまで待つ。タイムアウトは-ETIMEDOUT)。読んだバイト数を返す(0はEOF)
  SYS_GETPID = 3,    // getpid()
  SYS_SLEEP_MS = 4,  // sleep_ms(ms)
  SYS_UPTIME_MS = 5, // uptime_ms()
  SYS_OPEN = 6,      // open(path, flags): OPEN_* の組み合わせ。fd(3以降)を返す。ディレクトリはOPEN_READのみ
  SYS_CLOSE = 7,     // close(fd)
  SYS_LSEEK = 8,     // lseek(fd, offset, whence): whenceはSEEK_*。移動後の位置を返す
  SYS_STAT = 9,      // stat(path, UserStat*)
  SYS_READDIR = 10,  // readdir(fd, UserDirent*): ディレクトリfdから1件。1=取得 0=終端
  SYS_MKDIR = 11,    // mkdir(path)
  SYS_UNLINK = 12,   // unlink(path): ファイルまたは空ディレクトリ
  SYS_SPAWN = 13,    // spawn(path, argv): argvはNULL終端。pidを返す
  SYS_WAIT = 14,     // wait(pid): 終了コードを返す
  SYS_DNS_RESOLVE = 15,  // dns_resolve(name): IPv4アドレスをa<<24|b<<16|c<<8|d で返す
  SYS_TCP_CONNECT = 16,  // tcp_connect(ip, port, timeout_ms): fd(3以降)を返す。timeout_msは接続とそのfdの受信待ちの上限(0は不可)
  SYS_TLS_CONNECT = 17,  // tls_connect(ip, port, host, timeout_ms): TLS 1.2。証明書をhostに対して検証し、fdを返す。受信タイムアウトでfdは使えなくなる
  SYS_SHELL = 70,        // shell(line, buf, cap): シェルの1行を実行し、結果のJSONをbufへ書いて長さを返す。一部コマンドは拒否される(JSONのcode=refused)。収まらなければ-ERANGE、capの上限は SHELL_BUF_MAX
  SYS_CONFIG_GET = 90,   // config_get(key, buf, cap): /etc/kemos.conf の値をNUL終端でbufへ書き、長さを返す。コンソールの run で起動したエージェントだけが使え、他は-EACCES。無いキーは-ENOENT、収まらなければ-ERANGE
  SYS_TERM_RAW = 100,    // term_raw(on): 1でrawモード(fd 0の読みが行編集なしのバイト列になり、出力はログに出さない)。プロセス終了で解除される
  SYS_TERM_SIZE = 101,   // term_size(): rows<<16 | cols
  SYS_CELL_WIDTH = 140,  // cell_width(codepoint): コンソールでの表示幅(1か2セル)
  SYS_TERM_READ = 120,   // term_read(buf, cap): rawモード中、fd 0の差し替え(パイプなど)に関係なくコンソールのキー入力を読む。rawモードでなければ-EINVAL
  SYS_SVC_HEARTBEAT = 50, // svc_heartbeat(): サービスマネージャへ生存を知らせる
  SYS_BRK = 60,          // brk(addr): ヒープ末尾をaddrへ動かして新しい末尾を返す。0なら現在の末尾を返すだけ。範囲外やメモリ不足は-ENOMEM
  SYS_CHDIR = 110,       // chdir(path): 作業ディレクトリを移す。相対パスはこの作業ディレクトリからの相対で解決される。spawnした子へ引き継がれる
  SYS_GETCWD = 111,      // getcwd(buf, cap): 作業ディレクトリをNUL終端でbufへ書き、長さを返す。収まらなければ-ERANGE
  SYS_PIPE = 150,        // pipe(int fds[2]): fds[0]が読み端、fds[1]が書き端のfd(3以降)
  SYS_SPAWNX = 151,      // spawnx(argv, in_fd, out_fd, flags): argv[0]を名前として(/を含めばパス、無ければ/bin/<名前>か組み込みプログラム)起動し、pidを返す。in_fd/out_fdは自分のfdで、子のfd 0/1になる(自分のfdは閉じられる)。-1ならコンソール。flagsはSPAWN_*
  SYS_KCMD = 152,        // kcmd(line, out_fd): カーネルのコマンド1行を実行する。出力はout_fd(ファイルかパイプの書き端、-1ならコンソール)へテキストで書く。成功は0、失敗は1(理由はコンソールへ出る)。コンソールのシェルだけが使え、他は-EACCES
  SYS_NAMES = 153,       // names(kind, index, buf, cap): NAMES_*の一覧のindex番目をNUL終端でbufへ書き、長さを返す。終端は-ENOENT。コンソールのシェルだけが使え、他は-EACCES
  SYS_HISTORY_ADD = 154, // history_add(line): コンソールの履歴へ1行足す。コンソールのシェルだけが使え、他は-EACCES
  SYS_TERM_SCROLL = 156, // term_scroll(lines): コンソールの表示を過去へlines行(負は新しい方へ)動かす。0なら最下部へ戻す
  SYS_WAITX = 155,       // waitx(pid, faulted): 終了を待って終了コードを返し、例外で死んだなら*faultedを1にする
  SYS_TIME = 61          // time(): UNIX秒
};

enum { SHELL_LINE_MAX = 4096, SHELL_BUF_MAX = 256 * 1024 };

enum { SPAWN_BACKGROUND = 1 };

enum { NAMES_COMMANDS = 0, NAMES_PROGRAMS = 1, NAMES_HISTORY = 2 };

enum { SEEK_SET = 0, SEEK_CUR = 1, SEEK_END = 2 };

enum Errno {
  EPERM = 1,
  ENOENT = 2,
  EINTR = 4,
  EIO = 5,
  EBADF = 9,
  ECHILD = 10,
  EAGAIN = 11,
  ENOMEM = 12,
  EACCES = 13,
  EFAULT = 14,
  EBUSY = 16,
  EEXIST = 17,
  EXDEV = 18,
  ENOTDIR = 20,
  EISDIR = 21,
  EINVAL = 22,
  EMFILE = 24,
  ENOSPC = 28,
  EPIPE = 32,
  EDOM = 33,
  ERANGE = 34,
  ENOSYS = 38,
  ENOTEMPTY = 39,
  EPROTO = 71,
  ENETUNREACH = 101,
  ECONNRESET = 104,
  ETIMEDOUT = 110,
  EHOSTUNREACH = 113
};

// VfsOpenのフラグと同じ値
enum {
  OPEN_READ = 1,
  OPEN_WRITE = 2,
  OPEN_CREATE = 4,
  OPEN_TRUNC = 8,
  OPEN_APPEND = 16
};

struct UserStat {
  uint32_t size;
  uint32_t is_dir;
};

struct UserDirent {
  char name[256];
  uint32_t size;
  uint32_t is_dir;
};
