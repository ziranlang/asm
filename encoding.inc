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
  case XMM:
    return a.reg >= 0 && a.reg < 16;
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

static int x86_modrm(X86Output *o, int prefix, int width, unsigned opcode, Operand reg,
                     Operand rm) {
  if (!x86_opcode(o, prefix, width, opcode, reg, rm)) {
    return 0;
  }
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
  if (!strcmp(suffix, "c")) {
    return 2;
  }
  if (!strcmp(suffix, "nc")) {
    return 3;
  }
  if (!strcmp(suffix, "z")) {
    return 4;
  }
  if (!strcmp(suffix, "nz")) {
    return 5;
  }
  return -1;
}

static int x86_fixed(X86Output *o, const char *op) {
  static const struct {
    const char *name;
    unsigned code;
    int length;
  } fixed[] = {
      {"ret", 0xc3, 1},         {"nop", 0x90, 1},           {"clc", 0xf8, 1},
      {"stc", 0xf9, 1},         {"cdqe", 0x9848, 2},        {"cqo", 0x9948, 2},
      {"syscall", 0x050f, 2},   {"endbr64", 0xfa1e0ff3, 4}, {"movsb", 0xa4, 1},
      {"stosd", 0xab, 1},       {"rep movsb", 0xa4f3, 2},   {"rep movsq", 0xa548f3, 3},
      {"rep stosb", 0xaaf3, 2}, {"rep stosd", 0xabf3, 2},   {"rep stosq", 0xab48f3, 3},
      {"repe cmpsb", 0xa6f3, 2}};

  for (size_t i = 0; i < sizeof fixed / sizeof *fixed; i++) {
    if (!strcmp(op, fixed[i].name)) {
      x86_little(o, fixed[i].code, fixed[i].length);
      return 1;
    }
  }
  return 0;
}

static int x86_shift_digit(const char *op) {
  static const char *const shifts[] = {"rol", "ror", NULL, NULL,
                                       "shl", "shr", NULL, "sar"};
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
  if (!strcmp(op, "push") || !strcmp(op, "pop")) {
    int pop = op[1] == 'o';
    if (!pop && a.kind == IMM) {
      int small = x86_small(a);
      o->bytes[o->n++] = small ? 0x6a : 0x68;
      return x86_immediate(o, a, small ? 1 : 4, 64);
    }
    if (!x86_rm(a, 64)) {
      return 0;
    }
    return a.kind == REG ? x86_plus_reg(o, 0, pop ? 0x58 : 0x50, a)
                         : x86_group(o, 0, pop ? 0x8f : 0xff, pop ? 0 : 6, a);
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
  if (!strcmp(op, "bt") || !strcmp(op, "bts") || !strcmp(op, "btr")) {
    int digit = op[2] == 's' ? 5 : op[2] == 'r' ? 6 : 4;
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
  if (!strcmp(op, "movzx")) {
    return (s.width == 8 || s.width == 16) && w > s.width && x86_rm(s, s.width) &&
           x86_modrm(o, 0, w, s.width == 8 ? 0x0fb6 : 0x0fb7, d, s);
  }
  if (!x86_rm(s, w)) {
    return 0;
  }
  if (!strcmp(op, "bsf") || !strcmp(op, "bsr")) {
    return x86_modrm(o, 0, w, op[2] == 'f' ? 0x0fbc : 0x0fbd, d, s);
  }
  if (!strncmp(op, "cmov", 4)) {
    int cc = x86_condition(op + 4);
    return cc >= 0 && x86_modrm(o, 0, w, 0x0f40 + cc, d, s);
  }
  return 0;
}

/* Each row describes XMM <- XMM/memory, with an optional store opcode. */
static int x86_vector(X86Output *o, const char *op, Operand d, Operand s, Operand t) {
  static const struct {
    const char *name;
    unsigned prefix, code, store;
    int memory_bits, imm8;
  } forms[] = {
      {"movdqa", 0x66, 0x6f, 0x7f, 128, 0}, {"movdqu", 0xf3, 0x6f, 0x7f, 128, 0},
      {"movapd", 0x66, 0x28, 0x29, 128, 0}, {"movaps", 0, 0x28, 0x29, 128, 0},
      {"movups", 0, 0x10, 0x11, 128, 0},    {"movsd", 0xf2, 0x10, 0x11, 64, 0},
      {"movhlps", 0, 0x12, 0, 0, 0},        {"addpd", 0x66, 0x58, 0, 128, 0},
      {"addps", 0, 0x58, 0, 128, 0},        {"addsd", 0xf2, 0x58, 0, 64, 0},
      {"andpd", 0x66, 0x54, 0, 128, 0},     {"comisd", 0x66, 0x2f, 0, 64, 0},
      {"cvtdq2ps", 0, 0x5b, 0, 128, 0},     {"cvtps2pd", 0, 0x5a, 0, 64, 0},
      {"cvtsd2ss", 0xf2, 0x5a, 0, 64, 0},   {"cvttps2dq", 0xf3, 0x5b, 0, 128, 0},
      {"divsd", 0xf2, 0x5e, 0, 64, 0},      {"mulps", 0, 0x59, 0, 128, 0},
      {"mulsd", 0xf2, 0x59, 0, 64, 0},      {"mulss", 0xf3, 0x59, 0, 32, 0},
      {"shufps", 0, 0xc6, 0, 128, 1},       {"subps", 0, 0x5c, 0, 128, 0},
      {"subsd", 0xf2, 0x5c, 0, 64, 0},      {"ucomisd", 0x66, 0x2e, 0, 64, 0},
      {"xorpd", 0x66, 0x57, 0, 128, 0},     {"pshufd", 0x66, 0x70, 0, 128, 1},
      {"pshuflw", 0xf2, 0x70, 0, 128, 1},   {"pshufb", 0x66, 0x3800, 0, 128, 0}};

  for (size_t i = 0; i < sizeof forms / sizeof *forms; i++) {
    if (strcmp(op, forms[i].name)) {
      continue;
    }
    if (t.kind != (forms[i].imm8 ? IMM : NONE)) {
      return 0;
    }
    int bits = forms[i].memory_bits;
    if (d.kind == MEM) {
      return forms[i].store && x86_mem(d, bits) && s.kind == XMM &&
             x86_modrm(o, forms[i].prefix, 0, 0x0f00 | forms[i].store, s, d);
    }
    if (d.kind != XMM || !(s.kind == XMM || (bits && x86_mem(s, bits)))) {
      return 0;
    }
    unsigned code = forms[i].code;
    return x86_modrm(o, forms[i].prefix, 0, (code > 255 ? 0x0f0000 : 0x0f00) | code, d,
                     s) &&
           (!forms[i].imm8 || x86_immediate(o, t, 1, 8));
  }
  if (t.kind != NONE) {
    return 0;
  }
  if (!strcmp(op, "movd") || !strcmp(op, "movq")) {
    int w = op[3] == 'q' ? 64 : 32;
    if (w == 64 && d.kind == XMM && (s.kind == XMM || x86_mem(s, 64))) {
      return x86_modrm(o, 0xf3, 0, 0x0f7e, d, s);
    }
    if (w == 64 && s.kind == XMM && x86_mem(d, 64)) {
      return x86_modrm(o, 0x66, 0, 0x0fd6, s, d);
    }
    if (d.kind == XMM && x86_rm(s, w)) {
      return x86_modrm(o, 0x66, w, 0x0f6e, d, s);
    }
    return s.kind == XMM && x86_rm(d, w) && x86_modrm(o, 0x66, w, 0x0f7e, s, d);
  }
  if (!strcmp(op, "movmskps") || !strcmp(op, "pmovmskb")) {
    int packed = op[0] == 'p';
    return d.kind == REG && (d.width == 32 || d.width == 64) && s.kind == XMM &&
           x86_modrm(o, packed ? 0x66 : 0, 0, packed ? 0x0fd7 : 0x0f50, d, s);
  }
  if (!strcmp(op, "cvttss2si")) {
    return d.kind == REG && (d.width == 32 || d.width == 64) &&
           (s.kind == XMM || x86_mem(s, 32)) &&
           x86_modrm(o, 0xf3, d.width, 0x0f2c, d, s);
  }
  if (d.kind != XMM) {
    return 0;
  }
  if (!strcmp(op, "cvtsi2sd") || !strcmp(op, "cvtsi2ss")) {
    return (s.width == 32 || s.width == 64) && x86_rm(s, s.width) &&
           x86_modrm(o, op[7] == 'd' ? 0xf2 : 0xf3, s.width, 0x0f2a, d, s);
  }
  if (s.kind == IMM) {
    static const struct {
      const char *name;
      int code, digit;
    } shifts[] = {{"psllw", 0x71, 6},
                  {"psrlw", 0x71, 2},
                  {"pslld", 0x72, 6},
                  {"pslldq", 0x73, 7},
                  {"psrldq", 0x73, 3}};

    for (size_t i = 0; i < sizeof shifts / sizeof *shifts; i++) {
      if (!strcmp(op, shifts[i].name)) {
        return x86_modrm(o, 0x66, 0, 0x0f00 | shifts[i].code,
                         (Operand){.reg = shifts[i].digit}, d) &&
               x86_immediate(o, s, 1, 8);
      }
    }
    return 0;
  }
  if (s.kind != XMM && !x86_mem(s, 128)) {
    return 0;
  }

  static const struct {
    const char *name;
    int code;
  } packed[] = {{"packssdw", 0x6b},  {"packuswb", 0x67},   {"paddb", 0xfc},
                {"paddd", 0xfe},     {"paddq", 0xd4},      {"paddusb", 0xdc},
                {"paddw", 0xfd},     {"pand", 0xdb},       {"pandn", 0xdf},
                {"pcmpeqb", 0x74},   {"pcmpeqd", 0x76},    {"pcmpgtb", 0x64},
                {"pcmpgtd", 0x66},   {"pmaddwd", 0xf5},    {"pminub", 0xda},
                {"pmulhuw", 0xe4},   {"pmullw", 0xd5},     {"por", 0xeb},
                {"psadbw", 0xf6},    {"psubb", 0xf8},      {"psubusb", 0xd8},
                {"punpckhbw", 0x68}, {"punpckhqdq", 0x6d}, {"punpckhwd", 0x69},
                {"punpcklbw", 0x60}, {"punpckldq", 0x62},  {"punpcklqdq", 0x6c},
                {"punpcklwd", 0x61}, {"pxor", 0xef}};

  for (size_t i = 0; i < sizeof packed / sizeof *packed; i++) {
    if (!strcmp(op, packed[i].name)) {
      return x86_modrm(o, 0x66, 0, 0x0f00 | packed[i].code, d, s);
    }
  }
  return 0;
}

static int encode_x86(const char *op, Operand dst, Operand src, Operand third,
               unsigned char bytes[16], int *disp, int *imm) {
  X86Output o = {bytes, 0, -1, -1};
  *disp = *imm = -1;
  if (!op || !x86_valid(dst) || !x86_valid(src) || !x86_valid(third)) {
    return 0;
  }
  int ok;
  if (src.kind == NONE) {
    if (third.kind != NONE) {
      return 0;
    }
    ok = dst.kind == NONE ? x86_fixed(&o, op) : x86_unary(&o, op, dst);
  } else if (dst.kind == XMM || src.kind == XMM) {
    ok = x86_vector(&o, op, dst, src, third);
  } else {
    ok = x86_scalar(&o, op, dst, src, third);
  }
  if (!ok) {
    return 0;
  }
  *disp = o.disp;
  *imm = o.imm;
  return o.n;
}
