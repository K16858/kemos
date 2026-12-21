#pragma once

#include <stdio.h>
#include <string.h>

#include "udrv.h"

enum { NIC_FRAME_MAX = 1514 };

struct NicOps {
  // 溜まった受信フレームをnet_rxでスタックへ渡す
  void (*poll_rx)(void);
  // 1フレームを送る。送れなければ0
  int (*send)(const unsigned char* frame, unsigned len);
  int (*link_up)(void);
};

static inline int nic_fail(const char* name, const char* what, long err) {
  printf("%s: %s failed: %s\n", name, what, strerror(-err));
  return 1;
}

// スタックとのパケットのやり取りを繰り返す。戻らない。
// 送信要求の待ちは1tickで切れるので、受信の取りこぼしはその間隔で拾う
static inline int nic_run(const char* name, const unsigned char mac[6],
                          const struct NicOps* ops) {
  static unsigned char frame[NIC_FRAME_MAX];
  long err = net_attach(mac);
  if (err < 0) {
    return nic_fail(name, "net_attach", err);
  }
  printf("%s: eth0 mac %02x:%02x:%02x:%02x:%02x:%02x\n", name, mac[0], mac[1],
         mac[2], mac[3], mac[4], mac[5]);
  int link = -1;
  for (;;) {
    svc_heartbeat();
    int now = ops->link_up();
    if (now != link) {
      link = now;
      net_link(link);
      printf("%s: link %s\n", name, link ? "up" : "down");
    }
    ops->poll_rx();
    long len = net_tx(frame, sizeof(frame), 1);
    while (len > 0) {
      ops->send(frame, (unsigned)len);
      len = net_tx(frame, sizeof(frame), 0);
    }
    if (len < 0) {
      return nic_fail(name, "net_tx", len);
    }
  }
}
