#pragma once

#include <cstddef>

#include "graphics/console.hpp"
#include "proc/process.hpp"
#include "shell/command.hpp"

void InitializeShell(Console* console);
// Lets the shell task run once every boot step has printed its lines. In human
// mode it runs the console shell program.
void ShellStart();
// IRQハンドラから呼べる。シェルタスクを入力待ちから起こす
void ShellWake();
// 1行入力されるまで待つ(タスク文脈)。シェルとユーザプロセスのread(0)が共用する。
// 行が長すぎる場合はfalse
bool ShellReadLine(char* line, size_t max);
// rawモードで1バイト以上読めるまで待つ。killされたら0を返す
size_t ShellReadRaw(char* buf, size_t max);
// 実行中のコマンドの完了後にマシンモードへ入る/出る
void ShellRequestMode(bool machine);
// ユーザプログラムからの1行実行。結果のJSONをbuf(容量cap)へ書き、長さを*lenへ入れる。
// 収まらなければfalse。program_policyが拒否するコマンドはrefusedエラーを返す。lineは書き換えられる
bool ShellRunCaptured(char* line, char* buf, size_t cap, size_t* len);
// Runs the lines of a script file like the console does: blank lines and lines
// starting with '#' are skipped, the first failing line stops it (the error
// names the line number). *lines receives the number of commands that ran.
// Task context; the shell task only (not reentrant).
Status ShellRunScript(const char* path, size_t* lines);
// Runs one built-in command line for the console shell process, text mode.
// With a sink the command's output goes to that fd entry (a file or a pipe)
// and only errors go to the console. Returns whether it succeeded. Lines
// that start a program or a pipeline are not handled here.
bool ShellRunUser(char* line, FdEntry* sink);
// Whether `mode machine` is waiting to be applied. The console shell ends
// itself then.
bool ShellMachineRequested();
