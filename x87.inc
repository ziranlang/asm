#ifndef ZIRAN_ASM_X87_INC
#define ZIRAN_ASM_X87_INC

/* x87 memory formats select the opcode, not the integer operand-size prefix.
 * Only environment and full-state transfers use 66 to select a layout. */
enum {
  X87_READ = 1,  /* Optional explicit ST(0) before the memory source. */
  X87_WRITE = 2, /* Optional explicit ST(0) after the memory destination. */
  X87_WAIT = 4,
  X87_ENV16 = 8,
  X87_ENV32 = 16,
  X87_REXW = 32
};

typedef struct {
  const char *name, *suffix;
  unsigned bits, opcode, digit, flags;
} X87Memory;

/* D8/DC use real operands, DE/DA use integers, with the same ModR/M digits. */
#define X87_ARITH(name, digit)                                                         \
  {"f" #name, "s", 32, 0xd8, digit, X87_READ},                                         \
      {"f" #name, "l", 64, 0xdc, digit, X87_READ},                                     \
      {"fi" #name, "s", 16, 0xde, digit, X87_READ}, {                                  \
    "fi" #name, "l", 32, 0xda, digit, X87_READ                                         \
  }
#define X87_ENV(name, code, digit, small, large, flags)                                \
  {#name, "s", small * 8, code, digit, X87_ENV16 | flags}, {                           \
    #name, "l", large * 8, code, digit, X87_ENV32 | flags                              \
  }
static const X87Memory x87_memory[] = {
    X87_ARITH(add, 0),
    X87_ARITH(mul, 1),
    X87_ARITH(com, 2),
    X87_ARITH(comp, 3),
    X87_ARITH(sub, 4),
    X87_ARITH(subr, 5),
    X87_ARITH(div, 6),
    X87_ARITH(divr, 7),
    {"fld", "s", 32, 0xd9, 0, X87_READ},
    {"fld", "l", 64, 0xdd, 0, X87_READ},
    {"fld", "t", 80, 0xdb, 5, X87_READ},
    {"fst", "s", 32, 0xd9, 2, X87_WRITE},
    {"fst", "l", 64, 0xdd, 2, X87_WRITE},
    {"fstp", "s", 32, 0xd9, 3, X87_WRITE},
    {"fstp", "l", 64, 0xdd, 3, X87_WRITE},
    {"fstp", "t", 80, 0xdb, 7, X87_WRITE},
    {"fild", "s", 16, 0xdf, 0, X87_READ},
    {"fild", "l", 32, 0xdb, 0, X87_READ},
    {"fild", "ll", 64, 0xdf, 5, X87_READ},
    {"fist", "s", 16, 0xdf, 2, X87_WRITE},
    {"fist", "l", 32, 0xdb, 2, X87_WRITE},
    {"fistp", "s", 16, 0xdf, 3, X87_WRITE},
    {"fistp", "l", 32, 0xdb, 3, X87_WRITE},
    {"fistp", "ll", 64, 0xdf, 7, X87_WRITE},
    {"fisttp", "s", 16, 0xdf, 1, X87_WRITE},
    {"fisttp", "l", 32, 0xdb, 1, X87_WRITE},
    {"fisttp", "ll", 64, 0xdd, 1, X87_WRITE},
    {"fbld", "", 80, 0xdf, 4, X87_READ},
    {"fbstp", "", 80, 0xdf, 6, X87_WRITE},
    {"fldcw", "w", 16, 0xd9, 5, 0},
    {"fnstcw", "w", 16, 0xd9, 7, 0},
    {"fstcw", "w", 16, 0xd9, 7, X87_WAIT},
    {"fnstsw", "w", 16, 0xdd, 7, 0},
    {"fstsw", "w", 16, 0xdd, 7, X87_WAIT},
    X87_ENV(fldenv, 0xd9, 4, 14, 28, 0),
    X87_ENV(fnstenv, 0xd9, 6, 14, 28, 0),
    X87_ENV(fstenv, 0xd9, 6, 14, 28, X87_WAIT),
    X87_ENV(frstor, 0xdd, 4, 94, 108, 0),
    X87_ENV(fnsave, 0xdd, 6, 94, 108, 0),
    X87_ENV(fsave, 0xdd, 6, 94, 108, X87_WAIT),
    {"fxsave", "", 4096, 0x0fae, 0, 0},
    {"fxrstor", "", 4096, 0x0fae, 1, 0},
    {"fxsave64", "", 4096, 0x0fae, 0, X87_REXW},
    {"fxrstor64", "", 4096, 0x0fae, 1, X87_REXW},
};
#undef X87_ARITH
#undef X87_ENV

static int x87_mem_form(X86Output *o, const char *op, Operand d, Operand s) {
  Operand mem = d.kind == MEM ? d : s;
  unsigned direction = 0;
  if (s.kind != NONE) {
    Operand top = d.kind == MEM ? s : d;
    if (top.kind != ST || top.reg != 0) {
      return 0;
    }
    direction = d.kind == MEM ? X87_WRITE : X87_READ;
  }
  for (size_t i = 0; i < sizeof x87_memory / sizeof *x87_memory; ++i) {
    const X87Memory *f = &x87_memory[i];
    size_t len = strlen(f->name);
    if (strncmp(op, f->name, len) || !x86_mem(mem, f->bits) ||
        (direction && !(f->flags & direction))) {
      continue;
    }
    const char *suffix = op + len;
    int width = f->flags & X87_ENV16   ? 16
                : f->flags & X87_ENV32 ? 32
                : f->flags & X87_REXW  ? 64
                                       : 0;
    if (*suffix) {
      /* The s/l layout selectors also disambiguate unsized Intel memory. */
      if ((o->intel && !(f->flags & (X87_ENV16 | X87_ENV32))) ||
          (strcmp(suffix, f->suffix) &&
           (strcmp(suffix, "q") || strcmp(f->suffix, "ll")))) {
        continue;
      }
    } else if (mem.width <= 0) {
      if (f->flags & (X87_ENV16 | X87_ENV32)) {
        if (width != (o->mode == 16 ? 16 : 32)) {
          continue;
        }
      } else if (f->flags & (X87_READ | X87_WRITE) && *f->suffix) {
        /* GAS defaults to single real or short integer. Intel needs a size. */
        if (o->intel || strcmp(f->suffix, "s")) {
          continue;
        }
      }
    }
    if (f->flags & X87_WAIT) {
      /* WAIT is a separate instruction, ahead of any address override. */
      memmove(o->bytes + 1, o->bytes, (size_t)o->n);
      o->bytes[0] = 0x9b;
      ++o->n;
    }
    return x86_group(o, width, f->opcode, f->digit, mem);
  }
  return 0;
}

static int x87_control(X86Output *o, const char *op) {
  static const struct {
    const char *name;
    unsigned code;
    int legacy_only;
  } controls[] = {
      {"fneni", 0xdbe0, 0},   {"feni", 0x9bdbe0, 0},
      {"fndisi", 0xdbe1, 0},  {"fdisi", 0x9bdbe1, 0},
      {"fnsetpm", 0xdbe4, 0}, {"fsetpm", 0x9bdbe4, 0},
      {"femms", 0x0f0e, 0},   {"frstpm", 0xdbe5, 1},
      {"ftstp", 0xd9e6, 1},   {"frint2", 0xdbfc, 1},
      {"frichop", 0xddfc, 1}, {"frinear", 0xdffc, 1},
  };
  for (size_t i = 0; i < sizeof controls / sizeof *controls; ++i) {
    if (!strcmp(op, controls[i].name)) {
      return (!controls[i].legacy_only || o->mode != 64) &&
             x86_opcode(o, 0, 0, controls[i].code, (Operand){0}, (Operand){0});
    }
  }
  return x86_fixed(o, op);
}

/* Each nonzero column is the two-byte opcode with ST(i)'s low bits clear.
 * One-operand spellings imply ST(0) on the other side. */
static int x86_x87(X86Output *o, const char *op, Operand d, Operand s) {
  static const struct {
    const char *name;
    unsigned top_dest, stack_dest;
  } forms[] = {
      /* D8 and DC are both possible when both registers are ST(0). */
#define X87_PAIR(name, top, stack) \
  {#name, top, stack}, {#name ".d8", top, 0}, {#name ".dc", 0, stack}
      X87_PAIR(fadd, 0xd8c0, 0xdcc0), X87_PAIR(fmul, 0xd8c8, 0xdcc8),
      X87_PAIR(fsub, 0xd8e0, 0xdce8), X87_PAIR(fsubr, 0xd8e8, 0xdce0),
      X87_PAIR(fdiv, 0xd8f0, 0xdcf8), X87_PAIR(fdivr, 0xd8f8, 0xdcf0),
#undef X87_PAIR
      /* Duplicate register encodings use their opcode and ModR/M base. */
      {"fcom.dcd0", 0xdcd0, 0},  {"fcomp.dcd8", 0xdcd8, 0},
      {"fcomp.ded0", 0xded0, 0}, {"fxch.ddc8", 0xddc8, 0},
      {"fxch.dfc8", 0xdfc8, 0},  {"fstp.d9d8", 0, 0xd9d8},
      {"fstp.dfd0", 0, 0xdfd0},  {"fstp.dfd8", 0, 0xdfd8},
      {"faddp", 0, 0xdec0},      {"fmulp", 0, 0xdec8},     {"fsubp", 0, 0xdee8},
      {"fsubrp", 0, 0xdee0},     {"fdivp", 0, 0xdef8},     {"fdivrp", 0, 0xdef0},
      {"fld", 0xd9c0, 0},        {"fxch", 0xd9c8, 0},      {"fst", 0, 0xddd0},
      {"fstp", 0, 0xddd8},       {"fstpnce", 0, 0xd9d8},   {"fcom", 0xd8d0, 0},
      {"fcomp", 0xd8d8, 0},      {"fucom", 0xdde0, 0},     {"fucomp", 0xdde8, 0},
      {"fcomi", 0xdbf0, 0},      {"fucomi", 0xdbe8, 0},    {"fcomip", 0xdff0, 0},
      {"fucomip", 0xdfe8, 0},    {"fcompi", 0xdff0, 0},    {"fucompi", 0xdfe8, 0},
      {"fcmovb", 0xdac0, 0},     {"fcmove", 0xdac8, 0},    {"fcmovbe", 0xdad0, 0},
      {"fcmovu", 0xdad8, 0},     {"fcmovnb", 0xdbc0, 0},   {"fcmovne", 0xdbc8, 0},
      {"fcmovnbe", 0xdbd0, 0},   {"fcmovnu", 0xdbd8, 0},
  };

  if (d.kind == NONE) {
    return s.kind == NONE && x87_control(o, op);
  }
  if (d.kind == MEM || s.kind == MEM) {
    return x87_mem_form(o, op, d, s);
  }
  if (d.kind == REG && d.width == 16 && d.reg == 0 && s.kind == NONE) {
    /* The legacy FSTDW and FSTSG forms are absent in long mode. */
    const char *name = op + (op[1] == 'n' ? 2 : 1);
    int code = !strcmp(name, "stsw")   ? 0xe0
               : !strcmp(name, "stdw") ? 0xe1
               : !strcmp(name, "stsg") ? 0xe2
                                       : 0;
    if (!code || (code != 0xe0 && o->mode == 64)) {
      return 0;
    }
    if (op[1] != 'n') {
      o->bytes[o->n++] = 0x9b;
    }
    o->bytes[o->n++] = 0xdf;
    o->bytes[o->n++] = code;
    return 1;
  }
  if (d.kind != ST || (s.kind != NONE && s.kind != ST)) {
    return 0;
  }
  if (!strcmp(op, "ffree") || !strcmp(op, "ffreep")) {
    return s.kind == NONE && x86_plus_reg(o, 0, op[5] == 'p' ? 0xdfc0 : 0xddc0, d);
  }
  for (size_t i = 0; i < sizeof forms / sizeof *forms; ++i) {
    if (strcmp(op, forms[i].name)) {
      continue;
    }
    if (s.kind == NONE && !strncmp(op, "fcmov", 5)) {
      return 0;
    }
    if (forms[i].top_dest && (s.kind == NONE || d.reg == 0)) {
      return x86_plus_reg(o, 0, forms[i].top_dest, s.kind == NONE ? d : s);
    }
    unsigned code = forms[i].stack_dest;
    if (!code || (s.kind == ST && s.reg != 0)) {
      return 0;
    }
    /* The historical AT&T names swap SUB/SUBR and DIV/DIVR when ST(i)
     * is the destination. Pop forms use this direction as well. */
    if (!o->intel && (code >> 8 == 0xdc || code >> 8 == 0xde) && (code & 0x20)) {
      code ^= 8;
    }
    return x86_plus_reg(o, 0, code, d);
  }
  return 0;
}

#endif
