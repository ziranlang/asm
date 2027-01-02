/* Translate normalized scalar instructions to the compiler's typed C99 input.
 * Only numeric IDs, literals and compiler-owned spellings enter the output.
 * The saved program has ordinary integer locals and direct control flow. */
#include <stdarg.h>

typedef struct {
  const ZiranAsmIr *scalar;
  const ZiranAsmFlow *flow;
  const ZiranAsmFlow64 *wide;
  const ZiranAsmUnit *unit;
  ZiranAsmEdit edit;
  int linked;
} AsmSink;

typedef struct Portable {
  GasBuffer code;
  const ZiranAsmIr *ir;
  const AsmSink *flow;
  ZiranAsmStep64 *steps;
  struct NasmPattern *patterns;
  unsigned pattern_scope;
  size_t used, capacity;
  unsigned line;
  uint32_t registers[16];
  size_t text_end;
  unsigned entry, calls;
  int compact, terminal, stack, vectors, floating, division, memory, indirect;
  int atomics, locked, cpu, syscalls, x87, aes;
} Portable;

static int lower_emit(Assembler *a, const char *format, ...) {
  char line[512];
  va_list args;
  va_start(args, format);
  int n = vsnprintf(line, sizeof line, format, args);
  va_end(args);
  if (n < 0 || (size_t)n >= sizeof line ||
      !gas_append(&a->portable->code, line, (size_t)n)) {
    return as_fail(a, "portable assembly output limit exceeded");
  }
  return 1;
}

static const char *lower_condition(int cc) {
  static const char *const conditions[] = {
      "of", "!of", "cf", "!cf", "zf",     "!zf",    "(cf|zf)",    "!(cf|zf)",
      "sf", "!sf", "pf", "!pf", "sf!=of", "sf==of", "zf||sf!=of", "!zf&&sf==of"};
  return conditions[cc];
}

/* These records identify the translation unit or guide native object folding.
 * Validate their syntax without adding them to the executable guest image. */
static int lower_metadata(Assembler *a, const char *op, const char *args) {
  if (!strcmp(op, ".addrsig")) {
    return !*args;
  }
  if (!strcmp(op, ".addrsig_sym")) {
    return as_ident(args);
  }
  if (strcmp(op, ".file") && strcmp(op, ".ident")) {
    return -1;
  }
  if (*args++ != '"') {
    return as_fail(a, "expected a quoted assembler metadata string");
  }
  while (*args && *args != '"') {
    if (gas_byte(&args) < 0) {
      return 0;
    }
  }
  return *args == '"' && !args[1];
}

/* One stream of instructions is lowered in source order. Additional data
 * sections may occur between instructions, but a second executable section
 * would make implicit fall-through depend on the native linker layout. */
static int lower_statement_allowed(Assembler *a, const char *op) {
  static const char *const common[] = {
      ".text",        ".globl",      ".global", ".type",   ".size",   ".intel_syntax",
      ".att_syntax",  ".code64",     ".data",   ".rodata", ".bss",    ".section",
      ".pushsection", ".popsection", ".align",  ".balign", ".p2align"};
  static const char *const data[] = {".ascii", ".asciz", ".string", ".byte",
                                     ".short", ".word",  ".long",   ".quad",
                                     ".zero",  ".space", ".skip"};
  int code = (a->sections.items[a->section - 1].flags & 4) != 0;
  if (code && a->section != 1) {
    return as_fail(a, "multiple executable sections in ZX assembly");
  }
  if (*op != '.') {
    return code || as_fail(a, "instruction outside executable section in ZX assembly");
  }
  if (!strncmp(op, ".cfi_", 5)) {
    return code;
  }
  for (size_t i = 0; i < sizeof common / sizeof *common; ++i) {
    if (!strcmp(op, common[i])) {
      return 1;
    }
  }
  if (!code) {
    for (size_t i = 0; i < sizeof data / sizeof *data; ++i) {
      if (!strcmp(op, data[i])) {
        return 1;
      }
    }
  }
  return as_fail(a, "unsupported directive in ZX assembly");
}

static int lower_memory_layout(Assembler *a);
static int lower_symbol_address(Assembler *a, ziran_elf_symbol s, uint64_t *address);
static int accumulator_extension(const char *op, Operand *d, Operand *s) {
  static const struct {
    const char *intel, *gas;
    int width, reg;
  } forms[] = {{"cbw", "cbtw", 16, 0}, {"cwde", "cwtl", 32, 0}, {"cdqe", "cltq", 64, 0},
               {"cwd", "cwtd", 16, 2}, {"cdq", "cltd", 32, 2},  {"cqo", "cqto", 64, 2}};

  for (size_t i = 0; i < sizeof forms / sizeof forms[0]; ++i) {
    if (strcmp(op, forms[i].intel) && strcmp(op, forms[i].gas)) {
      continue;
    }
    Operand dst = {.kind = REG, .width = forms[i].width, .reg = forms[i].reg};
    Operand src = {.kind = REG, .width = dst.reg ? dst.width : dst.width / 2};
    *d = dst;
    *s = src;
    return 1;
  }
  return 0;
}

#include "portable_flow.inc"

static int lower_label(Assembler *a, unsigned id) {
  Portable *p = a->portable;
  if (p->flow) {
    if (!p->entry) {
      if (!p->flow->linked && strcmp(a->symbols[id - 1].name, "main")) {
        return as_fail(a, "expected main first");
      }
      p->entry = id;
    }
    p->terminal = 0;
    return flow_step(a, (ZiranAsmStep64){.op = FLOW_LABEL, .operand = id});
  }
  if (p->ir) {
    if (p->entry || strcmp(a->symbols[id - 1].name, "main")) {
      return as_fail(a, "expected a single main label in scalar IR");
    }
    p->entry = id;
    uint32_t zero = p->ir->constant_i32(p->ir->context, 0);
    for (unsigned i = 0; i < 16; ++i) {
      p->registers[i] = zero;
    }
    p->registers[4] = p->ir->constant_i32(p->ir->context, 32768);
    return zero != UINT32_MAX && p->registers[4] != UINT32_MAX;
  }
  return lower_emit(a, "L%u:;\n\f", id);
}

/* Private ZX fixup for checking forward control-flow targets after labels bind. */
enum { ZX_BRANCH_TARGET = 0x20000, ZX_CALL_TARGET };

static int lower_flow_branch(Assembler *a, unsigned id, int call, int cc) {
  Portable *p = a->portable;
  p->terminal = cc == 16;
  if (call && p->flow->wide && p->flow->wide->version >= 3) {
    return id && p->entry &&
           flow_step(a, (ZiranAsmStep64){.op = ZIRAN_ASM_CALL, .operand = id});
  }
  if (!id || !p->entry || cc < 0) {
    return as_fail(a, "unsupported scalar IR transfer");
  }
  return flow_step(a, (ZiranAsmStep64){.op = ZIRAN_ASM_JUMP,
                                       .condition = (unsigned char)cc,
                                       .operand = id});
}

static int lower_branch(Assembler *a, const char *op, Operand target, unsigned id) {
  if (a->portable->ir) {
    return as_fail(a, "unsupported scalar IR branch");
  }
  if (!target.symbol || target.value || target.width == 16) {
    return as_fail(a, "ZX branches require a local label without an offset");
  }
  Portable *p = a->portable;
  int jump = !strcmp(op, "jmp");
  if (p->flow) {
    int cc = jump ? 16 : *op == 'j' ? x86_condition(op + 1) : -1;
    return lower_flow_branch(a, id, !strcmp(op, "call"), cc);
  }
  p->terminal = jump;
  /* Delay each call until we know if its target is a local definition. Keep
   * an output byte so a call alone still counts as code in a linked unit. */
  if (!strcmp(op, "call")) {
    return id && as_fix(a, id, ZX_CALL_TARGET, p->code.len, ++p->calls) &&
           lower_emit(a, "\n");
  }
  if (!id || !as_fix(a, id, ZX_BRANCH_TARGET, as_here(a), 0)) {
    return 0;
  }
  int cc = *op == 'j' ? x86_condition(op + 1) : -1;
  if (p->terminal) {
    return lower_emit(a, "goto L%u;\n", id);
  }
  if (cc >= 0) {
    return lower_emit(a, "if(%s)goto L%u;\n", lower_condition(cc), id);
  }
  if (!strcmp(op, "jrcxz") || !strcmp(op, "jecxz")) {
    return lower_emit(a, "if(!(%sr1))goto L%u;\n", op[1] == 'e' ? "(unsigned)" : "",
                      id);
  }
  if (!strcmp(op, "loop")) {
    return lower_emit(a, "if(--r1)goto L%u;\n", id);
  }
  return as_fail(a, "unsupported branch in ZX assembly");
}

static const char *lower_type(int width) {
  return width == 8    ? "unsigned char"
         : width == 16 ? "unsigned short"
         : width == 32 ? "unsigned"
                       : "unsigned long long";
}

#include "portable_start.inc"
#include "portable_mapping.inc"
#include "portable_memory.inc"
#include "portable_dispatch.inc"

static int lower_read(Assembler *a, const char *name, Operand v, int width) {
  if (v.kind == MEM || (v.kind == IMM && v.symbol)) {
    return lower_memory_read(a, name, v, width);
  }
  if (v.kind == IMM && !v.symbol) {
    uint64_t value = v.value;
    if (width == 8 || width == 16 || width == 32) {
      value &= (UINT64_C(1) << width) - 1;
    }
    return lower_emit(a, "%s=%lluULL;", name, (unsigned long long)value);
  }
  if (v.kind != REG) {
    return as_fail(a, "ZX assembly requires an integer register or constant");
  }
  if (v.width == 64) {
    return lower_emit(a, "%s=r%d;", name, v.reg);
  }
  return lower_emit(a, "%s=(%s)(r%d%s);", name, lower_type(v.width), v.reg & 15,
                    v.reg >= 16 ? ">>8" : "");
}

/* A 32-bit write clears the upper half. Narrow writes preserve every other bit. */
static int lower_write(Assembler *a, Operand d, const char *value) {
  if (d.kind == MEM) {
    return lower_memory_write(a, d, value);
  }
  if (d.reg == 4) {
    a->portable->stack = 1;
  }
  if (d.width == 64) {
    return lower_emit(a, "r%d=%s;\n", d.reg, value);
  }
  if (d.width == 32) {
    return lower_emit(a, "r%d=(%s)(%s);\n", d.reg, lower_type(d.width), value);
  }
  int shift = d.reg >= 16 ? 8 : 0, reg = d.reg & 15;
  unsigned mask = d.width == 16 ? 65535 : 255;
  return lower_emit(a, "r%d=(r%d&~%uULL)|(((%s)&%uULL)<<%d);\n", reg, reg,
                    mask << shift, value, mask, shift);
}

/* A CMP compares two operands already narrowed to the same width. Keeping
 * equality on those operands lets LLVM combine CF | ZF into a single unsigned
 * comparison, without a second branch for the equality case. */
static int lower_status(Assembler *a, int w, int cmp) {
  return lower_emit(a, "zf=%s;sf=t>>%d;pf=(0x9669u>>((t^(t>>4))&15))&1;\n",
                    cmp ? "x==y" : "t==0", w - 1);
}

static int lower_shift(Assembler *a, Operand d, int digit, int n) {
  int w = d.width;
  if (n == 1 && !lower_emit(a, "y=1;")) {
    return 0;
  }
  if (!lower_emit(a, "y&=%d;t=x;if(y){", w == 64 ? 63 : 31)) {
    return 0;
  }
  if (digit == 4 || digit == 6) {
    if (!lower_emit(a, "cf=y<=%d&&((x>>(%d-y))&1);t=(%s)(x<<y);of=(t>>%d)^cf;", w, w,
                    lower_type(w), w - 1)) {
      return 0;
    }
  } else {
    if (!lower_emit(a, "cf=(x>>(y-1))&1;of=x>>%d;t=x>>y;", w - 1)) {
      return 0;
    }
    if (digit == 7 && !lower_emit(a, "if(of)t=(%s)(~((~x&(~0ULL>>%d))>>y));of=0;",
                                  lower_type(w), 64 - w)) {
      return 0;
    }
  }
  return lower_status(a, w, 0) && lower_emit(a, "}") && lower_write(a, d, "t");
}

/* Step at most 63 times so a 65-bit carry ring needs no extended C type.
 * Full byte/word turns still replace CF for ROL/ROR. Only a masked count
 * of one defines a new OF. Other status flags are untouched. */
static int lower_rotate(Assembler *a, Operand d, int digit, int n) {
  int w = d.width, right = digit & 1;
  const char *incoming = digit >= 2 ? "cf" : "u";
  if (!lower_emit(a, "v=%s&%d;y=v;t=x;while(y){", n == 1 ? "1" : "y",
                  w == 64 ? 63 : 31)) {
    return 0;
  }
  if (right) {
    if (!lower_emit(a, "u=t&1;t=(t>>1)|((unsigned long long)%s<<%d);", incoming,
                    w - 1)) {
      return 0;
    }
  } else if (!lower_emit(a, "u=t>>%d;t=(%s)((t<<1)|%s);", w - 1, lower_type(w),
                         incoming)) {
    return 0;
  }
  return lower_emit(a, "cf=u;--y;}if(v==1)of=(t>>%d)^", w - 1) &&
         (right ? lower_emit(a, "((t>>%d)&1);", w - 2) : lower_emit(a, "cf;")) &&
         lower_write(a, d, "t");
}

static int lower_bits(Assembler *a, const char *op, Operand d) {
  int w = d.width;
  if (w >= 32 && !strcmp(op, "bswap")) {
    return lower_emit(a, "t=0;y=%d;while(y){t=(t<<8)|(x&255);x>>=8;--y;}", w / 8) &&
           lower_write(a, d, "t");
  }
  if (!strcmp(op, "bt") || !strcmp(op, "bts") || !strcmp(op, "btr") ||
      !strcmp(op, "btc")) {
    if (!lower_emit(a, "u=1ULL<<(y&%d);cf=(x&u)!=0;", w - 1)) {
      return 0;
    }
    return !op[2] || lower_write(a, d,
                                 op[2] == 's'   ? "x|u"
                                 : op[2] == 'r' ? "x&~u"
                                                : "x^u");
  }
  if (!strcmp(op, "popcnt")) {
    return lower_emit(a, "zf=y==0;cf=of=sf=pf=0;t=0;while(y){y&=y-1;++t;}") &&
           lower_write(a, d, "t");
  }
  int scan = !strcmp(op, "bsf") || !strcmp(op, "bsr");
  int reverse = !strcmp(op, "bsr") || !strcmp(op, "lzcnt");
  if (!scan && !reverse && strcmp(op, "tzcnt")) {
    return as_fail(a, "unsupported integer instruction in ZX assembly");
  }
  if (!lower_emit(a, "t=%d;if(y){t=0;", w)) {
    return 0;
  }
  if (reverse) {
    if (!lower_emit(a, "while(!(y&(1ULL<<%d))){y<<=1;++t;}", w - 1)) {
      return 0;
    }
  } else if (!lower_emit(a, "while(!(y&1)){y>>=1;++t;}")) {
    return 0;
  }
  if (scan) {
    return (!reverse || lower_emit(a, "t=%d-t;", w - 1)) &&
           lower_emit(a, "}else t=x;zf=y==0;") && lower_write(a, d, "t");
  }
  return lower_emit(a, "}cf=y==0;zf=t==0;") && lower_write(a, d, "t");
}

static int lower_arithmetic(Assembler *a, const char *op, Operand d, int n) {
  int w = d.width;
  int digit = x86_shift_digit(op);
  if (digit >= 0 && digit < 4) {
    return lower_rotate(a, d, digit, n);
  }
  if (digit >= 4) {
    return lower_shift(a, d, digit, n);
  }
  int increment = !strcmp(op, "inc") || !strcmp(op, "dec");
  int borrow = !strcmp(op, "sbb");
  int carry = borrow || !strcmp(op, "adc");
  int subtract = !strcmp(op, "sub") || !strcmp(op, "cmp") || !strcmp(op, "dec") ||
                 !strcmp(op, "neg") || borrow;
  int compare = !strcmp(op, "cmp") || !strcmp(op, "test");
  if (increment && !lower_emit(a, "y=1;")) {
    return 0;
  }
  if (!strcmp(op, "neg") && !lower_emit(a, "y=x;x=0;")) {
    return 0;
  }
  if (!strcmp(op, "not")) {
    return lower_write(a, d, "~x");
  }
  if (!strcmp(op, "imul") && n >= 2) {
    /* Compute low bits unsigned. Magnitudes give the exact signed overflow
     * predicate, including MIN * -1, without a wider integer type. */
    return lower_emit(a,
                      "t=(%s)(x*y);u=x>>%d;v=y>>%d;if(u)x=(%s)(0ULL-x);"
                      "if(v)y=(%s)(0ULL-y);cf=of=y&&x>((1ULL<<%d)-(u==v))/y;\n",
                      lower_type(w), w - 1, w - 1, lower_type(w), lower_type(w),
                      w - 1) &&
           lower_write(a, d, "t");
  }
  if (subtract || increment || carry || !strcmp(op, "add")) {
    const char *extra = carry ? (subtract ? "-cf" : "+cf") : "";
    if (!lower_emit(a, "t=(%s)(x%sy%s);of=((%s(x^y)&(x^t))>>%d)&1;", lower_type(w),
                    subtract ? "-" : "+", extra, subtract ? "" : "~", w - 1)) {
      return 0;
    }
    /* With carry in, equality also indicates wrap. Avoid forming y+1,
     * which itself wraps at UINT64_MAX. INC and DEC leave CF unchanged. */
    const char *flag = subtract ? "x<y" : "t<x";
    if (carry) {
      flag = subtract ? "(x<y)|((x==y)&cf)" : "(t<x)|((t==x)&cf)";
    }
    if (!increment && !lower_emit(a, "cf=%s;", flag)) {
      return 0;
    }
  } else {
    const char *operation = !strcmp(op, "and") || !strcmp(op, "test") ? "&"
                            : !strcmp(op, "or")                       ? "|"
                            : !strcmp(op, "xor")                      ? "^"
                                                                      : NULL;
    if (!operation) {
      return lower_bits(a, op, d);
    }
    if (!lower_emit(a, "t=x%sy;cf=of=0;", operation)) {
      return 0;
    }
  }
  return lower_status(a, w, compare && subtract) && (compare || lower_write(a, d, "t"));
}

/* DIV reads the divisor before writing either implicit result. A high half
 * at least as large as the divisor means quotient overflow (or division by
 * zero). For RDX:RAX, shift one dividend bit at a time without a C99 u128. */
static int lower_div(Assembler *a, Operand divisor) {
  int w = divisor.width;
  Operand quotient = {.kind = REG, .width = w, .reg = 0};
  Operand remainder = {.kind = REG, .width = w, .reg = w == 8 ? 16 : 2};
  a->portable->division = 1;
  if (!lower_read(a, "x", divisor, w) || !lower_read(a, "y", remainder, w) ||
      !lower_read(a, "t", quotient, w) || !lower_emit(a, "if(y>=x)abort();")) {
    return 0;
  }
  if (w == 64) {
    if (!lower_emit(a, "if(!y){y=t%%x;t/=x;}else{for(u=64;u;--u){v=y>>63;"
                       "y=(y<<1)|(t>>63);t<<=1;if(v||y>=x){y-=x;t|=1;}}}")) {
      return 0;
    }
  } else if (!lower_emit(a, "u=(y<<%d)|t;t=u/x;y=u%%x;", w)) {
    return 0;
  }
  return lower_write(a, quotient, "t") && lower_write(a, remainder, "y");
}

#include "portable_integer.inc"
#include "portable_string.inc"
#include "portable_vector.inc"
#include "portable_x87.inc"

#include "portable_atomic.inc"
#include "portable_push.inc"

static int lower_instruction(Assembler *a, const char *op, Operand *v, int n) {
  Portable *p = a->portable;
  Operand d = v[0], s = v[1];
  p->terminal = 0;
  if (!n && !strcmp(op, "emms")) {
    p->x87 = 1;
    return lower_emit(a, "fn=0;\n");
  }
  if (*op == 'f') {
    p->x87 = p->floating = 1;
    return lower_x87(a, op, v, n);
  }
  if (vector_register(d) || vector_register(s) || d.kind == KREG || s.kind == KREG ||
      (n == 2 && d.kind == REG && s.kind == MEM && scalar_conversion_op(op))) {
    return lower_vector(a, op, v, n);
  }
  if (n == 2 &&
      (!strcmp(op, "xadd") || !strcmp(op, "cmpxchg") || !strcmp(op, "xchg"))) {
    return lower_exchange(a, op, d, s);
  }
  int string = lower_string(a, op, v, n);
  if (string >= 0) {
    return string;
  }
  int extra = lower_integer_extra(a, op, v, n);
  if (extra >= 0) {
    return extra;
  }
  if (a->nasm && n == 1 && d.kind == REG && d.width == 64 &&
      (!strcmp(op, "jmp") || !strcmp(op, "call"))) {
    p->indirect = 1;
    p->terminal = !strcmp(op, "jmp");
    if (!lower_read(a, "x", d, 64)) {
      return 0;
    }
    if (p->terminal) {
      return lower_emit(a, "goto indirect;\n");
    }
    p->stack = 1;
    unsigned site = ++p->calls;
    return lower_emit(
        a, "ZX_GUEST_CALL();r4=guest_push(stack,r4,%uULL);goto indirect;C%u:;\n", site,
        site);
  }
  if (!n && (!strcmp(op, "ret") || !strcmp(op, "retq"))) {
    p->terminal = 1;
    return lower_emit(a, "goto done;\n");
  }
  if (!strcmp(op, "nop") || !strcmp(op, "endbr64") || (!n && !strcmp(op, "nopq"))) {
    return 1;
  }
  if (!n && (!strcmp(op, "stc") || !strcmp(op, "clc") || !strcmp(op, "cmc"))) {
    return lower_emit(a, "cf=%s;\n", *op == 's' ? "1" : op[1] == 'l' ? "0" : "!cf");
  }
  if (!strcmp(op, "leave") || !strcmp(op, "leaveq")) {
    if (!lower_emit(a, "r4=r5;")) {
      return 0;
    }
    d = (Operand){.kind = REG, .width = 64, .reg = 5};
    op = "pop";
  }
  if (!strcmp(op, "push")) {
    return lower_push(a, d, n);
  }
  if (d.kind == MEM && !d.width && s.kind == REG) {
    d.width = s.width;
  }
  if (d.kind != REG && d.kind != MEM) {
    return as_fail(a, "unsupported destination in ZX assembly");
  }
  if (n == 1 && !strcmp(op, "div")) {
    return lower_div(a, d);
  }
  if (!strcmp(op, "pop") && d.width == 64) {
    p->stack = 1;
    return lower_emit(a, "x=guest_pop(stack,r4);r4+=8;\n") && lower_write(a, d, "x");
  }
  if (!strncmp(op, "set", 3) && x86_condition(op + 3) >= 0) {
    d.width = 8;
    return lower_write(a, d, lower_condition(x86_condition(op + 3)));
  }
  if (!strcmp(op, "lea") && s.kind == MEM) {
    return lower_memory_address(a, s) && lower_write(a, d, "ma");
  }
  if ((!strcmp(op, "movsx") || !strcmp(op, "movzx") || !strcmp(op, "movsxd")) &&
      !s.width) {
    return as_fail(a, "expected source width for extending move in ZX assembly");
  }
  if (!strcmp(op, "mov") || !strcmp(op, "movabs") || !strcmp(op, "movzx")) {
    /* A full register move or a zero-extending load can write the result
     * directly. Narrow destinations must retain their other bytes. */
    if (d.kind == REG && d.width >= 32 && s.width <= d.width) {
      char reg[16];
      snprintf(reg, sizeof reg, "r%d", d.reg);
      if (d.reg == 4) {
        p->stack = 1;
      }
      return lower_read(a, reg, s, d.width) && lower_emit(a, "\n");
    }
    return lower_read(a, "y", s, d.width) && lower_write(a, d, "y");
  }
  /* Register self-tests and clears are common in generated assembly.
   * Preserve all defined condition codes, including even parity of zero. */
  if (n == 2 && d.kind == REG && s.kind == REG && d.reg == s.reg &&
      d.width == s.width) {
    if (!strcmp(op, "test")) {
      return lower_read(a, "t", d, d.width) && lower_emit(a, "cf=of=0;") &&
             lower_status(a, d.width, 0);
    }
    if (!strcmp(op, "xor") || !strcmp(op, "sub") || !strcmp(op, "cmp")) {
      return lower_emit(a, "cf=of=sf=0;zf=pf=1;\n") &&
             (!strcmp(op, "cmp") || lower_write(a, d, "0"));
    }
  }
  /* A register bit index addresses a signed bit string in memory. Split it
   * into a word displacement and an in-word bit before reading the operand. */
  if (d.kind == MEM && s.kind == REG &&
      (!strcmp(op, "bt") || !strcmp(op, "bts") || !strcmp(op, "btr") ||
       !strcmp(op, "btc"))) {
    int w = d.width;
    if (!lower_read(a, "y", s, w) || !lower_memory_access(a, d, w) ||
        !lower_emit(a,
                    "v=(y^(1ULL<<%d))-(1ULL<<%d);ma+=(v>>3)&~%dULL;"
                    "if(v>>63)ma-=1ULL<<61;",
                    w - 1, w - 1, w / 8 - 1) ||
        (d.address == 32 && !lower_emit(a, "ma=(unsigned)ma;")) ||
        !lower_emit(a, "x=mem_access(stack,ma,%d,0,0);u=1ULL<<(y&%d);cf=(x&u)!=0;",
                    w / 8, w - 1)) {
      return 0;
    }
    return !op[2] || lower_emit(a, "mem_access(stack,ma,%d,1,x%su);\n", w / 8,
                                op[2] == 's'   ? "|"
                                : op[2] == 'r' ? "&~"
                                               : "^");
  }
  if (n == 3 && !strcmp(op, "imul")) {
    if (!lower_read(a, "x", s, d.width) || !lower_read(a, "y", v[2], d.width)) {
      return 0;
    }
  } else {
    if (n > 2 || !lower_read(a, "x", d, d.width)) {
      return 0;
    }
    if (n == 2 && !lower_read(a, "y", s, d.width)) {
      return 0;
    }
  }
  if (!strcmp(op, "movsx") || !strcmp(op, "movsxd")) {
    return lower_emit(a, "y=(y^(1ULL<<%d))-(1ULL<<%d);", s.width - 1, s.width - 1) &&
           lower_write(a, d, "y");
  }
  if (!strncmp(op, "cmov", 4) && x86_condition(op + 4) >= 0) {
    return lower_emit(a, "if(%s)x=y;", lower_condition(x86_condition(op + 4))) &&
           lower_write(a, d, "x");
  }
  return lower_arithmetic(a, op, d, n);
}

/* All reads in this slice are 32-bit. Upper halves and flags are dead
 * because instructions that can observe them are rejected at this entry. */
static int lower_scalar_ir(Assembler *a, const char *op, Operand *v, int n) {
  Portable *p = a->portable;
  const ZiranAsmIr *ir = p->ir;
  if (!p->entry || p->terminal) {
    return as_fail(a, "instruction outside scalar IR main");
  }
  if (!n && (!strcmp(op, "ret") || !strcmp(op, "retq"))) {
    p->terminal = 1;
    return ir->return_i32(ir->context, p->registers[0]);
  }
  Operand d = v[0], s = v[1];
  if (n != 2 || d.kind != REG || d.width != 32 || (unsigned)d.reg >= 16 || s.symbol ||
      (s.kind != IMM && (s.kind != REG || s.width != 32 || (unsigned)s.reg >= 16))) {
    return as_fail(a, "unsupported scalar IR operands");
  }
  uint32_t value = s.kind == IMM ? ir->constant_i32(ir->context, (uint32_t)s.value)
                                 : p->registers[s.reg];
  if (value == UINT32_MAX) {
    return 0;
  }
  if (!strcmp(op, "add")) {
    value = ir->add_i32(ir->context, p->registers[d.reg], value);
  } else if (!strcmp(op, "sub")) {
    value = ir->sub_i32(ir->context, p->registers[d.reg], value);
  } else if (strcmp(op, "mov")) {
    return as_fail(a, "unsupported scalar IR operation");
  }
  p->registers[d.reg] = value;
  return value != UINT32_MAX;
}

/* Memory XCHG always locks, with or without an explicit prefix. */
static int lower_prefixed(Assembler *a, const char *op, Operand *v, int n, int lock) {
  if (a->portable->flow) {
    int atomic = lock || (n == 2 && !strcmp(op, "xchg") &&
                          (v[0].kind == MEM || v[1].kind == MEM));
    if (atomic && (!a->portable->flow->unit || a->portable->flow->unit->version < 8)) {
      return as_fail(a, "atomic memory operation requires assembly unit v8");
    }
    a->portable->locked = atomic;
    int ok = flow_instruction(a, op, v, n);
    a->portable->locked = 0;
    return ok;
  }
  if (a->portable->ir) {
    return !lock && lower_scalar_ir(a, op, v, n);
  }
  if (!lock &&
      !(n == 2 && !strcmp(op, "xchg") && (v[0].kind == MEM || v[1].kind == MEM))) {
    return lower_instruction(a, op, v, n);
  }
  a->portable->atomics = 1;
  a->portable->locked = 1;
  int ok = lower_emit(a, "mem_enter();") && lower_instruction(a, op, v, n) &&
           lower_emit(a, "mem_leave();\n");
  a->portable->locked = 0;
  return ok;
}

static const char *lower_console(const char *name) {
  return !strcmp(name, "putchar")   ? "putchar((int)r7)"
         : !strcmp(name, "getchar") ? "getchar()"
                                    : NULL;
}

/* The guest return address is observable through memory or a modified RSP.
 * Only inline console calls if the program cannot observe the guest stack.
 * Otherwise preserve the same checked call/return protocol as local calls. */
enum { CALL_FRAGMENT_SIZE = 96 };

static int lower_call(Assembler *a, const ziran_elf_reloc *r, char *out) {
  unsigned site = (unsigned)r->addend;
  int n;
  if (a->portable->stack) {
    n = snprintf(out, CALL_FRAGMENT_SIZE,
                 "ZX_GUEST_CALL();r4=guest_push(stack,r4,%uULL);goto L%u;C%u:;\n", site,
                 r->symbol, site);
  } else {
    const char *call = lower_console(a->symbols[r->symbol - 1].name);
    if (!call) {
      return 0;
    }
    n = snprintf(out, CALL_FRAGMENT_SIZE, "r0=(unsigned)%s;\n", call);
  }
  return n > 0 && n < CALL_FRAGMENT_SIZE;
}

static int lower_body(Assembler *a, GasBuffer body) {
  Portable *p = a->portable;
  size_t start = 0;
  for (size_t i = 0; i < a->nrel; ++i) {
    const ziran_elf_reloc *r = &a->relocs[i];
    if (r->type != ZX_CALL_TARGET) {
      continue;
    }
    if (r->offset < start || r->offset >= body.len ||
        !gas_append(&p->code, body.data + start, (size_t)r->offset - start)) {
      return as_fail(a, "invalid ZX call position or output limit exceeded");
    }
    start = (size_t)r->offset + 1;
    char call[CALL_FRAGMENT_SIZE];
    if (!lower_call(a, r, call) || !gas_append(&p->code, call, strlen(call))) {
      return 0;
    }
  }
  return gas_append(&p->code, body.data + start, body.len - start);
}

#include "portable_share.inc"

/* A linked object can have a private label named main. Only exports can
 * select its entry. A Linux _start takes precedence over an ordinary main
 * that it might call. A single source still accepts its local main. */
static int lower_finish(Assembler *a, char **program, int linked) {
  Portable *p = a->portable;
  int process = 0;
  for (size_t i = 0; i < a->nsym; ++i) {
    const ziran_elf_symbol *s = &a->symbols[i];
    if (!s->section || (linked && !s->bind)) {
      continue;
    }
    if (a->nasm && s->bind == 1 && !strcmp(s->name, "_start")) {
      p->entry = (unsigned)i + 1;
      process = p->stack = 1;
      break;
    }
    if (!strcmp(s->name, "main")) {
      p->entry = (unsigned)i + 1;
    }
  }
  if (!p->entry) {
    return as_fail(a, linked
                          ? "NASM link requires global main or _start"
                          : "ZX assembly requires a main label or global NASM _start");
  }
  if (a->symbols[p->entry - 1].section != 1 ||
      a->symbols[p->entry - 1].value >= p->text_end) {
    return as_fail(a, "ZX assembly entry must be an instruction in .text");
  }
  for (size_t i = 0; i < a->nrel; ++i) {
    const ziran_elf_reloc *r = &a->relocs[i];
    unsigned section = a->symbols[r->symbol - 1].section;
    if ((r->type == ZX_CALL_TARGET || r->type == ZX_BRANCH_TARGET) && section == 1 &&
        a->symbols[r->symbol - 1].value >= p->text_end) {
      return as_fail(a, "ZX branch targets the end of the text section");
    }
    if (r->type == ZX_CALL_TARGET && section) {
      p->stack = 1;
    }
    if ((r->type == ZX_BRANCH_TARGET || r->type == ZX_CALL_TARGET) && section &&
        section != 1) {
      return as_fail(a, "ZX branch target must be in the text section");
    }
  }
  if (!p->terminal) {
    return as_fail(a, "ZX assembly may fall through the end of the text section");
  }
  if (p->terminal == 2 && !lower_emit(a, "abort();\n")) {
    return 0;
  }
  /* Resolve local definitions first. Unresolved console calls use the same
   * C99 stdio implementation as other programs, with the System V argument. */
  int console = 0;
  for (size_t i = 0; i < a->nsym; i++) {
    if (a->symbols[i].section) {
      continue;
    }
    if (a->nasm && a->symbols[i].bind == 2) {
      /* A guarded weak import has address zero. Actually transferring to
       * that missing definition must trap, including through a direct call. */
      p->stack = 1;
      if (!lower_emit(a, "L%u:abort();\n\f", (unsigned)i + 1)) {
        return 0;
      }
      continue;
    }
    const char *call = lower_console(a->symbols[i].name);
    if (!call) {
      return as_fail(a, "undefined symbol in ZX assembly");
    }
    console = 1;
    if (!lower_emit(a, "L%u:r0=(unsigned)%s;goto done;\n\f", (unsigned)i + 1, call)) {
      return 0;
    }
  }
  /* Leave small functions as straight-line C. In large bodies repeated
   * expression trees cost more than the shared dispatch and operand data. */
  p->compact = p->code.len >= 256 * 1024;
  if (!p->compact &&
      ((p->indirect && !lower_indirect_dispatch(a)) || !lower_emit(a, "done:;\n") ||
       (process && !lower_start_return(a)) || (p->stack && !lower_return_dispatch(a)) ||
       !lower_emit(a, "return (int)r0;}\n"))) {
    return 0;
  }
  GasBuffer body = p->code;
  p->code = (GasBuffer){0};
  int ok =
      (!p->syscalls ||
       (lower_emit(
            a, "#ifndef _POSIX_C_SOURCE\n#define _POSIX_C_SOURCE 200809L\n#endif\n") &&
        lower_mapping_prelude(a))) &&
      (!p->compact || shared_prelude(a)) && lower_memory_prelude(a) &&
      (!p->syscalls || lower_syscall_prelude(a)) &&
      (!process || lower_start_prelude(a)) && (!p->stack || lower_stack_prelude(a)) &&
      (!p->calls || !p->stack ||
       lower_emit(a, "#define ZX_GUEST_CALL() %s\n",
                  process ? "(++entry_depth)" : "((void)0)")) &&
      (!p->cpu || lower_emit(a, "#include <ziran_value.h>\n")) &&
      (!p->vectors || gas_append(&p->code, vector_helpers, strlen(vector_helpers))) &&
      (!p->aes ||
       gas_append(&p->code, vector_aes_helpers, strlen(vector_aes_helpers))) &&
      (!p->vectors ||
       gas_append(&p->code, vector_pack_helpers, strlen(vector_pack_helpers))) &&
      (!p->floating || p->vectors ||
       lower_emit(a, "typedef unsigned long long Word;\n")) &&
      (!p->floating ||
       gas_append(&p->code, vector_fp_helpers, strlen(vector_fp_helpers))) &&
      lower_emit(a,
                 "%s%sint main(%s){\n"
                 "unsigned long long r0=0,r1=0,r2=0,r3=0,r4=32768,r5=0,r6=0,r7=0,"
                 "r8=0,r9=0,r10=0,r11=0,r12=0,r13=0,r14=0,r15=0,x,y,t,u,v,ma;\n"
                 "unsigned zf=0,sf=0,cf=0,of=0,pf=0,df=0;%s%s%s\n",
                 console ? "#include <stdio.h>\n" : "",
                 p->compact || p->stack || p->division || p->indirect || p->x87
                     ? "#include <stdlib.h>\n"
                     : "",
                 process ? "int argc,char **argv" : "void",
                 p->stack ? "static unsigned long long stack[4096];" : "",
                 p->vectors ? "Word m,h;unsigned i,j,w,c,N,l,b;" : "",
                 p->x87 ? x87_locals : "") &&
      (!process || lower_start_init(a)) &&
      (p->compact ? lower_shared(a, &body, process)
                  : lower_emit(a, "goto L%u;\n", p->entry) && lower_body(a, body));
  free(body.data);
  if (ok) {
    *program = p->code.data;
  }
  return ok;
}
