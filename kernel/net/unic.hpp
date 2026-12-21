#pragma once

#include <cstddef>
#include <cstdint>

// ユーザ空間NICドライバのパケット口。ドライバプロセスが受信フレームを渡し、送信フレームを取り出す。
// ネットワークスタックからは通常のNetIf(eth0)に見え、ドライバが居ない間はリンクダウンになる。
// ownerは割り当て(UserDriver)を識別するだけで、中身は見ない

// `nic_driver=user` が設定されていればtrue。カーネル内ドライバを束縛しない。キーが無ければfalse
bool UnicConfigured();

// 登録して接続する。他が接続中ならfalse
bool UnicAttach(const void* owner, const uint8_t mac[6]);
void UnicDetach(const void* owner);
void UnicSetLink(const void* owner, bool up);
// ドライバがリンクアップを報告するまで眠る
void UnicWaitLinkUp();

// 受信フレーム1件の置き場を返す(満杯ならnullptr)。書き込んでからUnicRxCommitする
uint8_t* UnicRxReserve(const void* owner);
void UnicRxCommit(const void* owner, size_t len);

// 送信待ちが無ければfalse。ownerの接続中のみ。frameはUnicTxPopまで有効
bool UnicTxPeek(const void* owner, const uint8_t** frame, size_t* len);
void UnicTxPop(const void* owner);
// 送信フレームが来るかtimeout_msまで眠る。来ていればtrue
bool UnicTxWait(const void* owner, uint64_t timeout_ms);
