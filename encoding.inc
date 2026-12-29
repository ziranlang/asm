/* x86-64 legacy and SSE encodings. The parser supplies Intel operand order. */
#include "encoding.h"
#include <string.h>

typedef struct {
  unsigned char *bytes;
  int n, disp, imm;
} X86Output;

static int x86_fits32(int64_t v) {
  return v >= INT32_MIN && v <= INT32_MAX;
}

static int x86_small(Operand a) {
  return !a.symbol && a.value >= -128 && a.value <= 127;
}

static int x86_valid(Operand a) {
  switch (a.kind) {
  case NONE:
  case IMM:
    return 1;
  case REG:
    /* 4..7 are SPL through DIL. AH through BH have separate IDs 16..19. */
    return a.reg >= 0 && (a.reg < 16 || (a.width == 8 && a.reg < 20)) &&
           (a.width == 8 || a.width == 16 || a.width == 32 || a.width == 64);
  case MM:
    return a.reg >= 0 && a.reg < 8 && a.width == 64;
  case XMM:
    return a.reg >= 0 && a.reg < 16 && (a.width == 128 || a.width == 256);
  case MEM:
    return a.base >= -1 && a.base <= 16 && a.index >= -1 && a.index < 16 &&
           a.index != 4 && !(a.base == 16 && a.index >= 0) &&
           (a.scale == 1 || (a.index < 0 && (a.scale == 0 || a.scale == -1)) ||
            (a.index >= 0 && (a.scale == 2 || a.scale == 4 || a.scale == 8))) &&
           x86_fits32(a.value);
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
  return r.reg >= 16 ? r.reg - 12 : r.reg;
}

static void x86_little(X86Output *o, uint64_t value, int size) {
  for (int i = 0; i < size; i++) {
    o->bytes[o->n++] = (unsigned char)value;
    value >>= 8;
  }
}

/* width is the effective operand size, including sign extension of imm32. */
static int x86_immediate(X86Output *o, Operand a, int size, int width) {
  if (a.kind != IMM || (a.symbol && size < 4)) {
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
  if (width == 16) {
    o->bytes[o->n++] = 0x66;
  }
  if (rex || x86_low_byte(reg) || x86_low_byte(rm)) {
    if ((reg.kind == REG && reg.reg >= 16) || (rm.kind == REG && rm.reg >= 16)) {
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
  int base = rm.base, index = rm.index;
  int rip = base == 16, no_base = base < 0;
  int sib = !rip && (no_base || index >= 0 || (base & 7) == 4);
  int mod = 0, size = 0;
  if (rip || no_base) {
    size = 4;
  } else if (rm.symbol || rm.value || (base & 7) == 5) {
    size = x86_small(rm) ? 1 : 4;
    mod = size == 1 ? 1 : 2;
  }
  o->bytes[o->n++] = (mod << 6) | field | (sib ? 4 : rip ? 5 : base & 7);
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
  static const char *const cc[] = {"o", "no", "b", "ae", "e", "ne", "be", "a",
                                   "s", "ns", "p", "np", "l", "ge", "le", "g"};
  for (int i = 0; i < 16; i++) {
    if (!strcmp(suffix, cc[i])) {
      return i;
    }
  }

  static const struct {
    const char *alias;
    int code;
  } aliases[] = {{"c", 2},    {"nae", 2}, {"nb", 3},  {"nc", 3},  {"z", 4},
                 {"nz", 5},   {"na", 6},  {"nbe", 7}, {"pe", 10}, {"po", 11},
                 {"nge", 12}, {"nl", 13}, {"ng", 14}, {"nle", 15}};

  for (size_t i = 0; i < sizeof aliases / sizeof *aliases; ++i) {
    if (!strcmp(suffix, aliases[i].alias)) {
      return aliases[i].code;
    }
  }
  return -1;
}

static int x86_fixed(X86Output *o, const char *op) {
  /* Fixed encodings in instruction-stream order. */
  static const struct {
    const char *name;
    unsigned code;
  } fixed[] = {
      {"ret", 0xc3},           {"nop", 0x90},           {"clc", 0xf8},
      {"stc", 0xf9},           {"cmc", 0xf5},           {"cld", 0xfc},
      {"std", 0xfd},           {"sahf", 0x9e},          {"lahf", 0x9f},
      {"leave", 0xc9},         {"cbw", 0x6698},         {"cbtw", 0x6698},
      {"cwde", 0x98},          {"cwtl", 0x98},          {"cdqe", 0x4898},
      {"cltq", 0x4898},        {"cwd", 0x6699},         {"cwtd", 0x6699},
      {"cdq", 0x99},           {"cltd", 0x99},          {"cqo", 0x4899},
      {"cqto", 0x4899},        {"pushfw", 0x669c},      {"pushf", 0x9c},
      {"pushfq", 0x9c},        {"popfw", 0x669d},       {"popf", 0x9d},
      {"popfq", 0x9d},         {"pause", 0xf390},       {"syscall", 0x0f05},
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
  static const char *const shifts[] = {"rol", "ror", "rcl", "rcr",
                                       "shl", "shr", NULL,  "sar"};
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

static int x86_unary(X86Output *o, const char *op, Operand a) {
  int w = a.width;
  if (op[0] == 'j' || !strcmp(op, "call")) {
    int call = op[0] == 'c', jump = !strcmp(op, "jmp");
    if (a.kind != IMM) {
      return (jump || call) && x86_rm(a, 64) && x86_group(o, 0, 0xff, call ? 2 : 4, a);
    }
    if (call || jump) {
      o->bytes[o->n++] = call ? 0xe8 : 0xe9;
    } else {
      int cc = x86_condition(op + 1);
      if (cc < 0) {
        return 0;
      }
      o->bytes[o->n++] = 0x0f;
      o->bytes[o->n++] = 0x80 + cc;
    }
    return x86_immediate(o, a, 4, 64);
  }
  if (!strncmp(op, "set", 3)) {
    int cc = x86_condition(op + 3);
    return cc >= 0 && x86_rm(a, 8) && x86_group(o, 8, 0x0f90 + cc, 0, a);
  }
  if (!strcmp(op, "ret") || !strcmp(op, "int")) {
    int ret = op[0] == 'r';
    o->bytes[o->n++] = ret ? 0xc2 : 0xcd;
    return x86_immediate(o, a, ret ? 2 : 1, ret ? 16 : 8);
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
    if (!pop && a.kind == IMM) {
      int small = x86_small(a);
      if (w == 16) {
        o->bytes[o->n++] = 0x66;
      }
      o->bytes[o->n++] = small ? 0x6a : 0x68;
      return x86_immediate(o, a, small ? 1 : w == 16 ? 2 : 4, w == 16 ? 16 : 64);
    }
    if (!x86_rm(a, 64) && !x86_rm(a, 16)) {
      return 0;
    }
    return a.kind == REG
               ? x86_plus_reg(o, w == 16 ? 16 : 0, pop ? 0x58 : 0x50, a)
               : x86_group(o, w == 16 ? 16 : 0, pop ? 0x8f : 0xff, pop ? 0 : 6, a);
  }
  if (!strcmp(op, "bswap")) {
    return a.kind == REG && (w == 32 || w == 64) && x86_plus_reg(o, w, 0x0fc8, a);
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
static int x86_alu(X86Output *o, int digit, Operand d, Operand s, int w) {
  int wide = w != 8, test = digit == 8, mov = digit == 9;
  if (s.kind == IMM) {
    if (mov) {
      return x86_mov_imm(o, d, s, w, 0);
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
  if (s.kind == REG) {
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

static int x86_scalar(X86Output *o, const char *op, Operand d, Operand s, Operand t) {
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
  static const char *const alu[] = {"add", "or",  "adc", "sbb",  "and",
                                    "sub", "xor", "cmp", "test", "mov"};
  for (int i = 0; i < 10; i++) {
    if (!strcmp(op, alu[i])) {
      return x86_alu(o, i, d, s, w);
    }
  }
  if (!strcmp(op, "movabs")) {
    return s.kind == IMM && x86_mov_imm(o, d, s, w, 1);
  }
  if (!strcmp(op, "xadd") || !strcmp(op, "cmpxchg")) {
    return s.kind == REG && s.width == w &&
           x86_modrm(o, 0, w, (op[0] == 'x' ? 0x0fc0 : 0x0fb0) + (w != 8), s, d);
  }
  if (!strcmp(op, "movnti")) {
    return d.kind == MEM && s.kind == REG && s.width == w && w >= 32 &&
           x86_modrm(o, 0, w, 0x0fc3, s, d);
  }
  if (!strcmp(op, "xchg")) {
    if (!x86_rm(s, w) || (d.kind == MEM && s.kind == MEM)) {
      return 0;
    }
    if (w != 8 && d.kind == REG && s.kind == REG && (d.reg == 0 || s.reg == 0) &&
        !(w == 32 && d.reg == s.reg)) {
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
    return w == 64 && x86_rm(s, 32) && x86_modrm(o, 0, w, 0x63, d, s);
  }
  if (!strcmp(op, "movzx") || !strcmp(op, "movsx")) {
    return (s.width == 8 || s.width == 16) && w > s.width && x86_rm(s, s.width) &&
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

/* Intel order. Symbolic operands require a fixup. Report each encoded
 * displacement and immediate offset, or -1 for a field that is absent. */
static int encode_x86(const char *op, Operand dst, Operand src, Operand third,
                      Operand fourth, unsigned char bytes[16], int *disp, int *imm) {
  X86Output o = {bytes, 0, -1, -1};
  *disp = *imm = -1;
  if (!op || !x86_valid(dst) || !x86_valid(src) || !x86_valid(third) ||
      !x86_valid(fourth)) {
    return 0;
  }
  int ok;
  if (dst.kind == XMM || src.kind == XMM || dst.kind == MM || src.kind == MM ||
      !strncmp(op + (*op == 'v'), "cvt", 3)) {
    ok = x86_vector(&o, op, dst, src, third, fourth);
  } else if (fourth.kind != NONE) {
    return 0;
  } else if (third.kind == NONE && x86_string(&o, op, dst, src)) {
    ok = 1;
  } else if (src.kind == NONE) {
    if (third.kind != NONE) {
      return 0;
    }
    ok = dst.kind == NONE ? x86_fixed(&o, op) : x86_unary(&o, op, dst);
  } else {
    ok = x86_scalar(&o, op, dst, src, third) || x86_bmi(&o, op, dst, src, third);
  }
  if (!ok) {
    return 0;
  }
  *disp = o.disp;
  *imm = o.imm;
  return o.n;
}
