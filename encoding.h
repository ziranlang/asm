#ifndef ZIRAN_ENCODING_H
#define ZIRAN_ENCODING_H

#include <stdint.h>

typedef enum { NONE, REG, MEM, IMM, MM, XMM, ST, KREG, TMM, BNDREG, SEG, CTRLREG, DBGREG, TESTREG } Kind;

static inline int x86_special_kind(Kind kind) {
  return kind == SEG || kind == CTRLREG || kind == DBGREG || kind == TESTREG;
}

typedef enum { RC_NONE, RC_RN, RC_RD, RC_RU, RC_RZ, RC_SAE } X86Rounding;

typedef struct {
  Kind kind;
  int width, reg, base, index, scale, address;
  int mask, zero, broadcast, evex;
  X86Rounding rounding;
  int64_t value;
  const char *symbol;
} Operand;

#endif
