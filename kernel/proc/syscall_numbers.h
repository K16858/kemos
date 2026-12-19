#pragma once

// カーネルとユーザプログラムで共有する。引数は rdi, rsi, rdx, r10, r8, r9、
// 番号は rax、戻り値は rax。失敗は -1
enum SyscallNumber {
  SYS_EXIT = 0,      // exit(code)
  SYS_WRITE = 1,     // write(fd, buf, len): fd 1/2 はコンソール。書いたバイト数を返す
  SYS_READ = 2,      // read(fd, buf, len): fd 0 はコンソールから1行('\n'込み)
  SYS_GETPID = 3,    // getpid()
  SYS_SLEEP_MS = 4,  // sleep_ms(ms)
  SYS_UPTIME_MS = 5  // uptime_ms()
};
