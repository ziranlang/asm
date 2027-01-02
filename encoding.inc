/* x86 encodings for 16-, 32- and 64-bit code. The parser supplies Intel operand order.
 */
#include "encoding.h"
#include <string.h>

typedef struct {
  unsigned char *bytes;
  int n, disp, imm, mode, address, intel;
} X86Output;

static int x86_fits32(int64_t v) {
  return v >= INT32_MIN && v <= INT32_MAX;
}

static int x86_small(Operand a) {
  return !a.symbol && a.value >= -128 && a.value <= 127;
}

/* The 16-bit address map has four pairs and four single registers. There
 * is no scale field. The direct-address form shares rm=6 with BP. */
static int x86_rm16(Operand a) {
  int base = a.base, index = a.index;
  if (index >= 0 && (base < 0 || base == 6 || base == 7)) {
    int old = base;
    base = index;
    index = old;
  }
  if (a.scale != 1) {
    return -1;
  }
  if (index < 0) {
    return base < 0    ? 6
           : base == 3 ? 7
           : base == 5 ? 6
           : base == 6 ? 4
           : base == 7 ? 5
                       : -1;
  }
  if ((base != 3 && base != 5) || (index != 6 && index != 7)) {
    return -1;
  }
  return (base == 5 ? 2 : 0) + (index == 7);
}

static int x86_valid(Operand a, int mode) {
  switch (a.kind) {
  case NONE:
  case IMM:
    return 1;
  case REG:
    if (mode != 64 && (a.width == 64 || (a.reg >= 8 && a.reg < 16) ||
                       (a.width == 8 && a.reg >= 4 && a.reg < 8))) {
      return 0;
    }
    /* 4..7 are SPL through DIL. AH through BH have separate IDs 16..19. */
    return a.reg >= 0 && (a.reg < 16 || (a.width == 8 && a.reg < 20)) &&
           (a.width == 8 || a.width == 16 || a.width == 32 || a.width == 64);
  case ST:
    return a.reg >= 0 && a.reg < 8 && a.width == 80;
  case SEG:
    return a.reg >= 0 && a.reg < 6 && a.width == 16;
  case CTRLREG:
  case DBGREG:
  case TESTREG:
    return a.reg >= 0 && a.reg <= 8 && a.width == (mode == 64 ? 64 : 32);
  case TMM:
    return mode == 64 && a.reg >= 0 && a.reg < 8 && a.width == 8192;
  case BNDREG:
    return a.reg >= 0 && a.reg < 4 && a.width == 128;
  case KREG:
  case MM:
    return a.reg >= 0 && a.reg < 8 && a.width == 64;
  case XMM:
    return a.reg >= 0 && a.reg < (mode == 64 ? 32 : 8) &&
           (a.width == 128 || a.width == 256 || a.width == 512);
  case MEM: {
    int address = a.address ? a.address : mode;
    if ((mode != 64 && (address == 64 || a.base >= 8 || a.index >= 8)) ||
        (mode == 64 && address == 16)) {
      return 0;
    }
    if (address == 16) {
      return x86_rm16(a) >= 0 && a.value >= INT16_MIN && a.value <= UINT16_MAX;
    }
    return a.base >= -1 && a.base <= 16 && a.index >= -1 && a.index < 16 &&
           a.index != 4 && !(a.base == 16 && a.index >= 0) &&
           (a.scale == 1 || (a.index < 0 && (a.scale == 0 || a.scale == -1)) ||
            (a.index >= 0 && (a.scale == 2 || a.scale == 4 || a.scale == 8))) &&
           (x86_fits32(a.value) ||
            (address == 32 && a.value >= 0 && a.value <= UINT32_MAX));
  }
  }
  return 0;
}

static int x86_mem(Operand a, int width) {
  return a.kind == MEM && (a.width <= 0 || a.width == width);
}

static int x86_rm(Operand a, int width) {
  return (a.kind == REG && a.width == width) || x86_mem(a, width);
}

static int x86_id(Operand r) {
  return r.kind == REG && r.reg >= 16 ? r.reg - 12 : r.reg;
}

static void x86_little(X86Output *o, uint64_t value, int size) {
  for (int i = 0; i < size; i++) {
    o->bytes[o->n++] = (unsigned char)value;
    value >>= 8;
  }
}

/* width is the effective operand size, including sign extension of imm32. */
static int x86_immediate(X86Output *o, Operand a, int size, int width) {
  if (a.kind != IMM || (a.symbol && size < 2)) {
    return 0;
  }
  if ((size == 1 && (a.value < -128 || a.value > 255)) ||
      (size == 2 && (a.value < -32768 || a.value > 65535)) ||
      (size == 4 &&
       (a.value < INT32_MIN ||
        a.value > (width == 64 ? (int64_t)INT32_MAX : (int64_t)UINT32_MAX)))) {
    return 0;
  }
  o->imm = o->n;
  x86_little(o, a.value, size);
  return 1;
}

static int x86_low_byte(Operand r) {
  return r.kind == REG && r.width == 8 && r.reg >= 4 && r.reg <= 7;
}

/* Opcode bytes are written most significant first. Legacy prefixes precede REX. */
static int x86_opcode(X86Output *o, int prefix, int width, unsigned opcode, Operand reg,
                      Operand rm) {
  int b = rm.kind == MEM ? rm.base : x86_id(rm);
  int x = rm.kind == MEM ? rm.index : -1;
  int rex = (width == 64 ? 8 : 0) | (x86_id(reg) >= 8 ? 4 : 0) | (x >= 8 ? 2 : 0) |
            (b >= 8 && b < 16);
  if (prefix) {
    o->bytes[o->n++] = prefix;
  }
  if ((width == 16 && o->mode != 16) || (width == 32 && o->mode == 16)) {
    o->bytes[o->n++] = 0x66;
  }
  if (rex || x86_low_byte(reg) || x86_low_byte(rm)) {
    if (o->mode != 64 || (reg.kind == REG && reg.reg >= 16) ||
        (rm.kind == REG && rm.reg >= 16)) {
      return 0;
    }
    o->bytes[o->n++] = 0x40 | rex;
  }
  if (opcode > 0xffff) {
    o->bytes[o->n++] = opcode >> 16;
  }
  if (opcode > 0xff) {
    o->bytes[o->n++] = opcode >> 8;
  }
  o->bytes[o->n++] = opcode;
  return 1;
}

static int x86_plus_reg(X86Output *o, int width, unsigned opcode, Operand r) {
  return x86_opcode(o, 0, width, opcode + (x86_id(r) & 7), (Operand){0}, r);
}

static int x86_address(X86Output *o, Operand reg, Operand rm) {
  int field = (x86_id(reg) & 7) << 3;
  if (rm.kind != MEM) {
    o->bytes[o->n++] = 0xc0 | field | (x86_id(rm) & 7);
    return 1;
  }
  if (o->address == 16) {
    int direct = rm.base < 0 && rm.index < 0;
    int id = x86_rm16(rm);
    int mod = direct                             ? 0
              : rm.symbol || rm.value || id == 6 ? (x86_small(rm) ? 1 : 2)
                                                 : 0;
    o->bytes[o->n++] = (mod << 6) | field | id;
    if (direct || mod) {
      o->disp = o->n;
      x86_little(o, rm.value, mod == 1 ? 1 : 2);
    }
    return 1;
  }
  int base = rm.base, index = rm.index;
  int rip = base == 16, no_base = base < 0;
  int sib = !rip && ((no_base && o->mode == 64) || index >= 0 || (base & 7) == 4);
  int mod = 0, size = 0;
  if (rip || no_base) {
    size = 4;
  } else if (rm.symbol || rm.value || (base & 7) == 5) {
    size = x86_small(rm) ? 1 : 4;
    mod = size == 1 ? 1 : 2;
  }
  o->bytes[o->n++] = (mod << 6) | field | (sib ? 4 : (rip || no_base) ? 5 : base & 7);
  if (sib) {
    int scale = rm.scale == 8 ? 3 : rm.scale == 4 ? 2 : rm.scale == 2 ? 1 : 0;
    o->bytes[o->n++] =
        (scale << 6) | ((index < 0 ? 4 : index & 7) << 3) | (no_base ? 5 : base & 7);
  }
  if (size) {
    o->disp = o->n;
    x86_little(o, rm.value, size);
  }
  return 1;
}

static int x86_modrm(X86Output *o, int prefix, int width, unsigned opcode, Operand reg,
                     Operand rm) {
  return x86_opcode(o, prefix, width, opcode, reg, rm) && x86_address(o, reg, rm);
}

static int x86_group(X86Output *o, int width, int opcode, int digit, Operand rm) {
  return x86_modrm(o, 0, width, opcode, (Operand){.reg = digit}, rm);
}

static int x86_condition(const char *suffix) {
  /* Negated spellings toggle the low bit of the condition code. PE and
   * PO are aliases in their own right and do not accept an N prefix. */
  int invert = *suffix == 'n';
  suffix += invert;
  if (!*suffix) {
    return -1;
  }
  if (!suffix[1]) {
    static const unsigned char single[256] = {
        ['o'] = 1, ['b'] = 3, ['c'] = 3,  ['e'] = 5,  ['z'] = 5,
        ['a'] = 8, ['s'] = 9, ['p'] = 11, ['l'] = 13, ['g'] = 16};
    int code = single[(unsigned char)*suffix];
    return code ? (code - 1) ^ invert : -1;
  }
  if (suffix[2]) {
    return -1;
  }
  if (suffix[1] == 'e') {
    switch (*suffix) {
    case 'a':
      return 3 ^ invert;
    case 'b':
      return 6 ^ invert;
    case 'g':
      return 13 ^ invert;
    case 'l':
      return 14 ^ invert;
    case 'p':
      return invert ? -1 : 10;
    }
  }
  return !invert && *suffix == 'p' && suffix[1] == 'o' ? 11 : -1;
}

static int x86_fixed(X86Output *o, const char *op) {
  static const struct {
    const char *name;
    int width, opcode;
  } sized[] = {{"cbw", 16, 0x98},    {"cbtw", 16, 0x98},   {"cwde", 32, 0x98},
               {"cwtl", 32, 0x98},   {"cdqe", 64, 0x98},   {"cltq", 64, 0x98},
               {"cwd", 16, 0x99},    {"cwtd", 16, 0x99},   {"cdq", 32, 0x99},
               {"cltd", 32, 0x99},   {"cqo", 64, 0x99},    {"cqto", 64, 0x99},
               {"pushfw", 16, 0x9c}, {"pushfd", 32, 0x9c}, {"pushfl", 32, 0x9c},
               {"pushfq", 64, 0x9c}, {"pushf", 0, 0x9c},   {"popfw", 16, 0x9d},
               {"popfd", 32, 0x9d},  {"popfl", 32, 0x9d},  {"popfq", 64, 0x9d},
               {"popf", 0, 0x9d},    {"retw", 16, 0xc3},   {"retl", 32, 0xc3},
               {"retq", 64, 0xc3},   {"leavew", 16, 0xc9}, {"leavel", 32, 0xc9},
               {"leaveq", 64, 0xc9}};

  for (size_t i = 0; i < sizeof sized / sizeof *sized; ++i) {
    if (strcmp(op, sized[i].name)) {
      continue;
    }
    int w = sized[i].width;
    if (sized[i].opcode >= 0x9c) {
      if ((w == 32 && o->mode == 64) || (w == 64 && o->mode != 64)) {
        return 0;
      }
      if (w == 64) {
        w = 0;
      }
    }
    return x86_opcode(o, 0, w, sized[i].opcode, (Operand){0}, (Operand){0});
  }

  /* Fixed encodings in instruction-stream order. */
  static const struct {
    const char *name;
    unsigned code;
  } fixed[] = {
      {"ret", 0xc3},           {"nop", 0x90},           {"clc", 0xf8},
      {"stc", 0xf9},           {"cmc", 0xf5},           {"cld", 0xfc},
      {"std", 0xfd},           {"sahf", 0x9e},          {"lahf", 0x9f},
      {"leave", 0xc9},         {"pause", 0xf390},       {"syscall", 0x0f05},
      {"endbr32", 0xf30f1efb}, {"endbr64", 0xf30f1efa}, {"lfence", 0x0faee8},
      {"mfence", 0x0faef0},    {"sfence", 0x0faef8},    {"cpuid", 0x0fa2},
      {"rdtsc", 0x0f31},       {"rdtscp", 0x0f01f9},    {"rdpmc", 0x0f33},
      {"xgetbv", 0x0f01d0},    {"ud2", 0x0f0b},         {"int3", 0xcc},
      {"int1", 0xf1},          {"emms", 0x0f77},        {"vzeroupper", 0xc5f877},
      {"vzeroall", 0xc5fc77},  {"wait", 0x9b},          {"fwait", 0x9b},
      {"fnop", 0xd9d0},        {"fchs", 0xd9e0},        {"fabs", 0xd9e1},
      {"ftst", 0xd9e4},        {"fxam", 0xd9e5},        {"fld1", 0xd9e8},
      {"fldl2t", 0xd9e9},      {"fldl2e", 0xd9ea},      {"fldpi", 0xd9eb},
      {"fldlg2", 0xd9ec},      {"fldln2", 0xd9ed},      {"fldz", 0xd9ee},
      {"f2xm1", 0xd9f0},       {"fyl2x", 0xd9f1},       {"fptan", 0xd9f2},
      {"fpatan", 0xd9f3},      {"fxtract", 0xd9f4},     {"fprem1", 0xd9f5},
      {"fdecstp", 0xd9f6},     {"fincstp", 0xd9f7},     {"fprem", 0xd9f8},
      {"fyl2xp1", 0xd9f9},     {"fsqrt", 0xd9fa},       {"fsincos", 0xd9fb},
      {"frndint", 0xd9fc},     {"fscale", 0xd9fd},      {"fsin", 0xd9fe},
      {"fcos", 0xd9ff},        {"fucompp", 0xdae9},     {"fcompp", 0xded9},
      {"fnclex", 0xdbe2},      {"fninit", 0xdbe3},      {"fclex", 0x9bdbe2},
      {"finit", 0x9bdbe3}};

  for (size_t i = 0; i < sizeof fixed / sizeof *fixed; i++) {
    if (!strcmp(op, fixed[i].name)) {
      unsigned code = fixed[i].code;
      for (int shift = 24; shift >= 0; shift -= 8) {
        if (code >> shift) {
          o->bytes[o->n++] = (unsigned char)(code >> shift);
        }
      }
      return 1;
    }
  }
  return 0;
}

static int x86_shift_digit(const char *op) {
  if (*op != 's' && *op != 'r') return -1;
  static const char *const shifts[] = {"rol", "ror", "rcl", "rcr",
                                       "shl", "shr", "sal.alt", "sar"};
  if (!strcmp(op, "sal")) {
    return 4;
  }
  for (int i = 0; i < 8; i++) {
    if (shifts[i] && !strcmp(op, shifts[i])) {
      return i;
    }
  }
  return -1;
}

/* Far memory pointers contain a selector after the 16/32/64-bit offset.
 * Far immediate operands are encoded offset first, regardless of syntax.
 * Two independent symbolic fields would need distinct assembler fixups. */
static int x86_frame_control(X86Output *o, const char *op, Operand d, Operand s) {
  int enter = !strncmp(op, "enter", 5), iret = !strncmp(op, "iret", 4);
  int call = !strncmp(op, "lcall", 5), jump = !strncmp(op, "ljmp", 4);
  const char *suffix = op + (enter || call ? 5 : 4);
  int width = !*suffix ? (enter ? o->mode : o->mode == 16 ? 16 : 32)
              : !strcmp(suffix, "w") ? 16
              : !strcmp(suffix, "d") || !strcmp(suffix, "l") ? 32
              : !strcmp(suffix, "q") ? 64 : 0;
  if (!width || (width == 64 && o->mode != 64)) return 0;
  Operand none = {0};
  if (enter) {
    return (width != 32 || o->mode != 64) && !d.symbol && !s.symbol &&
           x86_opcode(o, 0, width == 64 ? 0 : width, 0xc8, none, none) &&
           x86_immediate(o, d, 2, 16) && x86_immediate(o, s, 1, 8);
  }
  if (call || jump) {
    if (d.kind == MEM && s.kind == NONE) {
      if (!*suffix && d.width > 0) width = d.width - 16;
      return (width == 16 || width == 32 || (width == 64 && o->mode == 64)) &&
             x86_mem(d, width + 16) && x86_group(o, width, 0xff, call ? 3 : 5, d);
    }
    return o->mode != 64 && !d.symbol && !s.symbol &&
           x86_opcode(o, 0, width, call ? 0x9a : 0xea, none, none) &&
           x86_immediate(o, d, width / 8, width) && x86_immediate(o, s, 2, 16);
  }
  if (s.kind != NONE || (iret && d.kind != NONE)) return 0;
  return x86_opcode(o, 0, width, iret ? 0xcf : d.kind == NONE ? 0xcb : 0xca, none, none) &&
         (d.kind == NONE || x86_immediate(o, d, 2, 16));
}

static int x86_unary(X86Output *o, const char *op, Operand a) {
  int w = a.width;
  if (op[0] == 'j' || !strcmp(op, "call")) {
    int call = op[0] == 'c', jump = !strcmp(op, "jmp");
    if (!w) {
      w = o->mode;
    }
    if (w != 16 && w != (o->mode == 64 ? 64 : 32)) {
      return 0;
    }
    int prefix_width = w == 64 ? 0 : w;
    if (a.kind != IMM) {
      return (jump || call) && x86_rm(a, w) &&
             x86_group(o, prefix_width, 0xff, call ? 2 : 4, a);
    }
    int cc = x86_condition(op + 1);
    if (!call && !jump && cc < 0) {
      return 0;
    }
    return x86_opcode(o, 0, prefix_width,
                      call   ? 0xe8
                      : jump ? 0xe9
                             : 0x0f80 + cc,
                      (Operand){0}, (Operand){0}) &&
           x86_immediate(o, a, w == 16 ? 2 : 4, w);
  }
  if (!strncmp(op, "set", 3)) {
    int cc = x86_condition(op + 3);
    return cc >= 0 && x86_rm(a, 8) && x86_group(o, 8, 0x0f90 + cc, 0, a);
  }
  if (!strcmp(op, "ret") || !strcmp(op, "int")) {
    int ret = op[0] == 'r';
    if (ret && w && w != 16 && w != (o->mode == 64 ? 64 : 32)) {
      return 0;
    }
    return x86_opcode(o, 0, w == 64 ? 0 : w, ret ? 0xc2 : 0xcd, (Operand){0},
                      (Operand){0}) &&
           x86_immediate(o, a, ret ? 2 : 1, ret ? 16 : 8);
  }
  if (!strcmp(op, "rdrand") || !strcmp(op, "rdseed")) {
    return a.kind == REG && w >= 16 && x86_group(o, w, 0x0fc7, op[2] == 'r' ? 6 : 7, a);
  }
  if (a.kind == MEM) {
    static const struct {
      const char *name;
      int prefix, code, digit, bits;
    } memory[] = {{"prefetchnta", 0, 0x0f18, 0, 8}, {"prefetcht0", 0, 0x0f18, 1, 8},
                  {"prefetcht1", 0, 0x0f18, 2, 8},  {"prefetcht2", 0, 0x0f18, 3, 8},
                  {"prefetchw", 0, 0x0f0d, 1, 8},   {"prefetchwt1", 0, 0x0f0d, 2, 8},
                  {"ldmxcsr", 0, 0x0fae, 2, 32},    {"stmxcsr", 0, 0x0fae, 3, 32},
                  {"clflush", 0, 0x0fae, 7, 8},     {"clflushopt", 0x66, 0x0fae, 7, 8},
                  {"clwb", 0x66, 0x0fae, 6, 8},     {"cmpxchg8b", 0, 0x0fc7, 1, 64},
                  {"cmpxchg16b", 0, 0x0fc7, 1, 128}};

    for (size_t i = 0; i < sizeof memory / sizeof *memory; ++i) {
      if (!strcmp(op, memory[i].name)) {
        return x86_mem(a, memory[i].bits) &&
               x86_modrm(o, memory[i].prefix, memory[i].bits == 128 ? 64 : 0,
                         memory[i].code, (Operand){.reg = memory[i].digit}, a);
      }
    }
    if (!strcmp(op, "nop")) {
      return (w <= 0 || w == 16 || w == 32 || w == 64) && x86_group(o, w, 0x0f1f, 0, a);
    }
  }
  if (!strcmp(op, "push") || !strcmp(op, "pop")) {
    int pop = op[1] == 'o';
    if (!w) {
      w = o->mode;
    }
    if (w != 16 && w != (o->mode == 64 ? 64 : 32)) {
      return 0;
    }
    int width = w == 64 ? 0 : w;
    if (!pop && a.kind == IMM) {
      int small = x86_small(a);
      return x86_opcode(o, 0, width, small ? 0x6a : 0x68, (Operand){0}, (Operand){0}) &&
             x86_immediate(o, a,
                           small     ? 1
                           : w == 16 ? 2
                                     : 4,
                           w);
    }
    return x86_rm(a, w) &&
           (a.kind == REG ? x86_plus_reg(o, width, pop ? 0x58 : 0x50, a)
                          : x86_group(o, width, pop ? 0x8f : 0xff, pop ? 0 : 6, a));
  }
  if (!strcmp(op, "bswap")) {
    return a.kind == REG && w >= 16 && x86_plus_reg(o, w, 0x0fc8, a);
  }
  if (!x86_rm(a, w) || (w != 8 && w != 16 && w != 32 && w != 64)) {
    return 0;
  }
  /* AT&T permits an omitted count of one. */
  int shift = x86_shift_digit(op);
  if (shift >= 0) {
    return x86_group(o, w, 0xd0 + (w != 8), shift, a);
  }
  static const char *const names[] = {"inc", "dec",  "not", "neg",
                                      "mul", "imul", "div", "idiv"};
  for (int i = 0; i < 8; i++) {
    if (!strcmp(op, names[i])) {
      if (i < 2 && o->mode != 64 && a.kind == REG && w != 8) {
        return x86_plus_reg(o, w, i ? 0x48 : 0x40, a);
      }
      return x86_group(o, w, (i < 2 ? 0xfe : 0xf6) + (w != 8), i, a);
    }
  }
  return 0;
}

static int x86_mov_imm(X86Output *o, Operand d, Operand s, int w, int absolute) {
  if (absolute && (w != 64 || d.kind != REG)) {
    return 0;
  }
  if (d.kind == REG && (w != 64 || absolute || s.symbol || !x86_fits32(s.value))) {
    return x86_plus_reg(o, w, w == 8 ? 0xb0 : 0xb8, d) && x86_immediate(o, s, w / 8, w);
  }
  return x86_group(o, w, w == 8 ? 0xc6 : 0xc7, 0, d) &&
         x86_immediate(o, s, w == 64 ? 4 : w / 8, w);
}

/* Group 1 ALU operations share the same selector in register and immediate forms. */
static int x86_alu_digit(const char *op) {
  switch (*op) {
  case 'a':
    if (!strcmp(op, "add")) return 0;
    if (!strcmp(op, "adc")) return 2;
    if (!strcmp(op, "and")) return 4;
    break;
  case 'o': return !strcmp(op, "or") ? 1 : -1;
  case 's':
    if (!strcmp(op, "sbb")) return 3;
    if (!strcmp(op, "sub")) return 5;
    break;
  case 'x': return !strcmp(op, "xor") ? 6 : -1;
  case 'c': return !strcmp(op, "cmp") ? 7 : -1;
  case 't': return !strcmp(op, "test") ? 8 : -1;
  case 'm': return !strcmp(op, "mov") ? 9 : -1;
  }
  return -1;
}

static int x86_alu(X86Output *o, int digit, Operand d, Operand s, int w, int load) {
  int wide = w != 8, test = digit == 8, mov = digit == 9;
  if (s.kind == IMM) {
    if (mov) {
      return x86_mov_imm(o, d, s, w, 0);
    }
    /* A sign-extended byte is also often written in unsigned hex. */
    if (!s.symbol && (w == 16 || w == 32)) {
      int64_t modulus = INT64_C(1) << w;
      if (s.value >= modulus - 128 && s.value < modulus) s.value -= modulus;
    }
    if (!test && wide && x86_small(s)) {
      return x86_group(o, w, 0x83, digit, d) && x86_immediate(o, s, 1, w);
    }
    int size = w == 64 ? 4 : w / 8;
    if (d.kind == REG && d.reg == 0) {
      return x86_opcode(o, 0, w, (test ? 0xa8 : digit * 8 + 4) + wide, (Operand){0},
                        d) &&
             x86_immediate(o, s, size, w);
    }
    return x86_group(o, w, (test ? 0xf6 : 0x80) + wide, test ? 0 : digit, d) &&
           x86_immediate(o, s, size, w);
  }
  if (!x86_rm(s, w)) {
    return 0;
  }
  int code = (mov ? 0x88 : test ? 0x84 : digit * 8) + wide;
  if (s.kind == REG && !load) {
    return x86_modrm(o, 0, w, code, s, d);
  }
  return d.kind == REG && x86_modrm(o, 0, w, test ? code : code + 2, d, s);
}

static int x86_shift(X86Output *o, int digit, Operand d, Operand s, int w) {
  if (s.kind == REG && s.reg == 1 && s.width == 8 && d.width > 0) {
    return x86_group(o, w, 0xd2 + (w != 8), digit, d);
  }
  if (s.kind != IMM) {
    return 0;
  }
  if (!s.symbol && s.value == 1) {
    return x86_group(o, w, 0xd0 + (w != 8), digit, d);
  }
  return x86_group(o, w, 0xc0 + (w != 8), digit, d) && x86_immediate(o, s, 1, 8);
}

static int x86_scalar(X86Output *o, const char *op, Operand d, Operand s, Operand t, int digit) {
  int w = d.width;
  if (d.kind == MEM && w <= 0 && s.kind == REG) {
    w = s.width;
  }
  if ((w != 8 && w != 16 && w != 32 && w != 64) || !x86_rm(d, w)) {
    return 0;
  }
  if (!strcmp(op, "shld") || !strcmp(op, "shrd")) {
    int cl = t.kind == REG && t.width == 8 && t.reg == 1;
    return w >= 16 && s.kind == REG && s.width == w &&
           x86_modrm(o, 0, w, (op[2] == 'l' ? 0x0fa4 : 0x0fac) + cl, s, d) &&
           (cl || x86_immediate(o, t, 1, 8));
  }
  if (!strcmp(op, "imul")) {
    if (d.kind != REG || w == 8) {
      return 0;
    }
    if (s.kind == IMM && t.kind == NONE) {
      t = s;
      s = d;
    }
    if (!x86_rm(s, w)) {
      return 0;
    }
    if (t.kind == NONE) {
      return x86_modrm(o, 0, w, 0x0faf, d, s);
    }
    int small = x86_small(t);
    int size = small ? 1 : w == 16 ? 2 : 4;
    return x86_modrm(o, 0, w, small ? 0x6b : 0x69, d, s) &&
           x86_immediate(o, t, size, w);
  }
  if (t.kind != NONE) {
    return 0;
  }
  if (!strcmp(op, "movabs") || (!strcmp(op, "mov") && o->address != 64)) {
    int load = s.kind == MEM;
    Operand acc = load ? d : s, mem = load ? s : d;
    if (acc.kind == REG && !acc.reg && x86_mem(mem, w) && mem.base < 0 && mem.index < 0) {
      if (!x86_opcode(o, 0, w, 0xa0 + 2 * !load + (w != 8), (Operand){0}, (Operand){0})) return 0;
      o->disp = o->n;
      x86_little(o, mem.value, o->address / 8);
      return 1;
    }
  }
  if (digit >= 0) {
    return x86_alu(o, digit, d, s, w, 0);
  }
  if (!strcmp(op, "test.alt")) {
    return s.kind == IMM && x86_group(o, w, w == 8 ? 0xf6 : 0xf7, 1, d) &&
           x86_immediate(o, s, w == 64 ? 4 : w / 8, w);
  }
  if (!strcmp(op, "movabs")) {
    return s.kind == IMM && x86_mov_imm(o, d, s, w, 1);
  }
  if (!strcmp(op, "xadd") || !strcmp(op, "cmpxchg")) {
    return s.kind == REG && s.width == w &&
           x86_modrm(o, 0, w, (op[0] == 'x' ? 0x0fc0 : 0x0fb0) + (w != 8), s, d);
  }
  if (!strcmp(op, "aadd") || !strcmp(op, "aand") || !strcmp(op, "axor") || !strcmp(op, "aor")) {
    int prefix = op[1] == 'x' ? 0xf3 : op[1] == 'o' ? 0xf2 : op[2] == 'n' ? 0x66 : 0;
    return d.kind == MEM && s.kind == REG && s.width == w && w >= 32 &&
           x86_modrm(o, prefix, w == 64 ? 64 : 0, 0x0f38fc, s, d);
  }
  if (!strcmp(op, "movnti")) {
    return d.kind == MEM && s.kind == REG && s.width == w && w >= 32 &&
           x86_modrm(o, 0, w == 64 ? 64 : 0, 0x0fc3, s, d);
  }
  if (!strcmp(op, "xchg")) {
    if (!x86_rm(s, w) || (d.kind == MEM && s.kind == MEM)) {
      return 0;
    }
    if (w != 8 && d.kind == REG && s.kind == REG && (d.reg == 0 || s.reg == 0) &&
        !(o->mode == 64 && w == 32 && d.reg == s.reg)) {
      return x86_plus_reg(o, w, 0x90, d.reg == 0 ? s : d);
    }
    return s.kind == REG ? x86_modrm(o, 0, w, 0x86 + (w != 8), s, d)
                         : x86_modrm(o, 0, w, 0x86 + (w != 8), d, s);
  }
  int shift = x86_shift_digit(op);
  if (shift >= 0) {
    return x86_shift(o, shift, d, s, w);
  }
  if (w == 8) {
    return 0;
  }
  if (!strcmp(op, "bt") || !strcmp(op, "bts") || !strcmp(op, "btr") ||
      !strcmp(op, "btc")) {
    int digit = op[2] == 's' ? 5 : op[2] == 'r' ? 6 : op[2] == 'c' ? 7 : 4;
    if (s.kind == IMM) {
      return x86_group(o, w, 0x0fba, digit, d) && x86_immediate(o, s, 1, 8);
    }
    return s.kind == REG && s.width == w &&
           x86_modrm(o, 0, w, 0x0fa3 + 8 * (digit - 4), s, d);
  }
  if (d.kind != REG) {
    return 0;
  }
  if (!strcmp(op, "lea")) {
    return s.kind == MEM && x86_modrm(o, 0, w, 0x8d, d, s);
  }
  if (!strcmp(op, "movsxd")) {
    return o->mode == 64 && x86_rm(s, w == 16 ? 16 : 32) &&
           x86_modrm(o, 0, w, 0x63, d, s);
  }
  if (!strcmp(op, "movzx") || !strcmp(op, "movsx")) {
    return (s.width == 8 || s.width == 16) && w >= s.width && x86_rm(s, s.width) &&
           x86_modrm(o, 0, w, (op[3] == 's' ? 0x0fbe : 0x0fb6) + (s.width == 16), d, s);
  }
  if (!x86_rm(s, w)) {
    return 0;
  }

  static const struct {
    const char *name;
    int prefix, code;
  } scans[] = {{"bsf", 0, 0x0fbc},       {"bsr", 0, 0x0fbd},
               {"tzcnt", 0xf3, 0x0fbc},  {"lzcnt", 0xf3, 0x0fbd},
               {"popcnt", 0xf3, 0x0fb8}, {"adcx", 0x66, 0x0f38f6},
               {"adox", 0xf3, 0x0f38f6}};

  for (size_t i = 0; i < sizeof scans / sizeof *scans; ++i) {
    if (!strcmp(op, scans[i].name)) {
      return (w >= 32 || scans[i].code <= 0xffff) &&
             x86_modrm(o, scans[i].prefix, w, scans[i].code, d, s);
    }
  }
  if (!strncmp(op, "cmov", 4)) {
    int cc = x86_condition(op + 4);
    return cc >= 0 && x86_modrm(o, 0, w, 0x0f40 + cc, d, s);
  }
  return 0;
}

/* String instructions use fixed addresses and an implicit accumulator. */
static int x86_string_mem(Operand a, int reg, int width) {
  return x86_mem(a, width) && a.base == reg && a.index < 0 && !a.symbol && !a.value;
}

static int x86_string(X86Output *o, const char *op, Operand d, Operand s) {
  if (!strcmp(op, "xlat") || !strcmp(op, "xlatb")) {
    return s.kind == NONE && (d.kind == NONE || x86_string_mem(d, 3, 8)) &&
           x86_opcode(o, 0, 0, 0xd7, (Operand){0}, (Operand){0});
  }
  int repeat = 0;
  if (!strncmp(op, "rep ", 4)) {
    repeat = 0xf3;
    op += 4;
  } else if (!strncmp(op, "repe ", 5)) {
    repeat = 0xf3;
    op += 5;
  } else if (!strncmp(op, "repne ", 6)) {
    repeat = 0xf2;
    op += 6;
  }
  /* IN/OUT use the accumulator and an immediate port or DX. The string
   * forms have fixed index registers even with explicit memory operands. */
  if (!strncmp(op, "in", 2) || !strncmp(op, "out", 3)) {
    int out = *op == 'o';
    const char *suffix = op + 2 + out;
    int string = *suffix == 's';
    suffix += string;
    Operand port = out ? d : s, value = out ? s : d;
    int bits = !*suffix ? value.width : *suffix == 'b' ? 8 : *suffix == 'w' ? 16 :
               *suffix == 'l' || *suffix == 'd' ? 32 : 0;
    if ((*suffix && suffix[1]) || (bits != 8 && bits != 16 && bits != 32)) return 0;
    int dx = port.kind == REG && port.reg == 2 && port.width == 16;
    int wide = bits != 8;
    if (string) {
      if (repeat == 0xf2 || !((d.kind == NONE && s.kind == NONE) ||
          (dx && x86_string_mem(value, out ? 6 : 7, bits)))) return 0;
      return x86_opcode(o, repeat, bits, 0x6c + out * 2 + wide, (Operand){0}, (Operand){0});
    }
    if (repeat || value.kind != REG || value.reg || value.width != bits ||
        (!dx && (port.kind != IMM || port.symbol || port.value < 0 || port.value > 255))) return 0;
    return x86_opcode(o, 0, bits, (dx ? 0xec : 0xe4) + out * 2 + wide,
                      (Operand){0}, (Operand){0}) && (dx || x86_immediate(o, port, 1, 8));
  }
  if (strlen(op) != 5) {
    return 0;
  }
  int w = op[4] == 'b'                   ? 8
          : op[4] == 'w'                 ? 16
          : op[4] == 'l' || op[4] == 'd' ? 32
          : op[4] == 'q'                 ? 64
                                         : 0;
  if (!w) {
    return 0;
  }
  int code = 0;
  int implicit = d.kind == NONE && s.kind == NONE;
  int accumulator = s.kind == REG && s.reg == 0 && s.width == w;
  if (!strncmp(op, "movs", 4) &&
      (implicit || (x86_string_mem(d, 7, w) && x86_string_mem(s, 6, w)))) {
    code = 0xa4;
  }
  if (!strncmp(op, "cmps", 4) &&
      (implicit || (x86_string_mem(d, 6, w) && x86_string_mem(s, 7, w)))) {
    code = 0xa6;
  }
  if (!strncmp(op, "stos", 4) &&
      (implicit || (x86_string_mem(d, 7, w) && (s.kind == NONE || accumulator)))) {
    code = 0xaa;
  }
  if (!strncmp(op, "lods", 4) &&
      (implicit || (x86_string_mem(d, 6, w) && s.kind == NONE) ||
       (d.kind == REG && d.reg == 0 && d.width == w && x86_string_mem(s, 6, w)))) {
    code = 0xac;
  }
  if (!strncmp(op, "scas", 4) &&
      (implicit || (x86_string_mem(d, 7, w) && s.kind == NONE) ||
       (d.kind == REG && d.reg == 0 && d.width == w && x86_string_mem(s, 7, w)))) {
    code = 0xae;
  }
  if (!code || (repeat == 0xf2 && code != 0xa6 && code != 0xae)) {
    return 0;
  }
  return x86_opcode(o, repeat, w, code + (w != 8), (Operand){0}, (Operand){0});
}

#include "vector.inc"
#include "xop.inc"
#include "x87.inc"
#include "evex.inc"
#include "mvex.inc"
#include "vsib.inc"
#include "system.inc"
#include "amx.inc"
#include "mpx.inc"
#include "special.inc"
#include "hints.inc"
#include "legacy.inc"
#include "implicit.inc"
#include "knc.inc"

/* Intel order. Symbolic operands require a fixup. Report each encoded
 * displacement and immediate offset, or -1 for a field that is absent. */
static int encode_x86_operands(int mode, int intel, int load, const char *op,
                               const Operand operands[5],
                               unsigned char bytes[16], int *disp, int *imm) {
  X86Output o = {bytes, 0, -1, -1, mode, mode, intel};
  *disp = *imm = -1;
  if (!op || (mode != 16 && mode != 32 && mode != 64)) {
    return 0;
  }
  const Operand dst = operands[0], src = operands[1], third = operands[2];
  const Operand fourth = operands[3], fifth = operands[4];
  int address = dst.kind == NONE ? dst.address : 0, vsib = 0;
  if (address && address != 32 && address != (mode == 64 ? 64 : 16)) return 0;
  const MvexForm *mvex = mvex_find(op, dst);
  if (dst.evex == 2 && !mvex) return 0;
  int evex = dst.evex || (*op == 'v' && x86_evex_only(op)) ||
             ((!strcmp(op, "vpermq") || !strcmp(op, "vpermpd")) && third.kind != IMM) ||
             (!strncmp(op, "vpbroadcast", 11) && src.kind == REG);
  for (int i = 0; i < 5; ++i) {
    Operand v = operands[i];
    /* Validate vector indices separately. Unlike a general SIB index,
     * register 4 is legal and the width is independent of address size. */
    if (v.kind == MEM && v.index >= 32) {
      if (vsib || v.index >= 128 || (mode != 64 && (v.index & 31) >= 8) ||
          (v.address ? v.address : mode) == 16 ||
          (mvex && (!(mvex->flags & M_VSIB) || v.index >= 64))) {
        return 0;
      }
      vsib = 1;
      v.index = 0;
    }
    /* A0..A3 are the only memory forms that can carry a 64-bit address. */
    if (!strcmp(op, "movabs") && mode == 64 && v.kind == MEM &&
        !v.address && v.base == -1 && v.index == -1) v.value = 0;
    if (!x86_valid(v, mode)) {
      return 0;
    }
    if (v.mask || v.zero || v.broadcast ||
        (v.kind == XMM && (v.width == 512 || v.reg >= 16)) ||
        (v.kind == KREG && *op == 'v')) {
      evex = 1;
    }
    if (v.kind == MEM && v.address) {
      if (address && address != v.address) {
        return 0;
      }
      address = v.address;
    }
  }
  if (dst.rounding && (vsib || mvex || !evex)) return 0;
  if (address && address != mode) {
    o.address = address;
    o.bytes[o.n++] = 0x67;
  }
  int ok;
  const X86Xop *xop = x86_xop_form(op, third);
  int digit = x86_alu_digit(op);
  if (load) {
    /* GAS {load} selects the reg,r/m opcode even for two registers. Keep
     * the logical operand order for both the encoder and ZX lowering. */
    ok = digit >= 0 && digit != 8 && dst.kind == REG && x86_rm(src, dst.width) &&
         third.kind == NONE && fourth.kind == NONE && fifth.kind == NONE && !evex &&
         !vsib && x86_alu(&o, digit, dst, src, dst.width, 1);
  } else if (!evex && !mvex && !vsib && (dst.kind == REG || dst.kind == MEM) &&
             (src.kind == REG || src.kind == IMM || src.kind == MEM) &&
             third.kind == NONE && fourth.kind == NONE && fifth.kind == NONE &&
             (digit >= 0 || !strcmp(op, "lea") || !strcmp(op, "movzx") ||
              !strcmp(op, "movsx") || !strcmp(op, "movsxd") || x86_shift_digit(op) >= 0)) {
    /* Validated integer pairs cannot select an extended encoding. Keep the
     * scalar encoder's width inference and absolute accumulator rules. */
    ok = x86_scalar(&o, op, dst, src, third, digit);
  } else if (!evex && !mvex && !vsib && src.kind == NONE && third.kind == NONE &&
             fourth.kind == NONE && fifth.kind == NONE &&
             (dst.kind == REG || dst.kind == MEM || dst.kind == IMM) &&
             (!strcmp(op, "push") || !strcmp(op, "pop") || !strcmp(op, "inc") ||
              !strcmp(op, "dec") || !strcmp(op, "neg") || !strcmp(op, "not"))) {
    ok = x86_unary(&o, op, dst);
  } else if (dst.kind == NONE && address) {
    /* Only instructions with implicit addresses consume addr16/addr32 here. */
    int system = !strcmp(op, "monitor") || !strcmp(op, "monitorx") || !strcmp(op, "vmrun") ||
                 !strcmp(op, "vmload") || !strcmp(op, "vmsave") || !strcmp(op, "invlpga") ||
                 !strcmp(op, "invlpgb") || !strcmp(op, "clzero") || !strcmp(op, "pvalidate");
    ok = src.kind == NONE && third.kind == NONE && fourth.kind == NONE && fifth.kind == NONE &&
         ((system && x86_system(&o, op, dst, src)) || x86_implicit(&o, op) ||
          x86_string(&o, op, dst, src));
  } else if (x86_special_kind(dst.kind) || x86_special_kind(src.kind)) {
    ok = !evex && !vsib && third.kind == NONE && fourth.kind == NONE && fifth.kind == NONE &&
         x86_special(&o, op, dst, src);
  } else if (fifth.kind != NONE) {
    ok = !evex && !vsib && x86_vpermil2(&o, op, dst, src, third, fourth, fifth);
  } else if (mvex) {
    ok = x86_mvex(&o, mvex, dst, src, third, fourth);
  } else if (vsib) {
    ok = x86_vsib(&o, op, dst, src, third, fourth);
  } else if (evex) {
    ok = *op == 'v' && x86_evex(&o, op, dst, src, third, fourth);
  } else if (fourth.kind == NONE && x86_knc(&o, op, dst, src, third)) {
    ok = 1;
  } else if (dst.kind == TMM || src.kind == TMM || third.kind == TMM ||
             !strcmp(op, "tilerelease") || !strcmp(op, "ldtilecfg") || !strcmp(op, "sttilecfg")) {
    ok = fourth.kind == NONE && x86_amx(&o, op, dst, src, third);
  } else if (dst.kind == BNDREG || src.kind == BNDREG) {
    ok = third.kind == NONE && fourth.kind == NONE && x86_mpx(&o, op, dst, src);
  } else if (xop) {
    ok = x86_xop(&o, xop, dst, src, third, fourth);
  } else if (*op == 'f' && third.kind == NONE && fourth.kind == NONE) {
    ok = x86_x87(&o, op, dst, src);
  } else if (*op == 'k' && fourth.kind == NONE) {
    ok = x86_mask(&o, op, dst, src, third);
  } else if (dst.kind == XMM || src.kind == XMM || dst.kind == MM || src.kind == MM ||
             !strncmp(op, "aesencwide", 10) || !strncmp(op, "aesdecwide", 10) ||
             !strcmp(op, "vldmxcsr") || !strcmp(op, "vstmxcsr") ||
             !strncmp(op + (*op == 'v'), "cvt", 3)) {
    ok = x86_vector(&o, op, dst, src, third, fourth);
  } else if (fourth.kind != NONE) {
    return 0;
  } else if (!strncmp(op, "enter", 5) || !strncmp(op, "lcall", 5) ||
             !strncmp(op, "ljmp", 4) || !strncmp(op, "lret", 4) ||
             !strncmp(op, "retf", 4) || !strncmp(op, "iret", 4)) {
    ok = third.kind == NONE && x86_frame_control(&o, op, dst, src);
  } else if (dst.kind == NONE && src.kind == NONE && third.kind == NONE && x86_implicit(&o, op)) {
    ok = 1;
  } else if (third.kind == NONE && (x86_legacy(&o, op, dst, src) ||
                                    x86_hint(&o, op, dst, src) ||
                                    x86_system(&o, op, dst, src) ||
                                    x86_string(&o, op, dst, src))) {
    ok = 1;
  } else if (src.kind == NONE) {
    if (third.kind != NONE) {
      return 0;
    }
    ok = dst.kind == NONE ? x86_fixed(&o, op) : x86_unary(&o, op, dst);
  } else {
    ok = x86_scalar(&o, op, dst, src, third, digit) || x86_bmi(&o, op, dst, src, third);
  }
  if (!ok) {
    return 0;
  }
  *disp = o.disp;
  *imm = o.imm;
  return o.n;
}

static inline int encode_x86(int mode, int intel, const char *op, Operand dst, Operand src,
                             Operand third, Operand fourth, unsigned char bytes[16],
                             int *disp, int *imm) {
  const Operand operands[5] = {dst, src, third, fourth, {0}};
  return encode_x86_operands(mode, intel, 0, op, operands, bytes, disp, imm);
}
