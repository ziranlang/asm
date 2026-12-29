/* AMD XOP maps 8, 9 and 10 use inverted extension fields like VEX, but
 * W can select the memory operand and vvvv can encode a destination. */
typedef enum {
  XOP_MAC,
  XOP_PERM,
  XOP_ROT,
  XOP_SHIFT,
  XOP_COMPARE,
  XOP_UNARY,
  XOP_TBM,
  XOP_PCB,
  XOP_EXTRACT,
  XOP_LWP
} X86XopKind;

typedef struct {
  const char *name;
  X86XopKind kind;
  unsigned code, digit;
} X86Xop;

static const X86Xop *x86_xop_form(const char *op, Operand third) {
  static const X86Xop forms[] = {
      {"vpmacssww", XOP_MAC, 0x85, 0},   {"vpmacsswd", XOP_MAC, 0x86, 0},
      {"vpmacssdql", XOP_MAC, 0x87, 0},  {"vpmacssdd", XOP_MAC, 0x8e, 0},
      {"vpmacssdqh", XOP_MAC, 0x8f, 0},  {"vpmacsww", XOP_MAC, 0x95, 0},
      {"vpmacswd", XOP_MAC, 0x96, 0},    {"vpmacsdql", XOP_MAC, 0x97, 0},
      {"vpmacsdd", XOP_MAC, 0x9e, 0},    {"vpmacsdqh", XOP_MAC, 0x9f, 0},
      {"vpmadcsswd", XOP_MAC, 0xa6, 0},  {"vpmadcswd", XOP_MAC, 0xb6, 0},
      {"vpcmov", XOP_PERM, 0xa2, 0},     {"vpperm", XOP_PERM, 0xa3, 0},
      {"vprotb", XOP_ROT, 0x90, 0},      {"vprotw", XOP_ROT, 0x91, 0},
      {"vprotd", XOP_ROT, 0x92, 0},      {"vprotq", XOP_ROT, 0x93, 0},
      {"vpshlb", XOP_SHIFT, 0x94, 0},    {"vpshlw", XOP_SHIFT, 0x95, 0},
      {"vpshld", XOP_SHIFT, 0x96, 0},    {"vpshlq", XOP_SHIFT, 0x97, 0},
      {"vpshab", XOP_SHIFT, 0x98, 0},    {"vpshaw", XOP_SHIFT, 0x99, 0},
      {"vpshad", XOP_SHIFT, 0x9a, 0},    {"vpshaq", XOP_SHIFT, 0x9b, 0},
      {"vpcomb", XOP_COMPARE, 0xcc, 0},  {"vpcomw", XOP_COMPARE, 0xcd, 0},
      {"vpcomd", XOP_COMPARE, 0xce, 0},  {"vpcomq", XOP_COMPARE, 0xcf, 0},
      {"vpcomub", XOP_COMPARE, 0xec, 0}, {"vpcomuw", XOP_COMPARE, 0xed, 0},
      {"vpcomud", XOP_COMPARE, 0xee, 0}, {"vpcomuq", XOP_COMPARE, 0xef, 0},
      {"vfrczps", XOP_UNARY, 0x80, 0},   {"vfrczpd", XOP_UNARY, 0x81, 0},
      {"vfrczss", XOP_UNARY, 0x82, 0},   {"vfrczsd", XOP_UNARY, 0x83, 0},
      {"vphaddbw", XOP_UNARY, 0xc1, 0},  {"vphaddbd", XOP_UNARY, 0xc2, 0},
      {"vphaddbq", XOP_UNARY, 0xc3, 0},  {"vphaddwd", XOP_UNARY, 0xc6, 0},
      {"vphaddwq", XOP_UNARY, 0xc7, 0},  {"vphadddq", XOP_UNARY, 0xcb, 0},
      {"vphaddubw", XOP_UNARY, 0xd1, 0}, {"vphaddubd", XOP_UNARY, 0xd2, 0},
      {"vphaddubq", XOP_UNARY, 0xd3, 0}, {"vphadduwd", XOP_UNARY, 0xd6, 0},
      {"vphadduwq", XOP_UNARY, 0xd7, 0}, {"vphaddudq", XOP_UNARY, 0xdb, 0},
      {"vphsubbw", XOP_UNARY, 0xe1, 0},  {"vphsubwd", XOP_UNARY, 0xe2, 0},
      {"vphsubdq", XOP_UNARY, 0xe3, 0},  {"blcfill", XOP_TBM, 1, 1},
      {"blsfill", XOP_TBM, 1, 2},        {"blcs", XOP_TBM, 1, 3},
      {"tzmsk", XOP_TBM, 1, 4},          {"blcic", XOP_TBM, 1, 5},
      {"blsic", XOP_TBM, 1, 6},          {"t1mskc", XOP_TBM, 1, 7},
      {"blcmsk", XOP_TBM, 2, 1},         {"blci", XOP_TBM, 2, 6},
      {"llwpcb", XOP_PCB, 0x12, 0},      {"slwpcb", XOP_PCB, 0x12, 1},
      {"bextr", XOP_EXTRACT, 0x10, 0},   {"lwpins", XOP_LWP, 0x12, 0},
      {"lwpval", XOP_LWP, 0x12, 1}};
  if (!strchr("vbtls", *op)) {
    return NULL;
  }
  for (size_t i = 0; i < sizeof forms / sizeof *forms; ++i) {
    if (forms[i].name[0] == *op && !strcmp(op, forms[i].name)) {
      /* Register-controlled BEXTR belongs to BMI1. */
      return forms[i].kind == XOP_EXTRACT && third.kind != IMM ? NULL : &forms[i];
    }
  }
  return NULL;
}

static int x86_xop_emit(X86Output *o, int map, unsigned code, int w, int v, Operand reg,
                        Operand rm) {
  int base = rm.kind == MEM ? rm.base : rm.reg;
  int x = rm.kind != MEM || rm.index < 8;
  int b = base < 8 || base == 16;
  o->bytes[o->n++] = 0x8f;
  o->bytes[o->n++] = ((reg.reg < 8) << 7) | (x << 6) | (b << 5) | map;
  o->bytes[o->n++] = (w << 7) | ((15 - v) << 3) | ((reg.width == 256) << 2);
  o->bytes[o->n++] = (unsigned char)code;
  return x86_address(o, reg, rm);
}

static int x86_xop(X86Output *o, const X86Xop *f, Operand d, Operand s, Operand t,
                   Operand u) {
  int width = d.width, w = width == 64;
  unsigned code = f->code;
  if (f->kind == XOP_TBM || f->kind == XOP_PCB || f->kind == XOP_EXTRACT ||
      f->kind == XOP_LWP) {
    if (d.kind != REG || width < 32 || u.kind != NONE) {
      return 0;
    }
    Operand digit = {.reg = f->digit};
    if (f->kind == XOP_PCB) {
      return s.kind == NONE && t.kind == NONE &&
             x86_xop_emit(o, 9, code, w, 0, digit, d);
    }
    if (!x86_rm(s, f->kind == XOP_LWP ? 32 : width)) {
      return 0;
    }
    if (f->kind == XOP_TBM) {
      return t.kind == NONE && x86_xop_emit(o, 9, code, w, d.reg, digit, s);
    }
    int extract = f->kind == XOP_EXTRACT;
    return x86_xop_emit(o, 10, code, w, extract ? 0 : d.reg, extract ? d : digit, s) &&
           x86_immediate(o, t, 4, 32);
  }
  int wide = code == 0xa2 || code == 0x80 || code == 0x81;
  if (d.kind != XMM || (width != 128 && !(wide && width == 256))) {
    return 0;
  }
  if (f->kind == XOP_MAC || f->kind == XOP_PERM) {
    /* W swaps ModR/M.r/m with the register in the trailing high nibble. */
    w = f->kind == XOP_PERM && u.kind == MEM;
    Operand rm = w ? u : t, last = w ? t : u;
    if (!x86_vec(s, width) || !x86_vec(last, width) ||
        !(x86_vec(rm, width) || x86_mem(rm, width))) {
      return 0;
    }
    x86_xop_emit(o, 8, code, w, s.reg, d, rm);
    o->bytes[o->n++] = last.reg << 4;
    return 1;
  }
  if (f->kind == XOP_COMPARE) {
    return x86_vec(s, width) && (x86_vec(t, width) || x86_mem(t, width)) &&
           x86_xop_emit(o, 8, code, 0, s.reg, d, t) && x86_immediate(o, u, 1, 8);
  }
  if (u.kind != NONE) {
    return 0;
  }
  if (f->kind == XOP_UNARY) {
    int bits = code == 0x82 ? 32 : code == 0x83 ? 64 : width;
    return t.kind == NONE && (x86_vec(s, width) || x86_mem(s, bits)) &&
           x86_xop_emit(o, 9, code, 0, 0, d, s);
  }
  if (f->kind == XOP_ROT && t.kind == IMM) {
    return (x86_vec(s, width) || x86_mem(s, width)) &&
           x86_xop_emit(o, 8, code + 0x30, 0, 0, d, s) && x86_immediate(o, t, 1, 8);
  }
  w = t.kind == MEM;
  Operand rm = w ? t : s, v = w ? s : t;
  return x86_vec(v, width) && (x86_vec(rm, width) || x86_mem(rm, width)) &&
         x86_xop_emit(o, 9, code, w, v.reg, d, rm);
}
