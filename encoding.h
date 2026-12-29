#ifndef ZIRAN_ENCODING_H
#define ZIRAN_ENCODING_H

#include <stdint.h>

typedef enum { NONE, REG, MEM, IMM, XMM } Kind;

typedef struct {
  Kind kind;
  int width, reg, base, index, scale;
  int64_t value;
  const char *symbol;
} Operand;

/* Intel order, -1 for absent registers, base 16 for RIP, width in bits.
 * Symbolic operands require a fixup. Return byte count or 0 for invalid
 * instructions. Set unused displacement and immediate offsets to -1. */
static int encode_x86(const char *op, Operand dst, Operand src, Operand third,
                      unsigned char bytes[16], int *disp, int *imm);

#endif
