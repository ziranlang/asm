#ifndef ZIRAN_ENCODING_H
#define ZIRAN_ENCODING_H

#include <stdint.h>

typedef enum { NONE, REG, MEM, IMM, MM, XMM } Kind;

typedef struct {
  Kind kind;
  int width, reg, base, index, scale;
  int64_t value;
  const char *symbol;
} Operand;

#endif
