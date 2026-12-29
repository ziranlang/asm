#ifndef ZIRAN_ENCODING_H
#define ZIRAN_ENCODING_H

#include <stdint.h>

typedef enum { NONE, REG, MEM, IMM, MM, XMM, ST, KREG, TMM, BNDREG } Kind;

typedef struct {
  Kind kind;
  int width, reg, base, index, scale, address;
  int mask, zero, broadcast, evex;
  int64_t value;
  const char *symbol;
} Operand;

#endif
