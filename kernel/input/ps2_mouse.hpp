#pragma once

// i8042の補助ポートのマウスをストリーミング開始する。IRQ12を割り込み許可前に張る
bool InitializePs2Mouse();
