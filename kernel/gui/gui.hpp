#pragma once

// 画面をGUIへ切り替える。シェルの出力と入力は端末ウィンドウへ移る
bool GuiStart();
// タスク文脈から呼ぶ。テキストコンソールへ戻る
void GuiStop();
bool GuiRunning();
int GuiWindowCount();
// 描画や入力が来たことをGUIタスクへ知らせる。IRQ文脈から呼べる
void GuiWake();
