#pragma once

#include <stdint.h>

extern "C" {
void LoadIDT(uint16_t limit, void* offset);
void LoadGDT(uint16_t limit, void* offset);
void SetCSSS(uint16_t cs, uint16_t ss);
void SetDSAll(uint16_t value);
void LoadTR(uint16_t selector);
void IntHandlerInt40(void);
void IntHandlerTimer(void);
void IntHandlerKeyboard(void);
void IntHandlerSpurious(void);
void IoOut8(uint16_t addr, uint8_t data);
uint8_t IoIn8(uint16_t addr);
uint16_t IoIn16(uint16_t addr);
uint32_t IoIn32(uint16_t addr);
void IoOut16(uint16_t addr, uint16_t data);
void IoOut32(uint16_t addr, uint32_t data);
void LoadCR3(uint64_t value);
uint64_t GetCR3(void);
uint64_t GetCR2(void);
extern const uint64_t ExceptionStubs[32];
extern const uint64_t DynamicStubs[0xa0];
}
