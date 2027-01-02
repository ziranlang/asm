#include "../ziran_asm.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int arm_saturate(void *context, const ZiranArmStep *rows, size_t n,
                        unsigned entry, unsigned bits) {
  ++*(int *)context;
  assert(!entry && bits == 32 && n == 8);
  for (unsigned i = 0; i < 6; ++i) {
    assert(rows[i].transform == ZIRAN_ARM_QSAT + i);
    assert(rows[i].dst == 0 && (uint32_t)rows[i].operand == 2);
    assert(i < 2 ? rows[i].left == 1 : rows[i].op == ZIRAN_ASM_MOV);
  }
  assert(rows[0].op == ZIRAN_ASM_ADD && rows[1].op == ZIRAN_ASM_SUB);
  assert((rows[2].operand >> 32) == (32 | (32 << 8) | (1 << 16)));
  assert((rows[3].operand >> 32) == (31 << 8));
  assert((rows[4].operand >> 32) == 16 && (rows[5].operand >> 32) == 15);
  return 1;
}

static int arm_reductions(void *context, const ZiranArmStep *rows, size_t n,
                          unsigned entry, unsigned bits) {
  ++*(int *)context;
  assert(!entry && bits == 32 && n == 8);
  for (unsigned i = 0; i < 6; ++i) {
    assert(rows[i].op == ZIRAN_ASM_IMUL && rows[i].width == 32);
    assert(rows[i].dst == 0 && rows[i].left == 1 && (uint32_t)rows[i].operand == 2);
    assert(rows[i].transform == (i < 4 ? ZIRAN_ARM_DUAL_ADD + i : ZIRAN_ARM_SAD8));
    assert(!!(rows[i].flags & ZIRAN_ARM_MUL_SIGNED) == (i < 4));
    assert(!!(rows[i].flags & ZIRAN_ARM_MUL_LONG) == (i == 3));
    int acc = i == 1 || i == 3 || i == 5;
    assert(!!(rows[i].flags & ZIRAN_ARM_MUL_ACC) == acc);
    assert((rows[i].operand >> 32) == (acc ? 3u : 0u));
  }
  assert(rows[1].predicate == 1);
  return 1;
}

static int arm_lanes(void *context, const ZiranArmStep *rows, size_t n, unsigned entry,
                     unsigned bits) {
  ++*(int *)context;
  assert(!entry && bits == 32 && n == 6);
  for (unsigned i = 0; i < 4; ++i) {
    assert(rows[i].op == ZIRAN_ASM_OR && rows[i].width == 32);
    assert(rows[i].dst == 0 && rows[i].left == 1 && rows[i].operand == 2);
  }
  assert(rows[0].transform == (ZIRAN_ARM_LANES | ZIRAN_ARM_LANE_SIGNED));
  assert(rows[1].transform ==
         (ZIRAN_ARM_LANES | ZIRAN_ARM_LANE_HALF | ZIRAN_ARM_LANE_SUB |
          ZIRAN_ARM_LANE_CROSS | ZIRAN_ARM_LANE_16));
  assert(rows[2].transform ==
         (ZIRAN_ARM_LANES | ZIRAN_ARM_LANE_SAT | ZIRAN_ARM_LANE_16));
  assert(rows[3].transform == ZIRAN_ARM_SEL && rows[3].predicate == 1);
  return 1;
}

static int arm_dsp_words(void *context, const ZiranArmStep *rows, size_t n,
                         unsigned entry, unsigned bits) {
  ++*(int *)context;
  assert(!entry && bits == 32 && n == 12);
  for (unsigned i = 0; i < 6; ++i) {
    assert(rows[i].op == ZIRAN_ASM_IMUL && rows[i].width == 32);
    assert(rows[i].transform == ZIRAN_ARM_MUL_BB + i && rows[i].left == 1);
    assert((uint32_t)rows[i].operand == 2 && (rows[i].flags & ZIRAN_ARM_MUL_SIGNED));
  }
  assert(rows[1].predicate == 1 && (rows[1].flags & ZIRAN_ARM_MUL_ACC));
  assert((rows[2].flags & ZIRAN_ARM_MUL_LONG) && rows[2].operand >> 32 == 3);
  for (unsigned i = 6; i < 10; ++i) {
    assert(rows[i].op == ZIRAN_ASM_MOV && rows[i].transform == ZIRAN_ARM_MRS + i - 6);
    assert(i == 6 ? rows[i].dst == 4 : rows[i].operand == 5);
  }
  return 1;
}

static int arm_high_words(void *context, const ZiranArmStep *rows, size_t n,
                          unsigned entry, unsigned bits) {
  ++*(int *)context;
  assert(!entry && bits == 32 && n == 6);
  unsigned high = ZIRAN_ARM_MUL_SIGNED | ZIRAN_ARM_MUL_HIGH;
  for (unsigned i = 0; i < 4; ++i) {
    assert(rows[i].op == ZIRAN_ASM_IMUL && rows[i].width == 32 && !rows[i].dst);
    assert(rows[i].left == 1 && (uint32_t)rows[i].operand == 2);
  }
  assert(rows[0].flags == high && rows[0].transform == ZIRAN_ARM_ROUND_HIGH);
  assert(rows[1].flags == (high | ZIRAN_ARM_MUL_ACC) && rows[1].predicate == 1);
  assert(rows[1].operand >> 32 == 3 && rows[1].transform == ZIRAN_ARM_ROUND_HIGH);
  assert(rows[2].flags == (high | ZIRAN_ARM_MUL_ACC | ZIRAN_ARM_MUL_SUB));
  assert(rows[2].predicate == ZIRAN_ARM_ALWAYS && !rows[2].transform);
  assert(rows[3].flags == (ZIRAN_ARM_MUL_LONG | ZIRAN_ARM_MUL_ACC));
  assert(rows[3].operand >> 32 == 3 && rows[3].transform == ZIRAN_ARM_ADD_WORDS);
  return 1;
}

static int arm_halves(void *context, const ZiranArmStep *rows, size_t n, unsigned entry,
                      unsigned bits) {
  ++*(int *)context;
  assert(!entry && bits == 32 && n == 6);
  const unsigned shifts[] = {31, 32, 24, 8};
  for (unsigned i = 0; i < 4; ++i) {
    assert(rows[i].width == 32 && rows[i].dst == 0 && !rows[i].flags);
    assert(rows[i].transform == ZIRAN_ARM_PKHBT + i);
    assert(rows[i].operand == ((uint64_t)shifts[i] << 32 | 2));
    assert(rows[i].op == (i < 2    ? ZIRAN_ASM_OR
                          : i == 2 ? ZIRAN_ASM_MOV
                                   : ZIRAN_ASM_ADD));
    assert(rows[i].left == (i != 2));
  }
  assert(rows[3].predicate == 1);
  return 1;
}

static int arm_ccmp(void *context, const ZiranArmStep *rows, size_t n, unsigned entry,
                    unsigned bits) {
  ++*(int *)context;
  assert(!entry && bits == 64 && n == 3);
  for (unsigned i = 0; i < 2; ++i) {
    assert(rows[i].dst == 32 && rows[i].left == i);
    assert(rows[i].flags == (ZIRAN_ARM_SET_FLAGS | ZIRAN_ARM_CONDITIONAL_COMPARE));
  }
  assert(rows[0].op == ZIRAN_ASM_CMP && rows[0].predicate == 9 && rows[0].immediate &&
         rows[0].width == 64 && rows[0].operand == (15ULL << 32 | 31));
  assert(rows[1].op == ZIRAN_ASM_ADD && rows[1].predicate == 6 && !rows[1].immediate &&
         rows[1].width == 32 && rows[1].operand == (5ULL << 32 | 32));
  return 1;
}

static int arm_extension(void *context, const ZiranArmStep *rows, size_t n,
                         unsigned entry, unsigned bits) {
  ++*(int *)context;
  assert(!entry && n == (bits == 32 ? 4u : 3u));
  assert(!rows[0].flags && !rows[1].flags && rows[0].left == 1);
  if (bits == 32) {
    assert(rows[0].op == ZIRAN_ASM_ADD && rows[0].predicate == 1 &&
           rows[0].transform == ZIRAN_ARM_SXTB && rows[0].operand == (8ULL << 32 | 2));
    assert(rows[1].op == ZIRAN_ASM_MOV && rows[1].transform == ZIRAN_ARM_UXTH &&
           rows[1].operand == 24ULL << 32);
  } else {
    assert(rows[0].op == ZIRAN_ASM_CMOV && rows[0].transform == ZIRAN_ARM_SMIN &&
           rows[0].immediate && rows[0].operand == (uint64_t)-128);
    assert(rows[1].width == 32 && rows[1].transform == ZIRAN_ARM_UMAX &&
           !rows[1].immediate && rows[1].operand == 2);
  }
  return 1;
}

static int arm_carry(void *context, const ZiranArmStep *rows, size_t n, unsigned entry,
                     unsigned bits) {
  ++*(int *)context;
  assert(!entry && n == (bits == 32 ? 4u : 3u));
  assert(rows[0].op == ZIRAN_ASM_ADD && rows[0].width == bits &&
         rows[0].predicate == (bits == 32 ? 1 : ZIRAN_ARM_ALWAYS) &&
         rows[0].flags == (ZIRAN_ARM_CARRY_IN | ZIRAN_ARM_SET_FLAGS));
  assert(rows[1].op == ZIRAN_ASM_SUB && rows[1].width == 32);
  if (bits == 32) {
    assert(rows[1].flags == (ZIRAN_ARM_CARRY_IN | ZIRAN_ARM_REVERSE));
    assert(rows[1].transform == ZIRAN_ASM_SHL && rows[1].left == 1);
  } else {
    assert(rows[1].flags == ZIRAN_ARM_CARRY_IN && rows[1].left == 32);
  }
  return 1;
}

static int arm_shift_flags(void *context, const ZiranArmStep *rows, size_t n,
                           unsigned entry, unsigned bits) {
  ++*(int *)context;
  assert(!entry && bits == 32 && n == 6);
  assert(rows[0].op == ZIRAN_ASM_MOV && rows[0].predicate == 1 &&
         rows[0].transform == ZIRAN_ASM_SHL && rows[0].flags == ZIRAN_ARM_SET_FLAGS);
  assert(rows[0].operand == ((uint64_t)(ZIRAN_ARM_COUNT_REG + 2) << 32 | 1));
  assert(rows[1].transform == ZIRAN_ASM_SHR && rows[1].operand >> 32 == 32);
  assert(rows[2].transform == ZIRAN_ARM_RRX && rows[2].flags == ZIRAN_ARM_SET_FLAGS);
  assert(rows[3].transform == ZIRAN_ARM_RRX && rows[3].op == ZIRAN_ASM_ADD &&
         !rows[3].flags);
  return 1;
}

static int arm_partial_flags(void *context, const ZiranArmStep *rows, size_t n,
                             unsigned entry, unsigned bits) {
  ++*(int *)context;
  assert(!entry && bits == 32 && n == 6);
  assert(rows[0].flags ==
         (ZIRAN_ARM_MUL_LONG | ZIRAN_ARM_MUL_ACC | ZIRAN_ARM_SET_FLAGS));
  assert(rows[0].predicate == 1 && rows[1].flags == ZIRAN_ARM_SET_FLAGS);
  assert(rows[1].dst == 32 && rows[1].op == ZIRAN_ASM_XOR);
  assert(rows[2].immediate == ZIRAN_ARM_ROTATED_IMMEDIATE && rows[2].operand == 1);
  assert(rows[3].immediate == 1 && rows[3].operand == 1);
  return 1;
}

static int arm_products(void *context, const ZiranArmStep *rows, size_t n,
                        unsigned entry, unsigned bits) {
  ++*(int *)context;
  assert(!entry && n == (bits == 32 ? 4u : 3u));
  assert(rows[0].op == ZIRAN_ASM_IMUL && rows[0].width == bits && rows[0].dst == 0);
  assert(rows[0].left == 2 && rows[0].operand == ((UINT64_C(1) << 32) | 3));
  assert(rows[0].flags ==
         (ZIRAN_ARM_MUL_LONG | ZIRAN_ARM_MUL_SIGNED | ZIRAN_ARM_MUL_ACC));
  assert(rows[0].predicate == (bits == 32 ? 1 : ZIRAN_ARM_ALWAYS));
  assert(rows[1].flags ==
         (bits == 32 ? ZIRAN_ARM_MUL_ACC | ZIRAN_ARM_MUL_SUB : ZIRAN_ARM_MUL_HIGH));
  return 1;
}

static int arm_bits(void *context, const ZiranArmStep *rows, size_t n, unsigned entry,
                    unsigned bits) {
  ++*(int *)context;
  assert(!entry && n == (bits == 32 ? 4u : 3u));
  assert(rows[0].op == ZIRAN_ASM_MOV && rows[0].transform == ZIRAN_ARM_REV16);
  assert(rows[0].predicate == (bits == 32 ? 1 : ZIRAN_ARM_ALWAYS));
  assert(rows[0].width == bits && rows[0].operand == 1 && !rows[0].flags);
  if (bits == 64) {
    assert(rows[1].op == ZIRAN_ASM_OR && rows[1].transform == ZIRAN_ARM_EXTR);
    assert(rows[1].left == 1 && rows[1].operand == ((UINT64_C(63) << 32) | 2));
  } else {
    assert(rows[1].transform == ZIRAN_ARM_REVSH && rows[1].operand == 0);
  }
  return 1;
}

static int arm_fields(void *context, const ZiranArmStep *rows, size_t n, unsigned entry,
                      unsigned bits) {
  ++*(int *)context;
  assert(!entry && n == (bits == 32 ? 4u : 3u));
  assert(rows[0].op == ZIRAN_ASM_OR && rows[0].immediate && rows[0].width == bits);
  assert(rows[0].dst == 1 && rows[0].left == 1 &&
         rows[0].transform == ZIRAN_ARM_FIELD_U);
  assert(rows[0].operand == (UINT64_C(16) << 48 | (uint64_t)(bits - 16) << 40 | 42));
  assert(rows[1].op == ZIRAN_ASM_MOV && rows[1].transform == ZIRAN_ARM_FIELD_S);
  assert(rows[1].operand == (UINT64_C(5) << 48 | UINT64_C(7) << 32 | 1));
  return 1;
}

static int arm_division(void *context, const ZiranArmStep *rows, size_t n,
                        unsigned entry, unsigned bits) {
  ++*(int *)context;
  assert(!entry && n == (bits == 32 ? 4u : 3u) && rows[0].op == ZIRAN_ASM_DIV);
  assert(rows[0].dst == 0 && rows[0].left == 1 && rows[0].operand == 2);
  assert(rows[0].width == bits && rows[0].flags == ZIRAN_ARM_SIGNED_DIV);
  assert(rows[0].predicate == (bits == 32 ? 1 : ZIRAN_ARM_ALWAYS));
  assert(rows[1].op == ZIRAN_ASM_DIV && !rows[1].flags && rows[1].width == 32);
  return 1;
}

static int arm_inverted(void *context, const ZiranArmStep *rows, size_t n,
                        unsigned entry, unsigned bits) {
  ++*(int *)context;
  assert(!entry && n == 3 && bits == 64);
  assert(rows[0].op == ZIRAN_ASM_MOV && rows[0].flags == ZIRAN_ARM_INVERT_RIGHT);
  assert(rows[0].transform == ZIRAN_ASM_SHL && rows[0].operand >> 32 == 2);
  assert(rows[1].op == ZIRAN_ASM_AND &&
         rows[1].flags == (ZIRAN_ARM_SET_FLAGS | ZIRAN_ARM_INVERT_RIGHT));
  return 1;
}

static int arm_logical(void *context, const ZiranArmStep *rows, size_t n,
                       unsigned entry, unsigned bits) {
  ++*(int *)context;
  assert(!entry && n == 3 && bits == 64);
  assert(rows[0].op == ZIRAN_ASM_AND && rows[0].flags && rows[0].dst == 32);
  assert(rows[0].width == 32 && rows[0].immediate && rows[0].operand == 1);
  assert(rows[1].op == ZIRAN_ASM_AND && rows[1].flags && rows[1].dst == 0);
  assert(rows[1].width == 64 && rows[1].transform == ZIRAN_ASM_ROR);
  return 1;
}

static int arm_extended(void *context, const ZiranArmStep *rows, size_t n,
                        unsigned entry, unsigned bits) {
  ++*(int *)context;
  assert(!entry && n == 2 && bits == 64 && rows->op == ZIRAN_ASM_ADD);
  assert(rows->transform == ZIRAN_ARM_SXTW && (uint32_t)rows->operand == 2);
  assert((rows->operand >> 32) == 4 && rows->width == 64);
  return 1;
}

static int arm_modified(void *context, const ZiranArmStep *rows, size_t n,
                        unsigned entry, unsigned bits) {
  ++*(int *)context;
  assert(!entry && n >= 2 && rows->op == ZIRAN_ASM_ADD && rows->left == 1);
  assert(rows->transform == ZIRAN_ASM_SHL && (uint32_t)rows->operand == 2);
  assert((rows->operand >> 32) == (bits == 64 ? 3 : ZIRAN_ARM_COUNT_REG + 3));
  return 1;
}

static int arm_stream(void *context, const ZiranArmStep *rows, size_t n, unsigned entry,
                      unsigned bits) {
  ++*(int *)context;
  assert(entry == 1 && n == (bits == 64 ? 6 : 7));
  assert(rows[1].op == ZIRAN_ASM_MOV && rows[1].operand == 8 && rows[1].width == bits);
  assert(rows[1].predicate == ZIRAN_ARM_ALWAYS);
  assert(rows[2].flags && rows[2].op == ZIRAN_ASM_SUB && rows[2].immediate &&
         rows[2].operand == 1);
  assert(rows[3].op == ZIRAN_ASM_CMP && rows[3].line == 4);
  assert(rows[4].op == ZIRAN_ASM_JUMP && rows[4].predicate == 1 &&
         rows[4].operand == 2);
  assert(rows[5].op == ZIRAN_ASM_RETURN);
  return 1;
}

static int accept(void *ctx, const ZiranAsmStep *s, size_t n) {
  ++*(int *)ctx;
  assert(n == 7 && s[0].op == ZIRAN_ASM_MOV && s[0].immediate && s[0].operand == 3);
  assert(s[1].op == ZIRAN_ASM_SUB && s[1].reg == 0 && s[1].operand == 1);
  assert(s[2].op == ZIRAN_ASM_CMP && s[2].operand == 0);
  assert(s[3].op == ZIRAN_ASM_JUMP && s[3].condition == 5 && s[3].operand == 1);
  assert(s[4].op == ZIRAN_ASM_JUMP && s[4].condition == 16 && s[4].operand == 6);
  assert(s[5].op == ZIRAN_ASM_XOR && !s[5].immediate);
  assert(s[6].op == ZIRAN_ASM_RETURN && s[6].line > s[0].line);
  return 1;
}

static void check(const char *source, int intel, int valid) {
  char error[512] = {0};
  int calls = 0;
  ZiranAsmFlow flow = {1, &calls, accept};
  int ok =
      ziran_asm_flow_x86_64(source, strlen(source), intel, &flow, error, sizeof error);
  if (ok != valid) {
    fprintf(stderr, "%s\n%s\n", source, error);
  }
  assert(ok == valid && calls == valid);
}

static int narrow(void *ctx, const ZiranAsmStep *s, size_t n) {
  (void)ctx;
  assert(n == 3 && s[0].condition == 16 && s[1].condition == 8 && s[1].reg == 16 &&
         s[1].operand == 0);
  return 1;
}

static int wide(void *ctx, const ZiranAsmStep64 *s, size_t n) {
  (void)ctx;
  assert(n == 4 && s[0].width == 64 && s[0].reg == ZIRAN_ASM_IMMEDIATE &&
         s[0].operand == UINT64_C(0x123456789abcdef0));
  assert(s[1].width == 64 && s[1].operand == UINT64_MAX);
  assert(s[2].width == 32 && s[2].reg == 0 && s[2].operand == 1);
  return 1;
}

static int memory(void *ctx, const ZiranAsmStep64 *s, size_t n) {
  (void)ctx;
  assert(n == 6 && s[0].op == ZIRAN_ASM_PUSH && s[1].op == ZIRAN_ASM_STORE &&
         s[2].op == ZIRAN_ASM_LOAD && s[3].op == ZIRAN_ASM_LEA &&
         s[4].op == ZIRAN_ASM_POP);
  assert(ziran_asm_base(s[2].operand) == 4 && ziran_asm_index(s[2].operand) == 1 &&
         ziran_asm_scale(s[2].operand) == 2 &&
         (uint32_t)s[2].operand == UINT32_MAX - 3);
  return 1;
}

static int calls(void *ctx, const ZiranAsmStep64 *s, size_t n) {
  ++*(int *)ctx;
  assert(n == 4 && s[0].op == ZIRAN_ASM_CALL && s[0].operand == 2);
  assert(s[2].op == ZIRAN_ASM_CALL && s[2].operand == 0);
  return 1;
}

static int data(void *ctx, const ZiranAsmStep64 *s, size_t n,
                const ZiranAsmSection *sections, size_t count) {
  ++*(int *)ctx;
  assert(n == 3 && count == 3);
  assert(sections[0].base == 65536 && sections[0].size == 8 && sections[0].writable);
  assert(sections[1].size == 4 && !sections[1].writable && sections[1].bytes[0] == 42);
  assert(sections[2].size == 16 && sections[2].writable && !sections[2].bytes);
  uint64_t pointer = 0;
  for (unsigned i = 0; i < 8; i++) {
    pointer |= (uint64_t)sections[0].bytes[i] << (i * 8);
  }
  assert(pointer == sections[1].base && (uint32_t)s[0].operand == sections[0].base);
  assert(ziran_asm_base(s[0].operand) == -1 &&
         (uint32_t)s[1].operand == sections[2].base + 4);
  return 1;
}

static int linked(void *ctx, const ZiranAsmStep64 *s, size_t n,
                  const ZiranAsmSection *sections, size_t count) {
  ++*(int *)ctx;
  assert(n == 6 && count == 1 && sections[0].bytes[0] == 35);
  unsigned start = s[0].operand;
  assert(s[0].op == ZIRAN_ASM_JUMP && (start == 1 || start == 3));
  assert(s[start].op == ZIRAN_ASM_LOAD &&
         (uint32_t)s[start].operand == sections[0].base);
  assert(s[start + 1].op == ZIRAN_ASM_CALL &&
         s[start + 1].operand == (start == 1 ? 4 : 1));
  return 1;
}

static int linked_start(void *ctx, const ZiranAsmStep64 *s, size_t n,
                        const ZiranAsmSection *sec, size_t count) {
  (void)ctx;
  (void)sec;
  assert(n == 4 && !count && s[0].op == ZIRAN_ASM_JUMP &&
         s[0].reg == ZIRAN_ASM_PROCESS_ENTRY);
  assert(s[0].operand < n && s[s[0].operand].op == ZIRAN_ASM_MOV &&
         s[s[0].operand].operand == 60);
  return 1;
}

/* Identical instructions at different sites must retain their source line.
 * EQU values, private addresses, syscall inference and PCs belong to a site. */
static int repeated(void *ctx, const ZiranAsmStep64 *s, size_t n,
                    const ZiranAsmSection *sec, size_t count) {
  ++*(int *)ctx;
  assert(n == 2 * (3 * 80 + 4) + 1 && count == 2);
  for (unsigned unit = 0; unit < 2; ++unit) {
    const ZiranAsmStep64 *row = s + 1 + unit * (3 * 80 + 4);
    for (unsigned j = 0; j < 80; ++j, row += 3) {
      assert(row[0].op == ZIRAN_ASM_LOAD && row[1].op == ZIRAN_ASM_ADD &&
             row[2].op == ZIRAN_ASM_STORE && row[1].operand == 7);
      assert(row[0].line == 4 + j && row[1].line == row[0].line &&
             row[2].line == row[0].line);
    }
    assert(row[0].op == ZIRAN_ASM_LOAD && (uint32_t)row[0].operand == sec[unit].base);
    assert(row[1].op == ZIRAN_ASM_MOV && row[1].operand == 60 + unit);
    assert(row[2].op == ZIRAN_ASM_SYSCALL && row[2].operand >> 32 == 60 + unit);
    assert(row[3].op == ZIRAN_ASM_RETURN && row[3].line == 87);
    if (unit) {
      assert((uint32_t)row[2].operand > (uint32_t)s[243].operand);
    }
  }
  return 1;
}

static int linked_pool(void *ctx, const ZiranAsmStep64 *s, size_t n,
                       const ZiranAsmSection *sec, size_t count) {
  ++*(int *)ctx;
  assert(n == 5 && s[1].op == ZIRAN_ASM_MOV && s[1].operand == ':');
  assert(count == 1 && !sec[0].writable && sec[0].size == 4);
  assert(s[2].op == ZIRAN_ASM_LOAD && (uint32_t)s[2].operand == sec[0].base);
  assert(sec[0].base > INT32_MAX && ziran_asm_address_bits(s[2].operand) == 32);
  assert(s[3].op == ZIRAN_ASM_RETURN && s[4].op == ZIRAN_ASM_RETURN);
  assert(!memcmp(sec[0].bytes, "x:y!", 4));
  return *(int *)ctx == 1;
}

static int edit_pool(void *ctx, ZiranAsmStep64 *s, size_t n, size_t capacity,
                     const ZiranAsmSection *sec, size_t count) {
  assert(n && n <= capacity);
  int ok = linked_pool(ctx, s, n, sec, count);
  s[capacity - 1] = s[0];
  s[0].op = ZIRAN_ASM_ABORT;
  return ok;
}

/* Complete the speculative expansion first, even when the earlier input
 * will fail. The link must still report the same first error as serial. */
static void expand_first(void *host, ZiranAsmTask consume, void *current,
                         ZiranAsmTask expand, void *next) {
  ++*(int *)host;
  expand(next);
  consume(current);
}

static int read_padding(const ZiranAsmIncludes *includes, char *bytes, size_t length) {
  int *reads = includes->context;
  assert(length == 12);
  memcpy(bytes, "%define X 1\n", length);
  ++*reads;
  if (*reads == 12) {
    if (!strcmp(includes->path, "fail")) {
      return 0;
    }
    if (!strcmp(includes->path, "nul")) {
      bytes[5] = 0;
    }
  }
  return 1;
}

static void check_linked_pool(void) {
  const char *text =
      "global main\nmain: mov eax,':'\nmov ecx,[rel .msg]\nret\n.msg: db 'x:'\n"
      "db `y`,33\n.after: ret\n";
  ZiranNasmSource input = {text, strlen(text), NULL};
  int calls = 0;
  ZiranAsmUnit unit = {27, &calls, linked_pool};
  char error[256];
  if (!ziran_asm_unit_nasm(&input, 1, &unit, error, sizeof error)) {
    fprintf(stderr, "%s\n", error);
  }
  assert(calls == 1);
  /* A consumer may inspect the borrowed bytes and still reject the unit. */
  assert(!ziran_asm_unit_nasm(&input, 1, &unit, error, sizeof error));
  assert(calls == 2 && *error);
  calls = 0;
  assert(!ziran_asm_edit_nasm(&input, 1, 27, &calls, NULL, error, sizeof error));
  assert(!ziran_asm_edit_nasm(&input, 1, 0, &calls, edit_pool, error, sizeof error));
  assert(ziran_asm_edit_nasm(&input, 1, 27, &calls, edit_pool, error, sizeof error));
  assert(!ziran_asm_edit_nasm(&input, 1, 27, &calls, edit_pool, error, sizeof error));
  assert(calls == 2 && *error);

  ZiranNasmSource inputs[19];
  for (unsigned i = 0; i < 19; i++) {
    inputs[i] = (ZiranNasmSource){"%define X 1\n", 12, NULL};
  }
  inputs[18] = input;
  int pairs = 0;
  calls = 0;
  assert(ziran_asm_pipeline_nasm(inputs, 19, 30, &calls, edit_pool, expand_first,
                                 &pairs, error, sizeof error));
  assert(calls == 1 && pairs >= 2);
  const char *bad = "%include \"missing.inc\"\n";
  inputs[11] = (ZiranNasmSource){bad, strlen(bad), NULL};
  for (unsigned i = 0; i < 3; i++) {
    if (i) {
      inputs[i == 1 ? 9 : 5] = (ZiranNasmSource){"broken\n", 7, NULL};
    }
    char serial[256];
    assert(
        !ziran_asm_edit_nasm(inputs, 19, 30, &calls, edit_pool, serial, sizeof serial));
    assert(!ziran_asm_pipeline_nasm(inputs, 19, 30, &calls, edit_pool, expand_first,
                                    &pairs, error, sizeof error));
    assert(!strcmp(error, serial) && calls == 1);
    assert(strstr(error, i == 0 ? "source 12 " : i == 1 ? "source 10 " : "source 6 "));
  }
  /* A partial index can fail after a previous source has already failed
   * during consumption, including in the preceding batch. */
  const char *conflict = "global later\nextern later\n";
  inputs[11] = (ZiranNasmSource){conflict, strlen(conflict), NULL};
  for (unsigned i = 0; i < 3; i++) {
    if (i) {
      inputs[i == 1 ? 5 : 9] = (ZiranNasmSource){"%define X 1\n", 12, NULL};
    }
    char serial[256];
    assert(
        !ziran_asm_edit_nasm(inputs, 19, 30, &calls, edit_pool, serial, sizeof serial));
    assert(!ziran_asm_pipeline_nasm(inputs, 19, 30, &calls, edit_pool, expand_first,
                                    &pairs, error, sizeof error));
    assert(!strcmp(error, serial) && calls == 1);
    assert(strstr(error, i == 0 ? "source 6 " : i == 1 ? "source 10 " : "source 12 "));
    if (i == 2) {
      assert(strstr(error, "conflicting global and extern declarations"));
    }
  }
  int reads = 0;
  ZiranAsmIncludes origin = {&reads, "unit", NULL};
  for (unsigned i = 0; i < 18; ++i) {
    inputs[i] = (ZiranNasmSource){NULL, 12, &origin};
  }
  calls = 0;
  assert(!ziran_asm_pipeline_nasm(inputs, 19, 33, &calls, edit_pool, expand_first,
                                  &pairs, error, sizeof error));
  assert(ziran_asm_stream_nasm(inputs, 19, 33, &calls, edit_pool, expand_first, &pairs,
                               read_padding, error, sizeof error));
  assert(reads == 18 && calls == 1);
  for (unsigned i = 0; i < 5; ++i) {
    reads = 0;
    origin.path = !i ? NULL : i == 2 ? "nul" : "fail";
    inputs[0].length = i == 1 ? SIZE_MAX : 12;
    if (i == 4) {
      inputs[5] = (ZiranNasmSource){"broken\n", 7, NULL};
    }
    assert(!ziran_asm_stream_nasm(inputs, 19, 33, &calls, edit_pool, expand_first,
                                  &pairs, read_padding, error, sizeof error));
    assert(calls == 1 && reads == (i < 2 ? 0 : 12));
    assert(strstr(error, i < 2 ? "source 1 " : i == 4 ? "source 6 " : "source 12 "));
    if (i == 2) {
      assert(strstr(error, "invalid NASM source"));
    }
    if (i == 3) {
      assert(strstr(error, "cannot read NASM source"));
    }
  }
}

static int expanded_steps(void *ctx, ZiranAsmStep64 *s, size_t n, size_t capacity,
                          const ZiranAsmSection *sections, size_t count) {
  (void)sections;
  ++*(int *)ctx;
  assert(!count && n == 60002 && capacity >= n);
  assert(s[0].op == ZIRAN_ASM_JUMP && s[0].operand == 1);
  for (size_t i = 1; i + 1 < n; ++i) {
    assert(s[i].op == ZIRAN_ASM_ADD && s[i].operand == 1);
  }
  assert(s[n - 1].op == ZIRAN_ASM_RETURN);
  return 1;
}

static void check_step_growth(void) {
  /* Expansion needs more steps than the source byte estimate reserves. */
  const char *start = "%macro m 0\nadd eax,1\n%endmacro\nglobal main\nmain:\n";
  size_t length = 300000;
  char *text = malloc(length);
  assert(text);
  memcpy(text, start, strlen(start));
  char *cursor = text + strlen(start);
  for (unsigned i = 0; i < 60000; i++) {
    memcpy(cursor, "m\n", 2);
    cursor += 2;
  }
  memcpy(cursor, "ret\n", 4);
  cursor += 4;
  memset(cursor, '\n', length - (size_t)(cursor - text));
  ZiranNasmSource source = {text, length, NULL};
  int calls = 0;
  char error[256];
  assert(
      ziran_asm_edit_nasm(&source, 1, 30, &calls, expanded_steps, error, sizeof error));
  assert(calls == 1);
  free(text);
}

static void check_patterns(int qualified) {
  char text[2][4096];
  ZiranNasmSource inputs[2];
  for (unsigned i = 0; i < 2; ++i) {
    const char *name = i ? "helper" : "main";
    int used =
        snprintf(text[i], sizeof text[i], "global %s\n%s%s equ %u\n%s:\n", name,
                 qualified ? name : "", qualified ? ".code" : "value", 60 + i, name);
    for (unsigned j = 0; j < 80; ++j) {
      used += snprintf(text[i] + used, sizeof text[i] - used, "add dword [rsp-4],7\n");
    }
    used += snprintf(text[i] + used, sizeof text[i] - used,
                     "mov edi,[rel local_data]\nmov eax,%s\nsyscall\nret\nsection "
                     ".data\nlocal_data: dd %u\n",
                     qualified ? ".code" : "value", i);
    assert((size_t)used < sizeof text[i]);
    inputs[i] = (ZiranNasmSource){text[i], (size_t)used, NULL};
  }
  int calls = 0;
  ZiranAsmUnit unit = {27, &calls, repeated};
  char error[256];
  if (!ziran_asm_unit_nasm(inputs, 2, &unit, error, sizeof error)) {
    fprintf(stderr, "%s\n", error);
  }
  assert(calls == 1);
}

static int pattern_bindings(void *context, const ZiranAsmStep64 *s, size_t n,
                            const ZiranAsmSection *sections, size_t count) {
  (void)sections;
  ++*(int *)context;
  assert(!count && n == 12);
  for (unsigned i = 1; i <= 3; ++i) {
    assert(s[i].op == ZIRAN_ASM_MOV && s[i].reg == 0 && s[i].operand == 3);
    assert(s[i].line == i + 2);
  }
  assert(s[4].op == ZIRAN_ASM_MOV && s[4].reg == ZIRAN_ASM_IMMEDIATE &&
         s[4].operand == 42 && s[4].line == 7);
  assert(s[5].op == ZIRAN_ASM_RETURN);
  assert(s[6].op == ZIRAN_ASM_MOV && s[6].reg == 0 && s[6].operand == 3);
  assert(s[7].op == ZIRAN_ASM_MOV && s[7].operand == UINT64_C(112345678901234567));
  assert(s[8].op == ZIRAN_ASM_MOV && s[8].operand == UINT64_C(122345678901234567));
  assert(s[9].op == ZIRAN_ASM_MOV && s[9].operand == 123456789);
  assert(s[10].op == ZIRAN_ASM_MOV && s[10].operand == 223456789);
  assert(s[11].op == ZIRAN_ASM_RETURN);
  return 1;
}

static void check_pattern_bindings(void) {
  const char *a = "global main\nmain:\nmov eax,ebx\nmov eax,ebx\nmov eax,ebx\n"
                  "ebx equ 42\nmov eax,ebx\nret\n";
  /* Identical lengths and first and last eight bytes force a pattern
   * collision. The middle digit must still change the IR immediate. */
  const char *b = "global helper\nhelper:\nmov eax,ebx\nmov rax,112345678901234567\n"
                  "mov rax,122345678901234567\nmov eax,      123456789\n"
                  "mov eax,      223456789\nret\n";
  ZiranNasmSource inputs[] = {{a, strlen(a), NULL}, {b, strlen(b), NULL}};
  int emitted = 0;
  ZiranAsmUnit unit = {33, &emitted, pattern_bindings};
  char error[256];
  assert(ziran_asm_unit_nasm(inputs, 2, &unit, error, sizeof error));
  /* Replays and bare transfers need no diagnostic buffer. A later parser
   * error must still report its own original operands and expanded line. */
  const char *bad = "global main\nmain:\nmov eax,ebx\nmov eax,ebx\n"
                    "jmp .next\n.next:\nadd eax,1,2\nret\n";
  inputs[0] = (ZiranNasmSource){bad, strlen(bad), NULL};
  assert(!ziran_asm_unit_nasm(inputs, 2, &unit, error, sizeof error));
  assert(strstr(error, "expanded line 7:") && strstr(error, "add eax,1,2"));
  assert(emitted == 1);
}

static int expanded_imports(void *context, const ZiranAsmStep64 *s, size_t n,
                            const ZiranAsmSection *sections, size_t count) {
  (void)sections;
  ++*(int *)context;
  assert(!count && n == 11);
  const unsigned expected[] = {3, 42, 3, 7, 3};
  for (unsigned i = 0; i < 5; ++i) {
    const ZiranAsmStep64 *mov = s + 1 + 2 * i;
    assert(mov->op == ZIRAN_ASM_MOV && mov->operand == expected[i]);
    assert(mov->reg == (i % 2 ? ZIRAN_ASM_IMMEDIATE : 0));
    assert(mov[1].op == ZIRAN_ASM_RETURN);
  }
  return 1;
}

static void check_expanded_imports(void) {
  /* Collect late exports and macro-generated imports during expansion.
   * Identical instructions must follow the current unit's bindings. */
  const char *sources[] = {
      "main:\nmov eax,ebx\nret\nebx equ 42\n%define EXPORT global\nEXPORT main,ebx\n",
      "%macro use_symbol 1\nextern %1\n%endmacro\nuse: use_symbol ebx\nmov "
      "eax,ebx\nret\n",
      "plain:\nmov eax,ebx\nret\n", "ebx equ 7\nprivate_label:\nmov eax,ebx\nret\n",
      "last:\nmov eax,ebx\nret\n"};
  ZiranNasmSource inputs[5];
  for (unsigned i = 0; i < 5; ++i) {
    inputs[i] = (ZiranNasmSource){sources[i], strlen(sources[i]), NULL};
  }
  int emitted = 0;
  ZiranAsmUnit unit = {33, &emitted, expanded_imports};
  char error[256];
  assert(ziran_asm_unit_nasm(inputs, 5, &unit, error, sizeof error));
  const char *bad = "extern bad,\n%if 1\n";
  inputs[0] = (ZiranNasmSource){bad, strlen(bad), NULL};
  assert(!ziran_asm_unit_nasm(inputs, 1, &unit, error, sizeof error));
  assert(strstr(error, "missing %endif"));
  assert(emitted == 1);
}

static int integer_pairs(void *context, const ZiranAsmStep64 *s, size_t n,
                         const ZiranAsmSection *sections, size_t count) {
  (void)sections;
  ++*(int *)context;
  assert(!count && n == 15);
  for (unsigned i = 1; i <= 6; ++i) {
    assert(s[i].op == s[i + 7].op && s[i].reg == s[i + 7].reg &&
           s[i].width == s[i + 7].width && s[i].condition == s[i + 7].condition &&
           s[i].operand == s[i + 7].operand && (s[i].reg & ZIRAN_ASM_IMMEDIATE));
  }
  return 1;
}

static void check_integer_pairs(void) {
  /* Uppercase spellings use the general parser and the same scalar encoder. */
  const char *a = "global main\nmain: mov r8, 4294967296\ncmp ah,255\nadc ax,-1\n"
                  "sbb r12d, 3+4\ntest ecx, 128\nxor rax,-128\nret\n";
  const char *b = "helper: MOV r8, 4294967296\nCMP ah,255\nADC ax,-1\n"
                  "SBB r12d, 3+4\nTEST ecx, 128\nXOR rax,-128\nret\n";
  ZiranNasmSource inputs[] = {{a, strlen(a), NULL}, {b, strlen(b), NULL}};
  int emitted = 0;
  ZiranAsmUnit unit = {38, &emitted, integer_pairs};
  char error[256];
  assert(ziran_asm_unit_nasm(inputs, 2, &unit, error, sizeof error));
  const char *bad[] = {"global main\nmain: mov al,256\nret\n",
                       "global main\nmain: cmp r8,4294967296\nret\n",
                       "global main\nmain: add eax,1,2\nret\n"};
  for (size_t i = 0; i < sizeof bad / sizeof *bad; ++i) {
    inputs[0] = (ZiranNasmSource){bad[i], strlen(bad[i]), NULL};
    assert(!ziran_asm_unit_nasm(inputs, 2, &unit, error, sizeof error));
    assert(strstr(error, "expanded line"));
  }
  assert(emitted == 1);
}

static int base_pairs(void *context, const ZiranAsmStep64 *s, size_t n,
                      const ZiranAsmSection *sections, size_t count) {
  ++*(int *)context;
  assert(count == 2 && n > 15 && (n & 1));
  assert(sections[0].size == 4 && sections[1].size == 4);
  assert(!memcmp(sections[0].bytes, sections[1].bytes, 4));
  for (size_t i = 1; i <= n / 2; ++i) {
    const ZiranAsmStep64 *other = s + i + n / 2;
    assert(s[i].op == other->op && s[i].reg == other->reg &&
           s[i].width == other->width && s[i].condition == other->condition &&
           s[i].operand == other->operand);
  }
  return 1;
}

static void check_base_pairs(void) {
  /* Case distinguishes direct pairs from general parsing in the pattern table. */
  const char *a = "global main\nmain: mov r8, [rsp + 128]\nmov [rbp - 128], r8w\n"
                  "lea r10, [r13]\nadd [r12 + 8], al\ncmp ah, [rbx]\nxor eax, ecx\n"
                  "movzx edx,byte [rdi+7]\nmovsx edx,word [rsi-4]\n"
                  "movsxd rax,dword [r13]\nmov qword [rbp-8],-1\n"
                  "cmp byte [r8],255\nadd dword [r9+12],-128\n"
                  "test word [r10],128\nmovzx ecx,al\nmovsx eax,dx\n"
                  "mov byte ptr [rdi],dl\nmovzx eax,byte [rax+rcx*2]\n"
                  "shl eax,3\nror r9,cl\nsar r11d,1\nrcl dl,1\n"
                  "mov r15, [r13 + r12 * 8 - 129]\nmov [rbx+rsi*2+127], r14w\n"
                  "lea r9, [r10 + rsp + 8]\nmov edx, [r15+rbp*1]\n"
                  "mov [r8+r11], dl\nmov eax, [rax+rcx*(2+2)]\n"
                  "mov eax, [rcx + rdx*4]\nmov [esp + 12], eax\n"
                  "movsd [rsp+8],xmm9\nmovss xmm3,[r9+r11*4]\n"
                  "mulsd xmm2,xmm1\naddss xmm4,dword [rsp]\n"
                  "subsd xmm1,[rbx-8]\ndivss xmm3,xmm4\n"
                  "maxsd xmm2,xmm3\nminss xmm1,xmm2\n"
                  ".done: ret\n"
                  "section .data\ndd main.done-main\n";
  const char *b = "helper: MOV r8, [rsp + 128]\nMOV [rbp - 128], r8w\n"
                  "LEA r10, [r13]\nADD [r12 + 8], al\nCMP ah, [rbx]\nXOR eax, ecx\n"
                  "MOVZX edx,byte [rdi+7]\nMOVSX edx,word [rsi-4]\n"
                  "MOVSXD rax,dword [r13]\nMOV qword [rbp-8],-1\n"
                  "CMP byte [r8],255\nADD dword [r9+12],-128\n"
                  "TEST word [r10],128\nMOVZX ecx,al\nMOVSX eax,dx\n"
                  "MOV byte ptr [rdi],dl\nMOVZX eax,byte [rax+rcx*2]\n"
                  "SHL eax,3\nROR r9,cl\nSAR r11d,1\nRCL dl,1\n"
                  "MOV r15, [r13 + r12 * 8 - 129]\nMOV [rbx+rsi*2+127], r14w\n"
                  "LEA r9, [r10 + rsp + 8]\nMOV edx, [r15+rbp*1]\n"
                  "MOV [r8+r11], dl\nMOV eax, [rax+rcx*(2+2)]\n"
                  "MOV eax, [rcx + rdx*4]\nMOV [esp + 12], eax\n"
                  "MOVSD [rsp+8],xmm9\nMOVSS xmm3,[r9+r11*4]\n"
                  "MULSD xmm2,xmm1\nADDSS xmm4,dword [rsp]\n"
                  "SUBSD xmm1,[rbx-8]\nDIVSS xmm3,xmm4\n"
                  "MAXSD xmm2,xmm3\nMINSS xmm1,xmm2\n"
                  ".done: ret\n"
                  "section .rodata\ndd helper.done-helper\n";
  ZiranNasmSource inputs[] = {{a, strlen(a), NULL}, {b, strlen(b), NULL}};
  int emitted = 0;
  ZiranAsmUnit unit = {38, &emitted, base_pairs};
  char error[256];
  assert(ziran_asm_unit_nasm(inputs, 2, &unit, error, sizeof error));
  const char *bad[] = {"global main\nmain: mov ah,[r12]\nret\n",
                       "global main\nmain: mov eax,[rsp + 2147483648]\nret\n",
                       "global main\nmain: mov eax,[rsp + 1]junk\nret\n",
                       "global main\nmain:\nmov eax,[rax+rcx*3]\nret\n",
                       "global main\nmain:\nmov eax,[rax+rcx*4+rdx]\nret\n",
                       "global main\nmain:\nmov eax,[rax+ecx*2]\nret\n",
                       "global main\nmain:\nmov eax,[rax+rdi*8]junk\nret\n",
                       "global main\nmain:\nmovsd xmm1,dword [rax]\nret\n",
                       "global main\nmain:\nmovss qword [rsp],xmm2\nret\n",
                       "global main\nmain:\nmulsd xmm0,ymm1\nret\n",
                       "global main\nmain:\naddsd xmm0,[r9+r10*3]\nret\n",
                       "global main\nmain: add rax,ebx\nret\n",
                       "global main\nmain: cmp byte [r8],256\nret\n",
                       "global main\nmain: movzx eax,dword [rax]\nret\n",
                       "global main\nmain: mov word [rdi],eax\nret\n"};
  for (size_t i = 0; i < sizeof bad / sizeof *bad; ++i) {
    inputs[0] = (ZiranNasmSource){bad[i], strlen(bad[i]), NULL};
    assert(!ziran_asm_unit_nasm(inputs, 2, &unit, error, sizeof error));
    assert(strstr(error, "expanded line"));
  }
  assert(emitted == 1);
}

static int local_jumps(void *context, const ZiranAsmStep64 *s, size_t n,
                       const ZiranAsmSection *sections, size_t count) {
  ++*(int *)context;
  assert(count == 2 && n == 7);
  for (unsigned i = 0; i < count; ++i) {
    assert(sections[i].size == 4 && !memcmp(sections[i].bytes, "\x0b\0\0\0", 4));
  }
  for (unsigned i = 1; i < 7; i += 3) {
    assert(s[i].op == ZIRAN_ASM_JUMP && s[i].condition == 5 && s[i].operand == i + 2);
    assert(s[i + 1].op == ZIRAN_ASM_JUMP && s[i + 1].condition == 16 &&
           s[i + 1].operand == i);
    assert(s[i + 2].op == ZIRAN_ASM_RETURN);
  }
  return 1;
}

static void check_local_jumps(void) {
  const char *a = "global main\nmain:\n.loop: jne .exit\njmp .loop\n.exit: ret\n"
                  "section .data\ndd main.exit-main.loop\n";
  const char *b = "global helper\nhelper:\n.loop: JNZ .exit\nJMP .loop\n.exit: ret\n"
                  "section .rodata\ndd helper.exit-helper.loop\n";
  ZiranNasmSource inputs[] = {{a, strlen(a), NULL}, {b, strlen(b), NULL}};
  int emitted = 0;
  ZiranAsmUnit unit = {33, &emitted, local_jumps};
  char error[256];
  assert(ziran_asm_unit_nasm(inputs, 2, &unit, error, sizeof error));
  /* Repeated local names in one unit must follow the latest scope. Mix
   * qualified and short spellings, including a reference before definition. */
  const char *both =
      "global main\nmain:\n.loop: jne .exit\njmp main.loop\n.exit: ret\n"
      "other_function:\n.loop: jne other_function.exit\njmp .loop\n.exit: ret\n"
      "section .data\ndd main.exit-main.loop\n"
      "section .rodata\ndd other_function.exit-other_function.loop\n";
  inputs[0] = (ZiranNasmSource){both, strlen(both), NULL};
  assert(ziran_asm_unit_nasm(inputs, 1, &unit, error, sizeof error));
  /* Equal FNV hashes must still resolve to separate scope owners. */
  const char *collision =
      "global main\nmain:\ncostarring:\n.loop: jne .exit\njmp .loop\n.exit: ret\n"
      "liquid:\n.loop: jne .exit\njmp .loop\n.exit: ret\n"
      "section .data\ndd costarring.exit-costarring.loop\n"
      "section .rodata\ndd liquid.exit-liquid.loop\n";
  inputs[0] = (ZiranNasmSource){collision, strlen(collision), NULL};
  assert(ziran_asm_unit_nasm(inputs, 1, &unit, error, sizeof error));
  const char *bad[] = {"global main\nmain:\n.exit equ 4\njmp .exit\n",
                       "global main\njmp equ 4\nmain: jmp .exit\n.exit: ret\n",
                       "global main\nmain: jmp .exit+1\n.exit: ret\n",
                       "global main\nmain: jmp .exit?\n.exit?: ret\n",
                       "global main\nmain: jmp .exit#\n.exit#: ret\n",
                       "global main\nmain: jbogus .exit\n.exit: ret\n"};
  for (size_t i = 0; i < sizeof bad / sizeof *bad; ++i) {
    inputs[0] = (ZiranNasmSource){bad[i], strlen(bad[i]), NULL};
    assert(!ziran_asm_unit_nasm(inputs, 1, &unit, error, sizeof error));
    assert(strstr(error, "expanded line") && strstr(error, ".exit"));
  }
  assert(emitted == 3);
}

static int named_calls(void *ctx, const ZiranAsmStep64 *s, size_t n,
                       const ZiranAsmSection *sections, size_t count) {
  ++*(int *)ctx;
  assert(n == 7 && count == 1 && sections[0].size == 4);
  assert(!memcmp(sections[0].bytes, "\x0f\0\0\0", 4));
  assert(s[1].op == ZIRAN_ASM_CALL && s[1].operand == 5);
  assert(s[2].op == ZIRAN_ASM_CALL && s[2].operand == 6);
  assert(s[3].op == ZIRAN_ASM_CALL && s[3].operand == 5);
  return 1;
}

static int weak_branches(void *ctx, const ZiranAsmStep64 *s, size_t n,
                         const ZiranAsmSection *sections, size_t count) {
  (void)sections;
  (void)count;
  ++*(int *)ctx;
  assert(n >= 5 && s[n - 1].op == ZIRAN_ASM_ABORT);
  for (size_t i = n - 4; i < n - 1; ++i) {
    assert(s[i].op == (i == n - 3 ? ZIRAN_ASM_CALL : ZIRAN_ASM_JUMP));
    assert(s[i].operand == n - 1);
  }
  return 1;
}

static void check_weak_branches(void) {
  const char *a = "global main\nextern missing:weak, other:weak\n"
                  "main: xor eax,eax\njne missing\ncall other\njmp missing\n";
  const char *b = "extern missing\n";
  ZiranNasmSource inputs[] = {{a, strlen(a), NULL}, {b, strlen(b), NULL}};
  int emitted = 0;
  ZiranAsmUnit unit = {10, &emitted, weak_branches};
  char error[256];
  assert(!ziran_asm_unit_nasm(inputs, 2, &unit, error, sizeof error));
  unit.version = 11;
  assert(ziran_asm_unit_nasm(inputs, 2, &unit, error, sizeof error));
  /* A strong use of an earlier weak import must still force resolution,
   * even for direct instructions that do not need native text patches. */
  unit.version = 45;
  const char *uses[] = {"call missing", "lea rax,[rel missing]",
                        "mov eax,[rel missing]"};
  for (size_t i = 0; i < sizeof uses / sizeof *uses; ++i) {
    char user[128];
    snprintf(user, sizeof user, "extern missing\nuser: %s\nret\n", uses[i]);
    inputs[1] = (ZiranNasmSource){user, strlen(user), NULL};
    assert(!ziran_asm_unit_nasm(inputs, 2, &unit, error, sizeof error));
    assert(strstr(error, "unresolved extern: missing"));
  }
  b = "extern missing\nsection .data\ndq missing\n";
  inputs[1] = (ZiranNasmSource){b, strlen(b), NULL};
  assert(!ziran_asm_unit_nasm(inputs, 2, &unit, error, sizeof error));
  assert(emitted == 1);
}

static int console_calls(void *ctx, const ZiranAsmStep64 *s, size_t n,
                         const ZiranAsmSection *sections, size_t count) {
  (void)sections;
  (void)count;
  ++*(int *)ctx;
  assert(n > 9 && s[n - 4].op == ZIRAN_ASM_GETCHAR);
  assert(s[n - 3].op == ZIRAN_ASM_RETURN && s[n - 2].op == ZIRAN_ASM_PUTCHAR);
  assert(s[n - 1].op == ZIRAN_ASM_RETURN);
  assert(s[1].operand == n - 4 && s[2].operand == n - 4 && s[3].operand == n - 2);
  assert(s[4].op == ZIRAN_ASM_TARGET && s[5].op == ZIRAN_ASM_JUMP);
  assert(s[5].operand == 7 && s[6].op == ZIRAN_ASM_ABORT);
  return 1;
}

static void check_console_calls(void) {
  const char *source = "global main\nextern getchar, putchar\nmain: call getchar\n"
                       "call getchar\ncall putchar\njmp rax\n";
  ZiranNasmSource input = {source, strlen(source), NULL};
  int emitted = 0;
  ZiranAsmUnit unit = {41, &emitted, console_calls};
  char error[256];
  assert(!ziran_asm_unit_nasm(&input, 1, &unit, error, sizeof error));
  unit.version = 42;
  assert(ziran_asm_unit_nasm(&input, 1, &unit, error, sizeof error));
  assert(emitted == 1);
}

static void check_named_calls(void) {
  const char *a =
      "global main\nextern helper\nmain: call .local\ncall helper\n"
      "CALL .local\n.done: ret\n.local: ret\nsection .data\ndd main.done-main\n";
  const char *b = "global helper\nhelper: ret\n";
  ZiranNasmSource inputs[] = {{a, strlen(a), NULL}, {b, strlen(b), NULL}};
  int emitted = 0;
  ZiranAsmUnit unit = {38, &emitted, named_calls};
  char error[256];
  assert(ziran_asm_unit_nasm(inputs, 2, &unit, error, sizeof error));
  const char *bad[] = {"global main\nmain: call helper+1\nret\nhelper: ret\n",
                       "global main\nhelper equ 3\nmain: call helper\nret\n",
                       "global main\ncall equ 3\nmain: call helper\nret\nhelper: ret\n",
                       "global main\nmain: call far\nret\nfar: ret\n",
                       "global main\nmain: call $123\nret\n$123: ret\n"};
  for (size_t i = 0; i < sizeof bad / sizeof *bad; ++i) {
    inputs[0] = (ZiranNasmSource){bad[i], strlen(bad[i]), NULL};
    assert(!ziran_asm_unit_nasm(inputs, 1, &unit, error, sizeof error));
    assert(strstr(error, "call "));
  }
  assert(emitted == 1);
}

static int relative_loads(void *ctx, const ZiranAsmStep64 *s, size_t n,
                          const ZiranAsmSection *sections, size_t count) {
  ++*(int *)ctx;
  assert(n == 10 && count == 2 && sections[0].size == 4 && sections[1].size == 4);
  /* Each pair uses a plain reference and the general expression parser. */
  for (unsigned i = 1; i < 9; i += 2) {
    assert(s[i].op == (i <= 3 ? ZIRAN_ASM_LEA : ZIRAN_ASM_LOAD));
    assert(s[i].width == (i == 1 || i == 7 ? 64 : 32));
    assert(s[i].op == s[i + 1].op && s[i].width == s[i + 1].width &&
           s[i].reg == s[i + 1].reg && s[i].operand == s[i + 1].operand);
    assert((uint32_t)s[i].operand == sections[1].base);
  }
  /* 64-bit and extended register pairs need REX, EAX does not. */
  assert(!memcmp(sections[0].bytes, "\x36\0\0\0", 4));
  return 1;
}

static void check_relative_loads(void) {
  const char *a =
      "global main\nextern datum\nmain: lea rdx, [rel datum]\n"
      "lea rdx, [rel datum+0]\nlea r9d,[rel datum]\nlea r9d,[rel datum+0]\n"
      "mov eax,[rel datum]\nmov eax,[rel datum+0]\nmov r12, [rel datum]\n"
      "mov r12, [rel datum+0]\n.done: ret\nsection .data\ndd main.done-main\n";
  const char *b = "global datum\nsection .data\ndatum: dd 42\n";
  ZiranNasmSource inputs[] = {{a, strlen(a), NULL}, {b, strlen(b), NULL}};
  int emitted = 0;
  ZiranAsmUnit unit = {38, &emitted, relative_loads};
  char error[256];
  if (!ziran_asm_unit_nasm(inputs, 2, &unit, error, sizeof error)) {
    fprintf(stderr, "%s\n", error);
    assert(0);
  }
  /* An imported absolute name can shadow any token of a relative load.
   * The direct path must let normal constant folding reject these inputs. */
  const char *bad[] = {"mov", "eax", "rel"};
  for (size_t i = 0; i < sizeof bad / sizeof *bad; ++i) {
    char provider[128], user[128];
    snprintf(provider, sizeof provider,
             "global %s,datum\n%s equ 42\n"
             "section .data\ndatum: dd 42\n",
             bad[i], bad[i]);
    snprintf(user, sizeof user,
             "global main\nextern %s,datum\n"
             "main: mov eax,[rel datum]\nret\n",
             bad[i]);
    inputs[0] = (ZiranNasmSource){provider, strlen(provider), NULL};
    inputs[1] = (ZiranNasmSource){user, strlen(user), NULL};
    assert(!ziran_asm_unit_nasm(inputs, 2, &unit, error, sizeof error));
    assert(strstr(error, "mov eax,[rel datum]"));
  }
  assert(emitted == 1);
}

static int measured_offsets(void *ctx, const ZiranAsmStep64 *s, size_t n,
                            const ZiranAsmSection *sections, size_t count) {
  ++*(int *)ctx;
  assert(n == 7 && s[3].op == ZIRAN_ASM_JUMP && s[3].operand == 4);
  /* Two five-byte moves and a five-byte near jump, then a one-byte RET. */
  assert(count == 1 && sections[0].size == 8 && sections[0].bytes);
  assert(!memcmp(sections[0].bytes, "\x0f\0\0\0\x10\0\0\0", 8));
  return 1;
}

static void check_measured_text(void) {
  const char *a =
      "section .data\ndd main.done-main,main.end-main\nsection .text\n"
      "global main\nmain: mov eax,42\nmov eax,42\njmp .done\n.done: ret\n.end: ret\n";
  const char *b = "helper: ret\n";
  ZiranNasmSource inputs[] = {{a, strlen(a), NULL}, {b, strlen(b), NULL}};
  int emitted = 0;
  ZiranAsmUnit unit = {33, &emitted, measured_offsets};
  char error[256];
  if (!ziran_asm_unit_nasm(inputs, 2, &unit, error, sizeof error)) {
    fprintf(stderr, "%s\n", error);
    assert(0);
  }
  const char *far = "global main\nmain: jmp short .exit\nalign 256\n.exit: ret\n";
  inputs[0] = (ZiranNasmSource){far, strlen(far), NULL};
  assert(!ziran_asm_unit_nasm(inputs, 1, &unit, error, sizeof error));
  assert(strstr(error, "relative offset out of range") && emitted == 1);
}

static void check_link(void) {
  const char *start = "global _start\n_start: mov eax,60\nsyscall\n";
  const char *ordinary = "global main\nmain: ret\n";
  ZiranNasmSource pair[] = {{ordinary, strlen(ordinary), NULL},
                            {start, strlen(start), NULL},
                            {ordinary, strlen(ordinary), NULL}};
  ZiranAsmUnit entry = {26, NULL, linked_start};
  assert(!ziran_asm_unit_nasm(pair, 2, &entry, NULL, 0));
  entry.version = 27;
  assert(ziran_asm_unit_nasm(pair, 2, &entry, NULL, 0));
  assert(ziran_asm_unit_nasm(pair + 1, 2, &entry, NULL, 0));
  const char *main_source = "extern helper, datum\nmain: mov eax,[rel datum]\ncall "
                            "helper\n.private: ret\nglobal main\n";
  const char *provider = "global helper, datum\nhelper: add eax,7\n.private: "
                         "ret\nsection .data\ndatum: dd 35\n";
  ZiranNasmSource inputs[] = {{provider, strlen(provider), NULL},
                              {main_source, strlen(main_source), NULL},
                              {provider, strlen(provider), NULL}};
  int emitted = 0;
  ZiranAsmUnit unit = {1, &emitted, linked};
  char error[256] = {0};
  for (int i = 0; i < 2; ++i) {
    if (!ziran_asm_unit_nasm(inputs + i, 2, &unit, error, sizeof error)) {
      fprintf(stderr, "%s\n", error);
    }
    assert(emitted == i + 1);
  }
  assert(!ziran_asm_unit_nasm(inputs, 3, &unit, error, sizeof error));
  assert(strstr(error, "duplicate global"));
  assert(!ziran_asm_unit_nasm(inputs + 1, 1, &unit, error, sizeof error));
  assert(strstr(error, "unresolved extern"));
  ZiranAsmIncludes file = {.path = "main.asm"};
  assert(!ziran_asm_unit_file(main_source, strlen(main_source), 1, &file, &unit, error,
                              sizeof error));
  assert(strstr(error, "unresolved extern"));
  inputs[0].source = "global helper\nhelper: add eax,7\n";
  inputs[0].length = strlen(inputs[0].source);
  assert(!ziran_asm_unit_nasm(inputs, 2, &unit, error, sizeof error));
  assert(strstr(error, "source boundary"));
  assert(emitted == 2);
  const char *caller = "extern lib.helper, datum\nmain: mov eax,[rel datum]\ncall "
                       "lib.helper\n.private: ret\nglobal main\n";
  const char *callee = "global lib.helper, datum\nlib:\n.helper: add eax,7\n.private: "
                       "ret\nsection .data\ndatum: dd 35\n";
  inputs[0] = inputs[2] = (ZiranNasmSource){callee, strlen(callee), NULL};
  inputs[1] = (ZiranNasmSource){caller, strlen(caller), NULL};
  assert(ziran_asm_unit_nasm(inputs, 2, &unit, error, sizeof error));
  assert(ziran_asm_unit_nasm(inputs + 1, 2, &unit, error, sizeof error));
  assert(emitted == 4);
  const char *missing = "global main\nmain: jmp .missing\n";
  inputs[0] = (ZiranNasmSource){missing, strlen(missing), NULL};
  assert(!ziran_asm_unit_nasm(inputs, 1, &unit, error, sizeof error));
  assert(strstr(error, "undefined local symbol (missing extern): main.missing"));
}

static int compound(void *ctx, const ZiranAsmStep64 *s, size_t n,
                    const ZiranAsmSection *sections, size_t count) {
  (void)ctx;
  (void)sections;
  assert(n == 14 && !count);
  assert(s[0].op == ZIRAN_ASM_MOV &&
         s[0].reg == (ZIRAN_ASM_TEMP | ZIRAN_ASM_IMMEDIATE) && s[0].operand == 42);
  assert(s[1].op == ZIRAN_ASM_STORE && s[1].width == 32);
  assert(s[2].op == ZIRAN_ASM_LOAD && s[3].op == ZIRAN_ASM_ADD &&
         s[4].op == ZIRAN_ASM_STORE);
  assert(s[5].op == ZIRAN_ASM_LOAD && s[6].op == ZIRAN_ASM_CMP);
  assert(s[9].op == ZIRAN_ASM_ADD && s[9].condition == ZIRAN_ASM_KEEP_CARRY);
  assert(s[11].op == ZIRAN_ASM_SUB && s[11].condition == ZIRAN_ASM_KEEP_CARRY);
  assert(s[7].op == ZIRAN_ASM_LOAD && s[8].op == ZIRAN_ASM_MOV && s[8].condition == 8);
  return 1;
}

static int shifts(void *ctx, const ZiranAsmStep64 *s, size_t n,
                  const ZiranAsmSection *sections, size_t count) {
  (void)ctx;
  (void)sections;
  assert(n == 6 && !count);
  assert(s[0].op == ZIRAN_ASM_SHL && s[0].operand == 1 &&
         s[0].reg == ZIRAN_ASM_IMMEDIATE);
  assert(s[1].op == ZIRAN_ASM_SHR && s[1].reg == 0 && s[1].operand == 1);
  assert(s[2].op == ZIRAN_ASM_LOAD && s[3].op == ZIRAN_ASM_SAR &&
         s[4].op == ZIRAN_ASM_STORE);
  return 1;
}

static int divisions(void *ctx, const ZiranAsmStep64 *s, size_t n,
                     const ZiranAsmSection *sections, size_t count) {
  (void)ctx;
  (void)sections;
  assert(n == 5 && !count);
  assert(s[0].op == ZIRAN_ASM_DIV && s[0].reg == 1 && s[0].width == 64);
  assert(s[1].op == ZIRAN_ASM_DIV && s[1].reg == 17 && s[1].width == 8);
  assert(s[2].op == ZIRAN_ASM_LOAD && s[3].op == ZIRAN_ASM_DIV &&
         s[3].reg == ZIRAN_ASM_TEMP && s[3].width == 32);
  return 1;
}

static int products(void *ctx, const ZiranAsmStep64 *s, size_t n,
                    const ZiranAsmSection *sections, size_t count) {
  (void)ctx;
  (void)sections;
  assert(n == 6 && !count);
  assert(s[0].op == ZIRAN_ASM_MOV && s[0].reg == 0 && s[0].operand == 1);
  assert(s[1].op == ZIRAN_ASM_IMUL && s[1].operand == 7 && s[1].width == 64);
  assert(s[2].op == ZIRAN_ASM_LOAD && s[3].op == ZIRAN_ASM_IMUL &&
         s[3].operand == ZIRAN_ASM_TEMP);
  assert(s[4].op == ZIRAN_ASM_IMUL && s[4].operand == 2);
  return 1;
}

static int queries(void *ctx, const ZiranAsmStep64 *s, size_t n,
                   const ZiranAsmSection *sections, size_t count) {
  (void)ctx;
  (void)sections;
  assert(n == 5 && !count);
  assert(s[0].op == ZIRAN_ASM_CPUID && s[1].op == ZIRAN_ASM_XGETBV);
  assert(s[2].op == ZIRAN_ASM_BT && s[2].reg == (ZIRAN_ASM_IMMEDIATE | 3) &&
         s[2].operand == 5);
  assert(s[3].op == ZIRAN_ASM_BT && s[3].reg == 0 && s[3].operand == 1);
  return 1;
}

static int conditional(void *ctx, const ZiranAsmStep64 *s, size_t n,
                       const ZiranAsmSection *sections, size_t count) {
  (void)ctx;
  (void)sections;
  assert(n == 10 && !count);
  assert(s[0].op == ZIRAN_ASM_LOAD && s[1].op == ZIRAN_ASM_CMOV && s[1].condition == 7);
  assert(s[2].op == ZIRAN_ASM_SET && s[2].condition == 2 && s[3].op == ZIRAN_ASM_STORE);
  assert(s[5].op == ZIRAN_ASM_NEG && s[7].op == ZIRAN_ASM_NOT &&
         s[8].op == ZIRAN_ASM_BSWAP);
  return 1;
}

static int exchanges(void *ctx, const ZiranAsmStep64 *s, size_t n,
                     const ZiranAsmSection *sections, size_t count) {
  (void)ctx;
  (void)sections;
  assert(n == 17 && !count);
  const int loads[] = {0, 3, 8};
  for (unsigned i = 0; i < 3; ++i) {
    const ZiranAsmStep64 *load = s + loads[i], *store = load + (i ? 3 : 2);
    assert(load->op == ZIRAN_ASM_LOAD && store->op == ZIRAN_ASM_STORE);
    assert(load->condition == ZIRAN_ASM_LOCKED && store->condition == ZIRAN_ASM_LOCKED);
    assert(load->operand == store->operand);
  }
  assert(s[4].reg == ZIRAN_ASM_SAVED && s[5].op == ZIRAN_ASM_ADD &&
         s[7].operand == ZIRAN_ASM_SAVED);
  assert(s[13].reg == ZIRAN_ASM_SAVED && s[14].operand == 16 && s[15].reg == 16);
  return 1;
}

static int strings(void *ctx, const ZiranAsmStep64 *s, size_t n,
                   const ZiranAsmSection *sections, size_t count) {
  (void)ctx;
  (void)sections;
  assert(n == 6 && !count);
  assert(s[0].op == ZIRAN_ASM_DIRECTION && s[0].operand == 1);
  assert(s[1].op == ZIRAN_ASM_MOVS && s[1].condition && s[1].width == 8);
  assert(s[2].op == ZIRAN_ASM_DIRECTION && !s[2].operand);
  assert(s[3].op == ZIRAN_ASM_STOS && s[3].condition && s[3].width == 32);
  assert(s[4].op == ZIRAN_ASM_LODS && !s[4].condition && s[4].width == 64);
  return 1;
}

static int compare_exchange(void *ctx, const ZiranAsmStep64 *s, size_t n,
                            const ZiranAsmSection *sections, size_t count) {
  (void)ctx;
  (void)sections;
  assert(n == 9 && !count);
  assert(s[0].op == ZIRAN_ASM_CARRY && !s[0].operand && s[1].op == ZIRAN_ASM_CARRY &&
         s[1].operand);
  assert(s[2].op == ZIRAN_ASM_LOAD && s[2].condition == ZIRAN_ASM_LOCKED);
  assert(s[4].op == ZIRAN_ASM_CMP && s[5].op == ZIRAN_ASM_WRITE_IF &&
         s[5].condition == 4);
  assert(s[6].op == ZIRAN_ASM_STORE && s[6].condition == ZIRAN_ASM_LOCKED);
  assert(s[7].op == ZIRAN_ASM_WRITE_IF && s[7].condition == 5 && s[7].reg == 0);
  return 1;
}

static int syscalls(void *ctx, const ZiranAsmStep64 *s, size_t n,
                    const ZiranAsmSection *sections, size_t count) {
  (void)ctx;
  (void)sections;
  assert(!count && n == 9);
  assert(s[3].op == ZIRAN_ASM_SYSCALL && s[3].condition && s[3].reg == 2 &&
         s[3].operand >> 32 == 1);
  assert((uint32_t)s[3].operand == 0x8000000fu);
  assert(!s[5].condition && s[5].reg == 255);
  assert(!s[7].condition && s[8].op == ZIRAN_ASM_ABORT);
  return 1;
}

static int xmm(void *ctx, const ZiranAsmStep64 *s, size_t n,
               const ZiranAsmSection *sections, size_t count) {
  (void)ctx;
  (void)sections;
  assert(!count && n == 8);
  assert(s[0].op == ZIRAN_ASM_XMM && s[0].condition == ZIRAN_XMM_XOR &&
         s[0].width == 128);
  assert(s[1].condition == (ZIRAN_XMM_FROM_INT | ZIRAN_XMM_GPR));
  assert(s[2].op == ZIRAN_ASM_LOAD && s[3].operand == ZIRAN_ASM_TEMP &&
         s[3].condition == (ZIRAN_XMM_MUL | ZIRAN_XMM_GPR));
  assert(s[4].condition == ZIRAN_XMM_EXTRACT && s[5].op == ZIRAN_ASM_STORE &&
         s[6].condition == ZIRAN_XMM_TRUNC);
  return 1;
}

static int fp_stack(void *ctx, const ZiranAsmStep64 *s, size_t n,
                    const ZiranAsmSection *sections, size_t count) {
  (void)ctx;
  (void)sections;
  assert(!count && n == 6);
  assert(s[0].op == ZIRAN_ASM_X87 && s[0].condition == ZIRAN_FP_LOAD &&
         s[0].width == 32 && ziran_asm_base(s[0].operand) == 4);
  assert(s[1].condition == ZIRAN_FP_ONE && s[2].condition == ZIRAN_FP_SUB &&
         s[2].reg == 1 && !s[2].operand);
  assert(s[3].condition == ZIRAN_FP_POP && s[4].condition == ZIRAN_FP_STORE &&
         s[4].width == 64);
  return 1;
}

static int signed_division(void *ctx, const ZiranAsmStep64 *s, size_t n,
                           const ZiranAsmSection *sections, size_t count) {
  (void)ctx;
  (void)sections;
  assert(n == 4 && !count);
  assert(s[0].op == ZIRAN_ASM_MOV && s[0].condition == (ZIRAN_ASM_SIGNED | 32));
  assert(s[1].op == ZIRAN_ASM_SIGN_HIGH && s[1].width == 64 && s[1].reg == 2);
  assert(s[2].op == ZIRAN_ASM_DIV && s[2].condition == ZIRAN_ASM_SIGNED &&
         s[2].reg == 1);
  return 1;
}

static int scanner(void *ctx, const ZiranAsmStep64 *s, size_t n,
                   const ZiranAsmSection *sections, size_t count) {
  (void)ctx;
  (void)sections;
  assert(n == 8 && !count);
  assert(s[0].condition == ZIRAN_XMM_SHUFFLE && s[0].operand == 0x1b01);
  assert(s[1].condition == ZIRAN_XMM_LOAD && ziran_asm_base(s[1].operand) == 7 &&
         s[1].width == 128);
  assert(s[2].condition == ZIRAN_XMM_EQ_BYTE && s[3].condition == ZIRAN_XMM_BYTE_MASK);
  assert(s[4].op == ZIRAN_ASM_SCAN && !s[4].condition && s[5].op == ZIRAN_ASM_SCAN &&
         s[5].condition);
  assert(s[6].condition == ZIRAN_XMM_STORE);
  return 1;
}

static int aligned_round(void *ctx, const ZiranAsmStep64 *s, size_t n,
                         const ZiranAsmSection *sec, size_t count) {
  (void)ctx;
  (void)sec;
  assert(n == 4 && !count);
  assert(s[0].condition == (ZIRAN_XMM_LOAD | ZIRAN_XMM_ALIGNED));
  assert(s[1].condition == (ZIRAN_XMM_ROUND_INT | ZIRAN_XMM_INT64));
  assert(s[2].condition == ZIRAN_XMM_ROUND_INT);
  return 1;
}

static int indirect(void *ctx, const ZiranAsmStep64 *s, size_t n,
                    const ZiranAsmSection *sec, size_t count) {
  (void)ctx;
  (void)sec;
  assert(n == 9 && !count);
  assert(s[0].op == ZIRAN_ASM_MOV && s[0].operand > 0x80000000u);
  assert(s[1].op == ZIRAN_ASM_TARGET && s[1].reg == 10);
  assert(s[2].op == ZIRAN_ASM_CALL && s[2].operand == 6);
  assert(s[6].condition == ZIRAN_ASM_TARGET_EQ && (uint32_t)s[6].operand == 0);
  assert(s[7].condition == ZIRAN_ASM_TARGET_EQ &&
         (s[7].operand >> 32) == s[0].operand && (uint32_t)s[7].operand == 4);
  assert(s[8].op == ZIRAN_ASM_ABORT);
  return 1;
}

/* The first forward reference names the last definition. Exercise odd
 * splits, aliases and a tree larger than the original step allocation. */
static int ordered_targets(void *ctx, const ZiranAsmStep64 *s, size_t n,
                           const ZiranAsmSection *sec, size_t count) {
  (void)sec;
  ++*(int *)ctx;
  assert(!count && n == 28 + 25 + 2 * 9 && s[28].op == ZIRAN_ASM_ABORT);
  assert(s[2].op == ZIRAN_ASM_CALL && s[2].operand == 29);
  for (unsigned i = 0; i <= 25; ++i) {
    uint64_t address = i ? s[0].operand - 24 + i : UINT64_C(0x80000000);
    for (unsigned miss = 0; miss < 2; ++miss) {
      /* A high-word alias must miss even when its low word is valid. */
      uint64_t query = address | ((uint64_t)miss << 32);
      size_t pc = s[2].operand;
      for (unsigned depth = 0;; ++depth) {
        assert(depth <= 7 && pc < n);
        if (s[pc].op == ZIRAN_ASM_ABORT) {
          assert(miss || i == 25);
          break;
        }
        assert(s[pc].op == ZIRAN_ASM_JUMP && depth < 7);
        uint32_t target = (uint32_t)s[pc].operand;
        uint64_t pivot = s[pc].operand >> 32;
        if (s[pc].condition == ZIRAN_ASM_TARGET_EQ) {
          if (query == pivot) {
            assert(!miss && i < 25 && target == (i ? i + 3 : 0));
            break;
          }
          ++pc;
        } else {
          assert(s[pc].condition == ZIRAN_ASM_TARGET_ABOVE);
          pc = query > pivot ? target : pc + 1;
        }
      }
    }
  }
  return 1;
}

static void check_ordered_targets(void) {
  char source[2048] = "global main\nmain: lea r10,[rel last]\ncall r10\nret\nalias:\n";
  size_t used = strlen(source);
  for (unsigned i = 1; i < 24; ++i) {
    used += snprintf(source + used, sizeof source - used, "f%u: ret\n", i);
  }
  used += snprintf(source + used, sizeof source - used, "last: ret\n");
  assert(used < sizeof source);
  int emitted = 0;
  ZiranAsmUnit unit = {17, &emitted, ordered_targets};
  assert(ziran_asm_unit_x86_64(source, used, 1, &unit, NULL, 0));
  assert(emitted == 1);
}

static int target_table(void *ctx, const ZiranAsmStep64 *s, size_t n,
                        const ZiranAsmSection *sec, size_t count) {
  (void)sec;
  unsigned destinations = *(unsigned *)ctx;
  *(unsigned *)ctx = 0;
  /* Entry jump, LEA, target snapshot, call, return and destinations. */
  unsigned guard = 5 + destinations;
  const ZiranAsmStep64 *header = &s[guard + 1];
  assert(!count && n == guard + 3 + destinations && s[guard].op == ZIRAN_ASM_ABORT);
  assert(s[3].op == ZIRAN_ASM_CALL && s[3].operand == guard + 1);
  assert(header->op == ZIRAN_ASM_JUMP && header->condition == ZIRAN_ASM_TARGET_TABLE);
  assert((header->operand >> 32) == destinations + 1 &&
         (uint32_t)header->operand == guard);
  for (unsigned i = 0; i <= destinations; ++i) {
    const ZiranAsmStep64 *entry = &header[1 + i];
    assert(entry->op == ZIRAN_ASM_JUMP && entry->condition == ZIRAN_ASM_TARGET_EQ);
    assert((uint32_t)entry->operand == (i ? i + 4 : 1));
    assert((entry->operand >> 32) ==
           (i ? s[1].operand - destinations + i : UINT64_C(0x80000000)));
  }
  return 1;
}

static void check_target_table(unsigned destinations) {
  char text[2048] = "global main\nmain: lea r10,[rel last]\ncall r10\nret\nalias:\n";
  size_t used = strlen(text);
  for (unsigned i = 1; i < destinations; ++i) {
    used += snprintf(text + used, sizeof text - used, "f%u: ret\n", i);
  }
  used += snprintf(text + used, sizeof text - used, "last: ret\n");
  assert(used < sizeof text);
  unsigned original = destinations;
  ZiranAsmUnit unit = {45, &destinations, target_table};
  ZiranNasmSource source = {text, used, NULL};
  for (; unit.version <= ZIRAN_ASM_UNIT_VERSION; unit.version++) {
    destinations = original;
    assert(ziran_asm_unit_nasm(&source, 1, &unit, NULL, 0));
    assert(destinations == 0);
  }
  assert(!ziran_asm_unit_nasm(&source, 1, &unit, NULL, 0));
  assert(destinations == 0);
}

static int rotates(void *ctx, const ZiranAsmStep64 *s, size_t n,
                   const ZiranAsmSection *sec, size_t count) {
  (void)ctx;
  (void)sec;
  assert(n == 9 && !count);
  assert(s[0].op == ZIRAN_ASM_ROL && s[0].operand == 1 && s[1].op == ZIRAN_ASM_ROR);
  assert(s[2].op == ZIRAN_ASM_RCL && s[3].op == ZIRAN_ASM_RCR);
  assert(s[4].op == ZIRAN_ASM_LOAD && s[5].op == ZIRAN_ASM_PUSH &&
         s[5].reg == ZIRAN_ASM_TEMP);
  assert(s[6].op == ZIRAN_ASM_POP && s[7].op == ZIRAN_ASM_STORE);
  return 1;
}

static int carries(void *ctx, const ZiranAsmStep64 *s, size_t n,
                   const ZiranAsmSection *sec, size_t count) {
  (void)ctx;
  (void)sec;
  assert(n == 9 && !count);
  assert(s[0].op == ZIRAN_ASM_CARRY && s[0].operand == 2);
  assert(s[1].op == ZIRAN_ASM_ADD && s[1].condition == ZIRAN_ASM_USE_CARRY);
  assert(s[3].op == ZIRAN_ASM_SUB && s[3].condition == ZIRAN_ASM_USE_CARRY);
  assert(s[5].op == ZIRAN_ASM_BT && s[5].condition == ZIRAN_ASM_BIT_RESET);
  assert(s[6].op == ZIRAN_ASM_JUMP && s[6].operand == 8);
  return 1;
}

static int packed_float(void *ctx, const ZiranAsmStep64 *s, size_t n,
                        const ZiranAsmSection *sec, size_t count) {
  (void)ctx;
  (void)sec;
  assert(n == 8 && !count);
  assert(s[0].condition == (ZIRAN_XMM_LOAD | ZIRAN_XMM_ALIGNED));
  assert(s[1].condition == ZIRAN_XMM_MUL_PS && s[1].operand == 16);
  assert(s[2].condition == ZIRAN_XMM_SHUF_PS && s[2].operand == 0x1b01);
  assert(s[3].condition == ZIRAN_XMM_ROUND_PS && s[4].condition == ZIRAN_XMM_PACK_I16);
  assert(s[5].condition == ZIRAN_XMM_UNPACK_8 && s[6].condition == ZIRAN_XMM_LT_PS);
  return 1;
}

static int packed_words(void *ctx, const ZiranAsmStep64 *s, size_t n,
                        const ZiranAsmSection *sec, size_t count) {
  (void)ctx;
  (void)sec;
  assert(n == 6 && !count && ZIRAN_XMM_PSRLDQ <= ZIRAN_XMM_KIND);
  assert(s[0].condition == (ZIRAN_XMM_LOAD | ZIRAN_XMM_ALIGNED));
  assert(s[1].condition == ZIRAN_XMM_PSHUFLW && s[1].operand == 0x1b10);
  assert(s[2].condition == ZIRAN_XMM_PMULLW && s[2].operand == 1);
  assert(s[3].condition == ZIRAN_XMM_PSRAW && s[3].operand == 0x0602);
  assert(s[4].condition == ZIRAN_XMM_PACKUSWB);
  return 1;
}

static int wide_products(void *ctx, const ZiranAsmStep64 *s, size_t n,
                         const ZiranAsmSection *sec, size_t count) {
  (void)ctx;
  (void)sec;
  assert(n == 4 && !count);
  assert(s[0].op == ZIRAN_ASM_LOAD && s[1].op == ZIRAN_ASM_PRODUCT &&
         s[1].reg == ZIRAN_ASM_TEMP && s[1].width == 64 && !s[1].condition);
  assert(s[2].op == ZIRAN_ASM_PRODUCT && s[2].reg == 16 && s[2].width == 8 &&
         s[2].condition == ZIRAN_ASM_SIGNED);
  return 1;
}

static int bit_strings(void *ctx, const ZiranAsmStep64 *s, size_t n,
                       const ZiranAsmSection *sec, size_t count) {
  (void)ctx;
  (void)sec;
  assert(n == 6 && !count);
  assert(s[0].op == ZIRAN_ASM_LOAD && s[0].condition == (ZIRAN_ASM_BIT_STRING | 1));
  assert(s[1].op == ZIRAN_ASM_BT && s[1].reg == ZIRAN_ASM_TEMP &&
         s[1].condition == ZIRAN_ASM_BIT_SET);
  assert(s[2].op == ZIRAN_ASM_STORE && s[2].condition == s[0].condition);
  assert(s[3].op == ZIRAN_ASM_LOAD && !s[3].condition && s[4].operand == 7);
  return 1;
}

static int double_shifts(void *ctx, const ZiranAsmStep64 *s, size_t n,
                         const ZiranAsmSection *sec, size_t count) {
  (void)ctx;
  (void)sec;
  assert(n == 3 && !count);
  assert(s[0].op == ZIRAN_ASM_SHL && s[0].condition == (ZIRAN_ASM_DOUBLE_SHIFT | 9) &&
         s[0].operand == 1);
  assert(s[1].op == ZIRAN_ASM_SHR && s[1].condition == (ZIRAN_ASM_DOUBLE_SHIFT | 3) &&
         s[1].reg == 15);
  return 1;
}

static int extended_vectors(void *ctx, const ZiranAsmStep64 *s, size_t n,
                            const ZiranAsmSection *sec, size_t count) {
  (void)ctx;
  (void)sec;
  assert(n == 6 && !count && ZIRAN_XMM_EXTENDED <= ZIRAN_XMM_KIND);
  assert(s[0].condition == ZIRAN_XMM_EXTENDED && s[0].operand == 0x21b02);
  assert(s[1].condition == (ZIRAN_XMM_LOAD | ZIRAN_XMM_ALIGNED));
  assert(s[2].condition == ZIRAN_XMM_EXTENDED && s[2].operand == 16);
  assert(s[3].operand == 0x10001 && s[4].operand == 0x31100);
  return 1;
}

static int wide_vectors(void *ctx, const ZiranAsmStep64 *s, size_t n,
                        const ZiranAsmSection *sec, size_t count) {
  (void)ctx;
  (void)sec;
  assert(n == 7 && !count);
  assert(s[0].op == ZIRAN_ASM_YMM && s[0].width == 32 &&
         s[0].condition == ZIRAN_XMM_LOAD && s[0].reg == 16);
  assert(s[1].condition == ZIRAN_XMM_ADD_PS && s[1].operand == 0x1001);
  assert(s[2].condition == ZIRAN_XMM_DIV_PS && s[2].operand == 0x0304);
  assert(s[3].condition == ZIRAN_YMM_FMA213 && s[3].operand == 0x0504);
  assert(s[4].condition == ZIRAN_YMM_ROUND && s[4].operand == 0x10101);
  assert(s[5].condition == ZIRAN_XMM_STORE && s[5].reg == 1);
  return 1;
}

int main(void) {
  const char *wide_src =
      "global main\nmain: vaddps ymm0,ymm1,[rsp]\nvdivps ymm3,ymm4,ymm3\nvfmadd213ps "
      "ymm2,ymm4,ymm5\nvroundps ymm1,ymm1,1\nvmovups [rsp],ymm1\nret\n";
  ZiranAsmUnit wide_unit = {25, NULL, wide_vectors};
  assert(!ziran_asm_unit_x86_64(wide_src, strlen(wide_src), 1, &wide_unit, NULL, 0));
  wide_unit.version = 26;
  assert(ziran_asm_unit_x86_64(wide_src, strlen(wide_src), 1, &wide_unit, NULL, 0));
  const char *ext_src =
      "global main\nmain: aeskeygenassist xmm1,xmm2,27\naesenc xmm0,[rsp]\naesenclast "
      "xmm0,xmm1\npclmulqdq xmm0,xmm0,17\nret\n";
  ZiranAsmUnit ext_unit = {24, NULL, extended_vectors};
  assert(!ziran_asm_unit_x86_64(ext_src, strlen(ext_src), 1, &ext_unit, NULL, 0));
  ext_unit.version = 25;
  assert(ziran_asm_unit_x86_64(ext_src, strlen(ext_src), 1, &ext_unit, NULL, 0));
  const char *pair_src = "global main\nmain: shld r8,r9,1\nshrd r15,rbx,cl\nret\n";
  ZiranAsmUnit pair_unit = {23, NULL, double_shifts};
  assert(!ziran_asm_unit_x86_64(pair_src, strlen(pair_src), 1, &pair_unit, NULL, 0));
  pair_unit.version = 24;
  assert(ziran_asm_unit_x86_64(pair_src, strlen(pair_src), 1, &pair_unit, NULL, 0));
  const char *bit_src =
      "global main\nmain: bts dword [rsp],ecx\nbt word [rsp],7\nret\n";
  ZiranAsmUnit bit_unit = {22, NULL, bit_strings};
  assert(!ziran_asm_unit_x86_64(bit_src, strlen(bit_src), 1, &bit_unit, NULL, 0));
  bit_unit.version = 23;
  assert(ziran_asm_unit_x86_64(bit_src, strlen(bit_src), 1, &bit_unit, NULL, 0));
  const char *wide_mul = "global main\nmain: mul qword [rsp]\nimul ah\nret\n";
  ZiranAsmUnit mul_unit = {21, NULL, wide_products};
  assert(!ziran_asm_unit_x86_64(wide_mul, strlen(wide_mul), 1, &mul_unit, NULL, 0));
  mul_unit.version = 22;
  assert(ziran_asm_unit_x86_64(wide_mul, strlen(wide_mul), 1, &mul_unit, NULL, 0));
  const char *words = "global main\nmain: pshuflw xmm2,[rsp],27\npmullw "
                      "xmm2,xmm1\npsraw xmm2,6\npackuswb xmm2,xmm2\nret\n";
  ZiranAsmUnit words_unit = {20, NULL, packed_words};
  assert(!ziran_asm_unit_x86_64(words, strlen(words), 1, &words_unit, NULL, 0));
  words_unit.version = 21;
  assert(ziran_asm_unit_x86_64(words, strlen(words), 1, &words_unit, NULL, 0));
  const char *simd4 =
      "global main\nmain: mulps xmm0,[rsp]\nshufps xmm0,xmm1,27\ncvtps2dq "
      "xmm0,xmm0\npackssdw xmm0,xmm0\npunpcklbw xmm0,xmm0\ncmpltps xmm1,xmm0\nret\n";
  ZiranAsmUnit simd_unit = {19, NULL, packed_float};
  assert(!ziran_asm_unit_x86_64(simd4, strlen(simd4), 1, &simd_unit, NULL, 0));
  simd_unit.version = 20;
  assert(ziran_asm_unit_x86_64(simd4, strlen(simd4), 1, &simd_unit, NULL, 0));
  const char *carry_code = "global main\nmain: cmc\nadc eax,1\nsbb [rsp-8],rax\nbtr "
                           "rax,63\njmp done\ntest eax,eax\ndone: ret\n";
  ZiranAsmUnit carry_unit = {18, NULL, carries};
  assert(
      !ziran_asm_unit_x86_64(carry_code, strlen(carry_code), 1, &carry_unit, NULL, 0));
  carry_unit.version = 19;
  assert(
      ziran_asm_unit_x86_64(carry_code, strlen(carry_code), 1, &carry_unit, NULL, 0));
  const char *rotation =
      "global main\nmain: rol eax,33\nror rax,cl\nrcl ax,1\nrcr "
      "al,cl\npush qword [rsp-8]\npop qword [rsp-8]\npause\nnop\nendbr64\nret\n";
  ZiranAsmUnit rotation_unit = {17, NULL, rotates};
  assert(
      !ziran_asm_unit_x86_64(rotation, strlen(rotation), 1, &rotation_unit, NULL, 0));
  rotation_unit.version = 18;
  assert(ziran_asm_unit_x86_64(rotation, strlen(rotation), 1, &rotation_unit, NULL, 0));
  const char *entry =
      "global main\nmain: lea r10,[rel dest]\ncall r10\nret\nalias:\ndest: ret\n";
  check_ordered_targets();
  check_target_table(1);
  check_target_table(32);
  ZiranAsmUnit indirect_unit = {16, NULL, indirect};
  assert(!ziran_asm_unit_x86_64(entry, strlen(entry), 1, &indirect_unit, NULL, 0));
  indirect_unit.version = 17;
  assert(ziran_asm_unit_x86_64(entry, strlen(entry), 1, &indirect_unit, NULL, 0));
  const char *round = "global main\nmain: movdqa xmm0,[rsp]\ncvtsd2si "
                      "rax,xmm0\ncvtss2si edx,xmm1\nret\n";
  ZiranAsmUnit rounded = {15, NULL, aligned_round};
  assert(!ziran_asm_unit_x86_64(round, strlen(round), 1, &rounded, NULL, 0));
  rounded.version = 16;
  assert(ziran_asm_unit_x86_64(round, strlen(round), 1, &rounded, NULL, 0));
  const char *scan = "global main\nmain: pshufd xmm1,xmm1,27\nmovdqu "
                     "xmm0,[rdi+rax]\npcmpeqb xmm0,xmm1\npmovmskb r9d,xmm0\nbsf "
                     "r9d,r9d\nbsr eax,r9d\nmovdqu [rdi],xmm0\nret\n";
  ZiranAsmUnit packed = {14, NULL, scanner};
  assert(!ziran_asm_unit_x86_64(scan, strlen(scan), 1, &packed, NULL, 0));
  packed.version = 15;
  assert(ziran_asm_unit_x86_64(scan, strlen(scan), 1, &packed, NULL, 0));
  const char *sd = "global main\nmain: cdqe\ncqo\nidiv rcx\nret\n";
  ZiranAsmUnit signed_unit = {13, NULL, signed_division};
  assert(!ziran_asm_unit_x86_64(sd, strlen(sd), 1, &signed_unit, NULL, 0));
  signed_unit.version = 14;
  assert(ziran_asm_unit_x86_64(sd, strlen(sd), 1, &signed_unit, NULL, 0));
  const char *fp = "global main\nmain: fld dword [rsp-8]\nfld1\nfsub st1,st0\nfstp "
                   "st0\nfstp qword [rsp-8]\nret\n";
  ZiranAsmUnit floating = {12, NULL, fp_stack};
  assert(!ziran_asm_unit_x86_64(fp, strlen(fp), 1, &floating, NULL, 0));
  floating.version = 13;
  assert(ziran_asm_unit_x86_64(fp, strlen(fp), 1, &floating, NULL, 0));
  const char *simd = "global main\nmain: xorpd xmm0,xmm0\ncvtsi2sd xmm1,eax\nmulsd "
                     "xmm1,[rsp-8]\nmovsd [rsp-8],xmm1\ncvttsd2si eax,xmm1\nret\n";
  ZiranAsmUnit scalar_sse = {11, NULL, xmm};
  assert(!ziran_asm_unit_x86_64(simd, strlen(simd), 1, &scalar_sse, NULL, 0));
  scalar_sse.version = 12;
  assert(ziran_asm_unit_x86_64(simd, strlen(simd), 1, &scalar_sse, NULL, 0));
  const char *sys =
      "global main\nmain: mov eax,1\nmov edi,2\nmov r10,rcx\nsyscall\nmov "
      "eax,39\n.join: syscall\nmov ah,0\nsyscall\nud2\n";
  ZiranAsmUnit process = {10, NULL, syscalls};
  assert(!ziran_asm_unit_x86_64(sys, strlen(sys), 1, &process, NULL, 0));
  process.version = 11;
  assert(ziran_asm_unit_x86_64(sys, strlen(sys), 1, &process, NULL, 0));
  const char *cmpx = "global main\nmain: clc\nstc\nlock cmpxchg [rax],ecx\nret\n";
  ZiranAsmUnit cas = {9, NULL, compare_exchange};
  assert(!ziran_asm_unit_x86_64(cmpx, strlen(cmpx), 1, &cas, NULL, 0));
  cas.version = 10;
  assert(ziran_asm_unit_x86_64(cmpx, strlen(cmpx), 1, &cas, NULL, 0));
  const char *str = "global main\nmain: std\nrep movsb\ncld\nrep stosd\nlodsq\nret\n";
  ZiranAsmUnit string_unit = {8, NULL, strings};
  assert(!ziran_asm_unit_x86_64(str, strlen(str), 1, &string_unit, NULL, 0));
  string_unit.version = 9;
  assert(ziran_asm_unit_x86_64(str, strlen(str), 1, &string_unit, NULL, 0));
  const char *ops8 = "global main\nmain: lock inc qword [rsp-8]\nlock xadd "
                     "[rax],eax\nxchg ecx,[rcx]\nxchg ah,al\nret\n";
  ZiranAsmUnit exchanged = {7, NULL, exchanges};
  assert(!ziran_asm_unit_x86_64(ops8, strlen(ops8), 1, &exchanged, NULL, 0));
  exchanged.version = 8;
  assert(ziran_asm_unit_x86_64(ops8, strlen(ops8), 1, &exchanged, NULL, 0));
  const char *writes = "global main\nmain: cmova r14,[rsp-8]\nsetc [rsp-1]\nneg byte "
                       "[rsp-1]\nnot ah\nbswap rax\nret\n";
  ZiranAsmUnit conditional_unit = {6, NULL, conditional};
  assert(!ziran_asm_unit_x86_64(writes, strlen(writes), 1, &conditional_unit, NULL, 0));
  conditional_unit.version = 7;
  assert(ziran_asm_unit_x86_64(writes, strlen(writes), 1, &conditional_unit, NULL, 0));
  const char *cpu = "global main\nmain: cpuid\nxgetbv\nbt ebx,5\nbt rax,rcx\nret\n";
  ZiranAsmUnit query = {5, NULL, queries};
  assert(!ziran_asm_unit_x86_64(cpu, strlen(cpu), 1, &query, NULL, 0));
  query.version = 6;
  assert(ziran_asm_unit_x86_64(cpu, strlen(cpu), 1, &query, NULL, 0));
  const char *mul =
      "global main\nmain: imul rax,rcx,7\nimul eax,[rsp-4]\nimul ax,dx\nret\n";
  ZiranAsmUnit product = {4, NULL, products};
  assert(!ziran_asm_unit_x86_64(mul, strlen(mul), 1, &product, NULL, 0));
  product.version = 5;
  assert(ziran_asm_unit_x86_64(mul, strlen(mul), 1, &product, NULL, 0));
  const char *divide = "global main\nmain: div rcx\ndiv ch\ndiv dword [rsp-4]\nret\n";
  ZiranAsmUnit divided = {3, NULL, divisions};
  assert(!ziran_asm_unit_x86_64(divide, strlen(divide), 1, &divided, NULL, 0));
  divided.version = 4;
  assert(ziran_asm_unit_x86_64(divide, strlen(divide), 1, &divided, NULL, 0));
  const char *shift =
      "global main\nmain: shl rax,65\nshr eax,cl\nsar word [rsp-2],1\nret\n";
  ZiranAsmUnit shifted = {2, NULL, shifts};
  assert(!ziran_asm_unit_x86_64(shift, strlen(shift), 1, &shifted, NULL, 0));
  shifted.version = 3;
  assert(ziran_asm_unit_x86_64(shift, strlen(shift), 1, &shifted, NULL, 0));
  const char *ops =
      "global main\nmain: mov dword [rsp-4],42\nadd dword [rsp-4],1\ncmp "
      "dword [rsp-4],43\nmovzx eax,byte [rsp-4]\ninc eax\ndec byte [rsp-4]\nret\n";
  ZiranAsmUnit arithmetic = {1, NULL, compound};
  assert(!ziran_asm_unit_x86_64(ops, strlen(ops), 1, &arithmetic, NULL, 0));
  arithmetic.version = 2;
  assert(ziran_asm_unit_x86_64(ops, strlen(ops), 1, &arithmetic, NULL, 0));
  check_link();
  check_local_jumps();
  check_weak_branches();
  check_console_calls();
  check_named_calls();
  check_relative_loads();
  check_measured_text();
  check_step_growth();
  check_patterns(0);
  check_patterns(1);
  check_pattern_bindings();
  check_expanded_imports();
  check_integer_pairs();
  check_base_pairs();
  check_linked_pool();
  const char *layout = ".text\n.globl main\nmain: movq addr(%rip),%rax\nmovl "
                       "%eax,buf+4(%rip)\nret\n.data\naddr: .quad item\n.section "
                       ".rodata\nitem: .long 42\n.bss\nbuf: .zero 16\n";
  int units = 0;
  ZiranAsmUnit unit = {1, &units, data};
  char problem[256] = {0};
  if (!ziran_asm_unit_x86_64(layout, strlen(layout), 0, &unit, problem,
                             sizeof problem)) {
    fprintf(stderr, "%s\n", problem);
  }
  assert(units == 1);
  const char *paths[] = {"main.arm.s",     "main.armv7.s", "main.arm32.s",
                         "main.aarch64.s", "main.arm64.s", "main.s"};
  for (int i = 0; i < 6; ++i) {
    ZiranAsmIncludes input = {.path = paths[i]};
    int result = ziran_asm_unit_file(layout, strlen(layout), 0, &input, &unit, problem,
                                     sizeof problem);
    assert(result == (i == 5));
    if (!result) {
      assert(strstr(problem, i < 3 ? "ARM32" : "AArch64"));
    }
  }
  assert(units == 2);
  const char *arm32 =
      "bx lr\nmain: mov r0,#8\n1: subs r0,r0,#1\ncmp r0,#0\nbne 1b\nbx lr\n";
  const char *arm64 =
      "ret\nmain: mov x0,#8\n1: subs x0,x0,#1\ncmp x0,#0\nb.ne 1b\nret\n";
  int callbacks = 0;
  ZiranAsmUnit target = {27, &callbacks, NULL};
  for (int i = 0; i < 5; ++i) {
    ZiranAsmIncludes input = {.path = paths[i]};
    const char *src = i < 3 ? arm32 : arm64;
    assert(ziran_asm_direct_file(src, strlen(src), 0, &input, &target, arm_stream,
                                 problem, sizeof problem));
    const char *modified = i < 3 ? "main: add r0,r1,r2,lsl r3\nbx lr\n"
                                 : "main: add x0,x1,x2,lsl #3\nret\n";
    int received = 0;
    ZiranAsmUnit shifted = {27, &received, NULL};
    assert(!ziran_asm_direct_file(modified, strlen(modified), 0, &input, &shifted,
                                  arm_modified, problem, sizeof problem));
    shifted.version = 28;
    assert(ziran_asm_direct_file(modified, strlen(modified), 0, &input, &shifted,
                                 arm_modified, problem, sizeof problem));
    assert(received == 1);
    const char *extended = "main: add x0,x1,w2,sxtw #4\nret\n";
    assert(!ziran_asm_direct_file(extended, strlen(extended), 0, &input, &shifted,
                                  arm_extended, problem, sizeof problem));
    shifted.version = 29;
    if (i >= 3) {
      assert(ziran_asm_direct_file(extended, strlen(extended), 0, &input, &shifted,
                                   arm_extended, problem, sizeof problem));
      assert(received == 2);
      const char *logical = "main: tst w1,#1\nands x0,x1,x2,ror #3\nret\n";
      assert(!ziran_asm_direct_file(logical, strlen(logical), 0, &input, &shifted,
                                    arm_logical, problem, sizeof problem));
      shifted.version = 30;
      assert(ziran_asm_direct_file(logical, strlen(logical), 0, &input, &shifted,
                                   arm_logical, problem, sizeof problem));
      assert(received == 3);
      const char *inverted = "main: mvn w0,w1,lsl #2\nbics x2,x1,x0\nret\n";
      assert(!ziran_asm_direct_file(inverted, strlen(inverted), 0, &input, &shifted,
                                    arm_inverted, problem, sizeof problem));
      shifted.version = 31;
      assert(ziran_asm_direct_file(inverted, strlen(inverted), 0, &input, &shifted,
                                   arm_inverted, problem, sizeof problem));
      assert(received == 4);
    }
    const char *division = i < 3 ? "main: sdivne r0,r1,r2\nudiv r0,r0,r1\nbx lr\n"
                                 : "main: sdiv x0,x1,x2\nudiv w0,w0,w1\nret\n";
    shifted.version = 31;
    received = 0;
    assert(!ziran_asm_direct_file(division, strlen(division), 0, &input, &shifted,
                                  arm_division, problem, sizeof problem));
    shifted.version = 32;
    assert(ziran_asm_direct_file(division, strlen(division), 0, &input, &shifted,
                                 arm_division, problem, sizeof problem));
    assert(received == 1);
    const char *fields = i < 3 ? "main: movt r1,#42\nsbfx r0,r1,#7,#5\nbx lr\n"
                               : "main: movk x1,#42,lsl #48\nsbfx x0,x1,#7,#5\nret\n";
    assert(!ziran_asm_direct_file(fields, strlen(fields), 0, &input, &shifted,
                                  arm_fields, problem, sizeof problem));
    shifted.version = 33;
    assert(ziran_asm_direct_file(fields, strlen(fields), 0, &input, &shifted,
                                 arm_fields, problem, sizeof problem));
    assert(received == 2);
    const char *bits = i < 3 ? "main: rev16ne r0,r1\nrevsh r0,r0\nbx lr\n"
                             : "main: rev16 x0,x1\nextr x0,x1,x2,#63\nret\n";
    assert(!ziran_asm_direct_file(bits, strlen(bits), 0, &input, &shifted, arm_bits,
                                  problem, sizeof problem));
    shifted.version = 34;
    assert(ziran_asm_direct_file(bits, strlen(bits), 0, &input, &shifted, arm_bits,
                                 problem, sizeof problem));
    assert(received == 3);
    const char *products = i < 3 ? "main: smlalne r0,r1,r2,r3\nmls r1,r0,r2,r3\nbx lr\n"
                                 : "main: smaddl x0,w2,w3,x1\numulh x0,x1,x2\nret\n";
    assert(!ziran_asm_direct_file(products, strlen(products), 0, &input, &shifted,
                                  arm_products, problem, sizeof problem));
    shifted.version = 35;
    assert(ziran_asm_direct_file(products, strlen(products), 0, &input, &shifted,
                                 arm_products, problem, sizeof problem));
    assert(received == 4);
    if (i < 3) {
      const char *nz =
          "main: umlalsne r0,r1,r2,r3\nteq r0,r1\nmovs r0,#4,#2\nmovs r0,#1\nbx lr\n";
      assert(!ziran_asm_direct_file(nz, strlen(nz), 0, &input, &shifted,
                                    arm_partial_flags, problem, sizeof problem));
      shifted.version = 36;
      assert(ziran_asm_direct_file(nz, strlen(nz), 0, &input, &shifted,
                                   arm_partial_flags, problem, sizeof problem));
      assert(received == 5);
      const char *shifts = "main: lslsne r0,r1,r2\ntst r0,r1,lsr #32\nrrxs r0,r1\nadd "
                           "r0,r0,r1,rrx\nbx lr\n";
      assert(!ziran_asm_direct_file(shifts, strlen(shifts), 0, &input, &shifted,
                                    arm_shift_flags, problem, sizeof problem));
      shifted.version = 37;
      assert(ziran_asm_direct_file(shifts, strlen(shifts), 0, &input, &shifted,
                                   arm_shift_flags, problem, sizeof problem));
      assert(received == 6);
    }
    const char *carry = i < 3 ? "main: adcsne r0,r1,r2\nrsc r0,r1,r2,lsl #1\nbx lr\n"
                              : "main: adcs x0,x1,x2\nngc w0,w1\nret\n";
    shifted.version = 37;
    received = 0;
    assert(!ziran_asm_direct_file(carry, strlen(carry), 0, &input, &shifted, arm_carry,
                                  problem, sizeof problem));
    shifted.version = 38;
    assert(ziran_asm_direct_file(carry, strlen(carry), 0, &input, &shifted, arm_carry,
                                 problem, sizeof problem));
    assert(received == 1);
    const char *extension =
        i < 3 ? "main: sxtabne r0,r1,r2,ror #8\nuxth r1,r0,ror #24\nbx lr\n"
              : "main: smin x0,x1,#-128\numax w1,w0,w2\nret\n";
    received = 0;
    assert(!ziran_asm_direct_file(extension, strlen(extension), 0, &input, &shifted,
                                  arm_extension, problem, sizeof problem));
    shifted.version = 39;
    assert(ziran_asm_direct_file(extension, strlen(extension), 0, &input, &shifted,
                                 arm_extension, problem, sizeof problem));
    assert(received == 1);
    if (i >= 3) {
      const char *cc = "main: ccmp x0,#31,#15,hs\nccmn w1,wzr,#5,lo\nret\n";
      received = 0;
      assert(!ziran_asm_direct_file(cc, strlen(cc), 0, &input, &shifted, arm_ccmp,
                                    problem, sizeof problem));
      shifted.version = 40;
      assert(ziran_asm_direct_file(cc, strlen(cc), 0, &input, &shifted, arm_ccmp,
                                   problem, sizeof problem));
      assert(received == 1);
    }
    if (i < 3) {
      const char *halves = "main: pkhbt r0,r1,r2,lsl #31\npkhtb r0,r1,r2,asr #32\n"
                           "uxtb16 r0,r2,ror #24\nsxtab16ne r0,r1,r2,ror #8\nbx lr\n";
      received = 0;
      shifted.version = 40;
      assert(!ziran_asm_direct_file(halves, strlen(halves), 0, &input, &shifted,
                                    arm_halves, problem, sizeof problem));
      shifted.version = 41;
      assert(ziran_asm_direct_file(halves, strlen(halves), 0, &input, &shifted,
                                   arm_halves, problem, sizeof problem));
      assert(received == 1);
      const char *high = "main: smmulr r0,r1,r2\nsmmlarne r0,r1,r2,r3\n"
                         "smmls r0,r1,r2,r3\numaal r0,r3,r1,r2\nbx lr\n";
      received = 0;
      shifted.version = 42;
      assert(!ziran_asm_direct_file(high, strlen(high), 0, &input, &shifted,
                                    arm_high_words, problem, sizeof problem));
      shifted.version = 43;
      assert(ziran_asm_direct_file(high, strlen(high), 0, &input, &shifted,
                                   arm_high_words, problem, sizeof problem));
      assert(received == 1);
      const char *dsp = "main: smulbb r0,r1,r2\nsmlabtne r0,r1,r2,r3\n"
                        "smlaltb r0,r3,r1,r2\nsmultt r0,r1,r2\nsmulwb r0,r1,r2\n"
                        "smlawt r0,r1,r2,r3\nmrs r4,APSR\nmsr APSR_nzcvq,r5\n"
                        "msr APSR_g,r5\nmsr APSR_nzcvqg,r5\nbx lr\n";
      received = 0;
      assert(!ziran_asm_direct_file(dsp, strlen(dsp), 0, &input, &shifted,
                                    arm_dsp_words, problem, sizeof problem));
      shifted.version = 44;
      assert(ziran_asm_direct_file(dsp, strlen(dsp), 0, &input, &shifted, arm_dsp_words,
                                   problem, sizeof problem));
      assert(received == 1);
      const char *packed = "main: sadd8 r0,r1,r2\nuhasx r0,r1,r2\n"
                           "uqadd16 r0,r1,r2\nit ne\nselne r0,r1,r2\nbx lr\n";
      received = 0;
      shifted.version = 45;
      assert(!ziran_asm_direct_file(packed, strlen(packed), 0, &input, &shifted,
                                    arm_lanes, problem, sizeof problem));
      shifted.version = 46;
      assert(ziran_asm_direct_file(packed, strlen(packed), 0, &input, &shifted,
                                   arm_lanes, problem, sizeof problem));
      assert(received == 1);
      const char *reduce = "main: smuad r0,r1,r2\nsmladxne r0,r1,r2,r3\n"
                           "smusd r0,r1,r2\nsmlsldx r0,r3,r1,r2\n"
                           "usad8 r0,r1,r2\nusada8 r0,r1,r2,r3\nbx lr\n";
      received = 0;
      assert(!ziran_asm_direct_file(reduce, strlen(reduce), 0, &input, &shifted,
                                    arm_reductions, problem, sizeof problem));
      shifted.version = 47;
      assert(ziran_asm_direct_file(reduce, strlen(reduce), 0, &input, &shifted,
                                   arm_reductions, problem, sizeof problem));
      assert(received == 1);
      const char *sat = ".arm\nmain: qadd r0,r1,r2\nqdsub r0,r1,r2\n"
                        "ssat r0,#32,r2,asr #32\nusat r0,#0,r2,lsl #31\n"
                        "ssat16 r0,#16,r2\nusat16 r0,#15,r2\nbx lr\n";
      received = 0;
      assert(!ziran_asm_direct_file(sat, strlen(sat), 0, &input, &shifted,
                                    arm_saturate, problem, sizeof problem));
      shifted.version = 48;
      assert(ziran_asm_direct_file(sat, strlen(sat), 0, &input, &shifted,
                                   arm_saturate, problem, sizeof problem));
      assert(received == 1);
    }
    const char *invalid[] = {"ssat r0,#0,r1\nbx lr\n",
                             "usat r0,#32,r1\nbx lr\n",
                             "ssat16 r0,#17,r1\nbx lr\n",
                             "usat16 r0,#8,r1,lsl #2\nbx lr\n",
                             ".thumb\nssat r0,#2,r1,asr #32\nbx lr\n",
                             "qadd r0,r1,pc\nbx lr\n",
                             "smlald r0,r0,r1,r2\nbx lr\n",
                             "smusdx pc,r1,r2\nbx lr\n",
                             "smlsd r0,r1,r2\nbx lr\n",
                             "usad8 r0,r1,r2,r3\nbx lr\n",
                             "usada8 r0,r1,r2\nbx lr\n",
                             "it ne\nseleq r0,r1,r2\nbx lr\n",
                             "it eq\n",
                             "it eq\nit ne\nselne r0,r1,r2\n",
                             "sel r0,r1,pc\nbx lr\n",
                             "uqadd8 r0,r1,#1\nbx lr\n",
                             "shsax r1,r2\nbx lr\n",
                             "mrs r0,cpsr\nbx lr\n",
                             "msr apsr_nzcvq,#1\nbx lr\n",
                             "smlabb r0,r1,r2\nbx lr\n",
                             "smlaltt r0,r0,r1,r2\nbx lr\n",
                             "smulwb r0,r1,pc\nbx lr\n",
                             "umaal r0,r0,r1,r2\nbx lr\n",
                             "smmul r0,r1,pc\nbx lr\n",
                             "smmulr r0,r1,r2,r3\nbx lr\n",
                             "smmls r0,r1,r2\nbx lr\n",
                             "pkhbt r0,r1,r2,lsl #32\nbx lr\n",
                             "pkhtb r0,r1,r2,asr #0\nbx lr\n",
                             "pkhtb r0,r1,r2,asr #33\nbx lr\n",
                             "pkhtb r0,r1,r2,lsl #1\nbx lr\n",
                             "pkhbt r0,r1,pc\nbx lr\n",
                             "uxtb16 r0,r1,ror #4\nbx lr\n",
                             "sxtab16 r1,sp,r1\nbx lr\n",
                             "ccmp x1,#32,#0,eq\nret\n",
                             "ccmn w1,w2,#16,ne\nret\n",
                             "ccmp x1,w2,#0,hi\nret\n",
                             "ccmn sp,x1,#0,vs\nret\n",
                             "ccmp x0,x1,#0,bad\nret\n",
                             "ccmn x1,x2,#0\nret\n",
                             "sxtb r0,r1,ror #7\nbx lr\n",
                             "uxth r0,r1,ror #32\nbx lr\n",
                             "uxtab r0,sp,r1\nbx lr\n",
                             "smin x0,x1,#-129\nret\n",
                             "smax w0,w1,#128\nret\n",
                             "umin x0,x1,#256\nret\n",
                             "umax x0,w1,x2\nret\n",
                             "adc r0,r1,#256,#2\nbx lr\n",
                             "adc r0,r1,#1,#32\nbx lr\n",
                             "adc r0,r1,#1,#3\nbx lr\n",
                             "adc r0,r1,r2,#2\nbx lr\n",
                             ".thumb\nadc r0,r1,#4,#2\nbx lr\n",
                             "adc x0,x1,#1\nret\n",
                             "adcs w0,w1,w2,lsl #1\nret\n",
                             "sbcs x0,x1,w2\nret\n",
                             "ngcs x30,x1\nret\n",
                             "neg x0,w1,sxtw\nret\n",
                             "rsc r0,sp,r1\nbx lr\n",
                             "rrxs r0,r1,#2\nbx lr\n",
                             "lsls r0,r1,#32\nbx lr\n",
                             "rors r0,r1,sp\nbx lr\n",
                             "ands r0,r1,#4,rrx\nbx lr\n",
                             "tst r0,r1,asr #33\nbx lr\n",
                             "add r0,r1,#3,rrx\nbx lr\n",
                             "movs r0,#4,#3\nbx lr\n",
                             "mvns r0,#256,#2\nbx lr\n",
                             "tst r1,r2,#2\nbx lr\n",
                             "muls r0,r1,#1\nbx lr\n",
                             "umulls r0,r0,r1,r2\nbx lr\n",
                             "smlals r0,r1,sp,r2\nbx lr\n",
                             "umull r0,r0,r1,r2\nbx lr\n",
                             "smlal r0,lr,r1,r2\nbx lr\n",
                             "mla r0,r1,#2,r3\nbx lr\n",
                             "mls r0,r1,r2\nbx lr\n",
                             "madd w0,w1,w2,x3\nret\n",
                             "smulh w0,w1,w2\nret\n",
                             "umull x0,x1,w2\nret\n",
                             "umaddl w0,w1,w2,w3\nret\n",
                             "smnegl x30,w1,w2\nret\n",
                             "mneg x0,x1,sp\nret\n",
                             "rev32 w0,w1\nret\n",
                             "rev64 w0,w1\nret\n",
                             "clz x0,w1\nret\n",
                             "rbit x30,x1\nret\n",
                             "cnt x0,sp\nret\n",
                             "extr x0,x1,x2,#64\nret\n",
                             "extr w0,w1,x2,#1\nret\n",
                             "rev16 r0,sp\nbx lr\n",
                             "revsh r0,r1,r2\nbx lr\n",
                             "clz r14,r0\nbx lr\n",
                             "movk w0,#1,lsl #32\nret\n",
                             "movn x0,#1,lsl #4\nret\n",
                             "movz x0,#65536\nret\n",
                             "movt r0,#-1\nbx lr\n",
                             "movw r0,#65536\nbx lr\n",
                             "bfi r0,r1,#30,#3\nbx lr\n",
                             "ubfx r0,r1,#0,#0\nbx lr\n",
                             "bfc r14,#1,#4\nbx lr\n",
                             "bfm w0,w1,#1,#32\nret\n",
                             "sbfiz x0,x1,#63,#2\nret\n",
                             "bfxil x0,w1,#1,#1\nret\n",
                             "ubfx x0,x1,#0,#0\nret\n",
                             "bfc x0,#64,#1\nret\n",
                             "udiv x0,x1,w2\nret\n",
                             "sdiv x30,x1,x2\nret\n",
                             "sdiv x0,x1,#2\nret\n",
                             "udiv r0,r1,r2,lsl #1\nbx lr\n",
                             "sdiv r0,r1,sp\nbx lr\n",
                             "udiv r0,r1,#2\nbx lr\n",
                             "bic x0,x1,#5\nret\n",
                             "mvn x0,w1\nret\n",
                             "orn x0,x1,x2,ror #64\nret\n",
                             "tst x0,w1\nret\n",
                             "ands x0,x1,w2,uxtw\nret\n",
                             "tst x0,x1,lsr #64\nret\n",
                             "add x0,x1,x2,sxtw\nret\n",
                             "sub x0,x1,w2,uxtx\nret\n",
                             "add x0,x1,w2,sxth #5\nret\n",
                             "add x0,x1,w2,uxt\nret\n",
                             "and x0,x1,w2,uxtw\nret\n",
                             "mov x0,w1,uxtw\nret\n",
                             "sxtw w0,w1\nret\n",
                             "uxtb x30,w1\nret\n",
                             "add w0,w1,w2,lsl #32\nret\n",
                             "add x0,x1,x2,ror #1\nret\n",
                             "add r0,r1,r2,lsl sp\nbx lr\n",
                             "add x0,x1,#1,lsl #3\nret\n",
                             "b unknown\n",
                             "mov w0,x1\nret\n",
                             "mov r14,#0\nbx lr\n",
                             "mov x30,#0\nret\n",
                             ".data\n.word 1\n",
                             "main: tbz w1,#32,main\nret\n",
                             "main: tbnz x1,#64,main\nret\n",
                             "main: cbnz sp,main\nret\n",
                             "csel w0,x1,w2,eq\nret\n",
                             "cset x0,al\nret\n",
                             "cset x30,eq\nret\n",
                             "lsl w0,w1,#32\nret\n",
                             "lsrv x0,x1,#2\nret\n",
                             "ror x0,w1,x2\nret\n",
                             "asr x0,x1,sp\nret\n",
                             "lsl r0,r1,#32\nbx lr\n",
                             "ror r0,r1,#32\nbx lr\n"};
    for (unsigned j = 0; j < sizeof invalid / sizeof *invalid; j++) {
      assert(!ziran_asm_direct_file(invalid[j], strlen(invalid[j]), 0, &input, &shifted,
                                    arm_stream, problem, sizeof problem));
      assert(strstr(problem, i < 3 ? "ARM32" : "AArch64"));
    }
    assert(callbacks == i + 1);
  }
  const char *unknown = ".text\n.globl main\nmain: movl absent(%rip),%eax\nret\n";
  assert(!ziran_asm_unit_x86_64(unknown, strlen(unknown), 0, &unit, problem,
                                sizeof problem));
  assert(units == 2);
  const char *local = "global main\nmain: call helper\nret\nhelper: call main\nret\n";
  const char *missing = "global main\nmain: call missing\nret\n";
  const char *last = "global main\nmain: call main\n";
  int emitted = 0;
  ZiranAsmFlow64 targets = {2, &emitted, calls};
  assert(!ziran_asm_flow64_x86_64(local, strlen(local), 1, &targets, NULL, 0));
  targets.version = 3;
  assert(ziran_asm_flow64_x86_64(local, strlen(local), 1, &targets, NULL, 0));
  assert(!ziran_asm_flow64_x86_64(missing, strlen(missing), 1, &targets, NULL, 0));
  assert(!ziran_asm_flow64_x86_64(last, strlen(last), 1, &targets, NULL, 0));
  assert(emitted == 1);
  const char *mem = "global main\nmain: push rax\nmov [rsp],eax\nmov "
                    "eax,[rsp+rcx*2-4]\nlea rdx,[rsp+8]\npop rcx\nret\n";
  ZiranAsmFlow64 transfer = {2, NULL, memory};
  char detail[256] = {0};
  int ok =
      ziran_asm_flow64_x86_64(mem, strlen(mem), 1, &transfer, detail, sizeof detail);
  if (!ok) {
    fprintf(stderr, "%s\n", detail);
  }
  assert(ok);
  const char *full =
      "global main\nmain: mov rax,0x123456789abcdef0\nadd rax,-1\nmov eax,ecx\nret\n";
  check(full, 1, 0);
  ZiranAsmFlow64 sink = {1, NULL, wide};
  assert(ziran_asm_flow64_x86_64(full, strlen(full), 1, &sink, NULL, 0));
  const char *source = "global main\nmain: mov ax,123\nmov ah,al\nret\n";
  check(source, 1, 0);
  char error[512] = {0};
  ZiranAsmFlow flow = {2, NULL, narrow};
  assert(ziran_asm_flow_x86_64(source, strlen(source), 1, &flow, error, sizeof error));
  check("global main\nmain: mov eax,3\n.again: sub eax,1\ncmp eax,0\njne .again\njmp "
        ".done\n.dead: xor eax,eax\n.done: ret\n",
        1, 1);
  check(".text\n.globl main\nmain: movl $3,%eax\n.Lagain: subl $1,%eax\ncmpl "
        "$0,%eax\njne .Lagain\njmp .Ldone\n.Ldead: xorl %eax,%eax\n.Ldone: ret\n",
        0, 1);
  check("global main\nmain: jmp .missing\n", 1, 0);
  check("global main\nmain: jmp .end+1\n.end: ret\n", 1, 0);
  check("global main\nmain: jne .end,eax\n.end: ret\n", 1, 0);
  check("global main\nmain: jmp missing\n", 1, 0);
  check("global main\nmain: mov eax,[rax]\nret\n", 1, 0);
  check("global main\nmain: call main\nret\n", 1, 0);
  return 0;
}
