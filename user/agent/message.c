#include "message.h"

#include <stdio.h>
#include <stdlib.h>

void message_free(Message* m) {
  free(m->text);
  for (int i = 0; i < m->call_count; ++i) {
    free(m->calls[i].id);
    free(m->calls[i].name);
    free(m->calls[i].args);
    free(m->calls[i].signature);
  }
  free(m->calls);
  free(m->call_id);
  free(m->name);
}

void conversation_push(Conversation* c, Message m) {
  if (c->count == c->cap) {
    int cap = c->cap == 0 ? 16 : c->cap * 2;
    Message* items = realloc(c->items, (size_t)cap * sizeof(Message));
    if (items == NULL) {
      fputs("agent: out of memory\n", stderr);
      exit(1);
    }
    c->items = items;
    c->cap = cap;
  }
  c->items[c->count++] = m;
}

void conversation_truncate(Conversation* c, int count) {
  while (c->count > count) {
    message_free(&c->items[--c->count]);
  }
}
