#pragma once

#include <stdint.h>

extern "C" {
void LoadIDT(uint16_t limit, void* offset);
void IntHandlerInt40(void);
void IntHandlerTimer(void);
void IntHandlerKeyboard(void);
void IoOut8(uint16_t addr, uint8_t data);
uint8_t IoIn8(uint16_t addr);
void LoadCR3(uint64_t value);
uint64_t GetCR3(void);
}
