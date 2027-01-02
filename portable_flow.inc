/* Keep labels symbolic until the existing assembler has checked fixups.
 * Strip label records before publishing handles to the compiler. */
enum { FLOW_ADDRESS = 254, FLOW_LABEL = 255 };

static int flow_grow(Assembler *a, size_t needed) {
  Portable *p = a->portable;
  size_t capacity = p->capacity ? p->capacity : 64;
  while (capacity < needed) {
    capacity *= 2;
    if (capacity > ASM_LIMIT / sizeof *p->steps) {
      return as_fail(a, "IR input too large");
    }
  }
  ZiranAsmStep64 *steps = realloc(p->steps, capacity * sizeof *steps);
  if (!steps) {
    return as_fail(a, "cannot allocate IR steps");
  }
  p->steps = steps;
  p->capacity = capacity;
  return 1;
}

static int flow_step(Assembler *a, ZiranAsmStep64 step) {
  Portable *p = a->portable;
  if (p->used == p->capacity && !flow_grow(a, p->used + 1)) {
    return 0;
  }
  step.line = p->line;
  p->steps[p->used++] = step;
  return 1;
}

static int flow_memory_bound(Assembler *a, const char *op, Operand d, Operand s,
                             unsigned id) {
  int store = d.kind == MEM, lea = !strcmp(op, "lea");
  Operand m = store ? d : s, r = store ? s : d;
  if ((!lea && strcmp(op, "mov")) || (lea && store) || r.kind != REG ||
      (r.reg != ZIRAN_ASM_TEMP && (unsigned)r.reg >= (r.width == 8 ? 20u : 16u)) ||
      (r.width != 8 && r.width != 16 && r.width != 32 && r.width != 64) ||
      (m.symbol && !a->portable->flow->unit) || m.base > 16 ||
      (m.base == 16 && (!m.symbol || m.index >= 0)) || m.index >= 16 ||
      m.address == 16 || m.value < INT32_MIN || m.value > INT32_MAX) {
    return as_fail(a, "unsupported IR memory transfer");
  }
  if (m.symbol) {
    if (!id) {
      id = as_symbol(a, m.symbol);
    }
    if (!id || !as_fix(a, id, 0, as_here(a), 0) ||
        !flow_step(a, (ZiranAsmStep64){.op = FLOW_ADDRESS, .operand = id})) {
      return 0;
    }
    if (m.base == 16) {
      m.base = -1;
    }
  }
  uint64_t address = (uint32_t)m.value | ((uint64_t)(m.base + 1) << 32) |
                     ((uint64_t)(m.index + 1) << 40) |
                     ((uint64_t)(m.index < 0 ? 1 : m.scale) << 48) |
                     ((uint64_t)(m.address == 32 ? 32 : 64) << 56);
  return flow_step(
      a, (ZiranAsmStep64){.op = lea     ? ZIRAN_ASM_LEA
                                : store ? ZIRAN_ASM_STORE
                                        : ZIRAN_ASM_LOAD,
                          .condition = a->portable->locked ? ZIRAN_ASM_LOCKED : 0,
                          .operand = address,
                          .reg = r.reg,
                          .width = r.width});
}

static int flow_memory(Assembler *a, const char *op, Operand d, Operand s) {
  return flow_memory_bound(a, op, d, s, 0);
}

/* Keep address evaluation inside one instruction. For a memory destination
 * the source is read before the store, and the arithmetic cannot change
 * either address register. The consumer can therefore reuse the same address. */
static int flow_compound(Assembler *a, const char *op, Operand d, Operand s, int code,
                         int carry) {
  int extend = !strcmp(op, "movzx") || !strcmp(op, "movsx") || !strcmp(op, "movsxd");
  int store = d.kind == MEM;
  Operand m = store ? d : s, r = store ? s : d;
  if (extend &&
      (d.kind != REG || (unsigned)d.reg >= 16 ||
       (s.width != 8 && s.width != 16 && s.width != 32) || s.width >= d.width ||
       (s.kind != MEM &&
        (s.kind != REG || (unsigned)s.reg >= (s.width == 8 ? 20u : 16u))))) {
    return as_fail(a, "unsupported extending move");
  }
  unsigned width = m.width ? m.width : r.width;
  Operand temp = {.kind = REG, .reg = ZIRAN_ASM_TEMP, .width = width};
  if (extend) {
    if (s.kind == MEM && !flow_memory(a, "mov", temp, s)) {
      return 0;
    }
    return flow_step(
        a, (ZiranAsmStep64){.op = ZIRAN_ASM_MOV,
                            .reg = d.reg,
                            .width = d.width,
                            .operand = s.kind == MEM ? ZIRAN_ASM_TEMP : s.reg,
                            .condition = s.width |
                                         (strcmp(op, "movzx") ? ZIRAN_ASM_SIGNED : 0)});
  }
  if (!strcmp(op, "lea") || (!strcmp(op, "mov") && r.kind == REG)) {
    return flow_memory(a, op, d, s);
  }
  if ((r.kind != REG && (!store || r.kind != IMM || r.symbol)) ||
      (r.kind == REG &&
       (r.width != (int)width || (unsigned)r.reg >= (width == 8 ? 20u : 16u)))) {
    return as_fail(a, "unsupported IR compound operand");
  }
  if (code < 0) {
    return as_fail(a, "unsupported IR compound operation");
  }
  if (code != ZIRAN_ASM_MOV && !flow_memory(a, "mov", temp, m)) {
    return 0;
  }
  ZiranAsmStep64 step = {.op = code,
                         .condition = carry,
                         .width = width,
                         .reg = store ? ZIRAN_ASM_TEMP : d.reg,
                         .operand = store ? s.reg : ZIRAN_ASM_TEMP};
  if (s.kind == IMM) {
    step.reg |= ZIRAN_ASM_IMMEDIATE;
    step.operand = (uint64_t)s.value;
  }
  return flow_step(a, step) &&
         (!store || code == ZIRAN_ASM_CMP || code == ZIRAN_ASM_TEST ||
          flow_memory(a, "mov", m, temp));
}

/* Normalize three-operand IMUL to a source move and a multiply. Only the
 * immediate remains to be read, so replacing the destination is safe. */
static int flow_imul(Assembler *a, Operand *v, int n) {
  Operand d = v[0], x = v[1];
  if (d.kind != REG || (unsigned)d.reg >= 16 ||
      (d.width != 16 && d.width != 32 && d.width != 64) ||
      (n == 3 && (v[2].kind != IMM || v[2].symbol)) ||
      (x.kind == REG && ((unsigned)x.reg >= 16 || x.width != d.width)) ||
      (x.kind == MEM && x.width && x.width != d.width) ||
      (x.kind != MEM && x.kind != REG && (n != 2 || x.kind != IMM || x.symbol))) {
    return as_fail(a, "unsupported IR multiply operands");
  }
  if (x.kind == MEM) {
    Operand target = d;
    if (n == 2) {
      target.reg = ZIRAN_ASM_TEMP;
    }
    if (!flow_memory(a, "mov", target, x)) {
      return 0;
    }
    x = target;
  }
  if (n == 3) {
    if (d.reg != x.reg && !flow_step(a, (ZiranAsmStep64){.op = ZIRAN_ASM_MOV,
                                                         .reg = d.reg,
                                                         .width = d.width,
                                                         .operand = x.reg})) {
      return 0;
    }
    x = v[2];
  }
  ZiranAsmStep64 step = {
      .op = ZIRAN_ASM_IMUL, .reg = d.reg, .width = d.width, .operand = x.reg};
  if (x.kind == IMM) {
    step.reg |= ZIRAN_ASM_IMMEDIATE;
    step.operand = (uint64_t)x.value;
  }
  return flow_step(a, step);
}

static int flow_unary(Assembler *a, Operand d, unsigned op, unsigned cc) {
  unsigned width = op == ZIRAN_ASM_SET ? 8 : d.width;
  if ((width != 8 && width != 16 && width != 32 && width != 64) ||
      (d.width && d.width != (int)width) ||
      (op == ZIRAN_ASM_BSWAP && (width < 32 || d.kind != REG)) ||
      (d.kind != MEM &&
       (d.kind != REG || (unsigned)d.reg >= (width == 8 ? 20u : 16u)))) {
    return as_fail(a, "unsupported IR unary operand");
  }
  Operand temp = {.kind = REG, .width = width, .reg = ZIRAN_ASM_TEMP};
  if (d.kind == MEM && op != ZIRAN_ASM_SET && !flow_memory(a, "mov", temp, d)) {
    return 0;
  }
  ZiranAsmStep64 step = {.op = op,
                         .condition = cc,
                         .width = width,
                         .reg = d.kind == MEM ? ZIRAN_ASM_TEMP : d.reg};
  return flow_step(a, step) && (d.kind != MEM || flow_memory(a, "mov", d, temp));
}

static int flow_cmov(Assembler *a, Operand d, Operand s, int cc) {
  if (d.kind != REG || (unsigned)d.reg >= 16 ||
      (d.width != 16 && d.width != 32 && d.width != 64) ||
      (s.width && s.width != d.width) ||
      (s.kind != MEM && (s.kind != REG || (unsigned)s.reg >= 16))) {
    return as_fail(a, "unsupported IR conditional move");
  }
  /* The source is read even when the condition is false. */
  if (s.kind == MEM) {
    Operand temp = {.kind = REG, .width = d.width, .reg = ZIRAN_ASM_TEMP};
    if (!flow_memory(a, "mov", temp, s)) {
      return 0;
    }
    s = temp;
  }
  return flow_step(a, (ZiranAsmStep64){.op = ZIRAN_ASM_CMOV,
                                       .reg = d.reg,
                                       .width = d.width,
                                       .operand = s.reg,
                                       .condition = cc});
}

static int flow_copy_reg(Assembler *a, int d, int s, int width) {
  return flow_step(
      a, (ZiranAsmStep64){.op = ZIRAN_ASM_MOV, .reg = d, .operand = s, .width = width});
}

/* Save the old destination until the write completes. A memory address
 * may itself contain the register that receives the old value. */
static int flow_exchange(Assembler *a, Operand d, Operand s, const char *op) {
  int add = !strcmp(op, "xadd"), compare = !strcmp(op, "cmpxchg");
  /* XCHG is symmetric. Canonicalize register order across dialects. */
  if (!add && !compare &&
      (s.kind == MEM || (s.kind == REG && d.kind == REG && d.reg > s.reg))) {
    Operand x = d;
    d = s;
    s = x;
  }
  int width = s.width;
  unsigned limit = width == 8 ? 20 : 16;
  if ((width != 8 && width != 16 && width != 32 && width != 64) || s.kind != REG ||
      (unsigned)s.reg >= limit || (d.width && d.width != width) ||
      (d.kind != MEM && (d.kind != REG || (unsigned)d.reg >= limit))) {
    return as_fail(a, "unsupported IR exchange operands");
  }
  Operand tmp = {.kind = REG, .reg = ZIRAN_ASM_TEMP, .width = width};
  if (d.kind == MEM && !flow_memory(a, "mov", tmp, d)) {
    return 0;
  }
  int dest = d.kind == MEM ? ZIRAN_ASM_TEMP : d.reg;
  if (compare) {
    /* Write even on a miss. The accumulator may be an address register,
     * so replace it only after the checked store has completed. */
    if (!flow_copy_reg(a, ZIRAN_ASM_SAVED, dest, width) ||
        !flow_step(a, (ZiranAsmStep64){.op = ZIRAN_ASM_CMP,
                                       .reg = 0,
                                       .operand = dest,
                                       .width = width}) ||
        !flow_step(a, (ZiranAsmStep64){.op = ZIRAN_ASM_WRITE_IF,
                                       .reg = dest,
                                       .operand = s.reg,
                                       .width = width,
                                       .condition = 4}) ||
        (d.kind == MEM && !flow_memory(a, "mov", d, tmp))) {
      return 0;
    }
    return flow_step(a, (ZiranAsmStep64){.op = ZIRAN_ASM_WRITE_IF,
                                         .reg = 0,
                                         .operand = ZIRAN_ASM_SAVED,
                                         .width = width,
                                         .condition = 5});
  }
  int same = dest == s.reg;
  if (!same && !flow_copy_reg(a, ZIRAN_ASM_SAVED, dest, width)) {
    return 0;
  }
  if (!flow_step(a, (ZiranAsmStep64){.op = add ? ZIRAN_ASM_ADD : ZIRAN_ASM_MOV,
                                     .reg = dest,
                                     .operand = s.reg,
                                     .width = width})) {
    return 0;
  }
  if (d.kind == MEM && !flow_memory(a, "mov", d, tmp)) {
    return 0;
  }
  return same || flow_copy_reg(a, s.reg, ZIRAN_ASM_SAVED, width);
}

static int vector_register(Operand r);
static uint64_t lower_text_address(uint64_t offset);

/* Infer constants only within one straight-line sequence. Stop at every
 * label and control transfer, and at implicit or partial register writes.
 * This lets consumers select a provider without guessing across a join. */
static int flow_known_word(const Portable *p, unsigned reg, uint32_t *value) {
  for (size_t i = p->used; i;) {
    const ZiranAsmStep64 *s = p->steps + --i;
    if (s->op == FLOW_ADDRESS || s->op == ZIRAN_ASM_STORE || s->op == ZIRAN_ASM_CMP ||
        s->op == ZIRAN_ASM_TEST) {
      continue;
    }
    if (s->op > ZIRAN_ASM_TEST && s->op != ZIRAN_ASM_LOAD && s->op != ZIRAN_ASM_LEA) {
      break;
    }
    unsigned d = s->reg & 31;
    if (d >= ZIRAN_ASM_TEMP || (d & 15) != reg) {
      continue;
    }
    if (s->width < 32) {
      break;
    }
    if (s->op == ZIRAN_ASM_MOV && (s->reg & ZIRAN_ASM_IMMEDIATE) && !s->condition) {
      *value = s->operand;
      return 1;
    }
    if (s->op == ZIRAN_ASM_XOR && !(s->reg & ZIRAN_ASM_IMMEDIATE) &&
        s->operand == reg) {
      *value = 0;
      return 1;
    }
    break;
  }
  return 0;
}

#include "portable_flow_xmm.inc"
#include "portable_flow_ymm.inc"
#include "portable_flow_x87.inc"

static int flow_scalar(Assembler *a, Operand *v, unsigned code, int carry) {
  Portable *p = a->portable;
  int width = v[0].width;
  unsigned limit = width == 8 ? 20 : 16;
  int narrow = p->flow->wide || p->flow->flow->version >= 2;
  int valid = width == 32 || (width == 64 && p->flow->wide) ||
              (narrow && (width == 8 || width == 16));
  if (v[0].kind != REG || (unsigned)v[0].reg >= limit || !valid || v[1].symbol ||
      (v[1].kind != IMM &&
       (v[1].kind != REG || v[1].width != width || (unsigned)v[1].reg >= limit))) {
    return as_fail(a, "unsupported IR operands");
  }
  ZiranAsmStep64 step = {
      .op = code, .reg = v[0].reg, .width = width, .condition = carry};
  if (v[1].kind == IMM) {
    step.reg |= ZIRAN_ASM_IMMEDIATE;
    step.operand = (uint64_t)v[1].value;
  } else {
    step.operand = (unsigned)v[1].reg;
  }
  return flow_step(a, step);
}

static int flow_instruction(Assembler *a, const char *op, Operand *v, int n) {
  Portable *p = a->portable;
  int v19 = p->flow->unit && p->flow->unit->version >= 19;
  if (!p->entry || (p->terminal == 1 && !v19)) {
    return as_fail(a, "instruction outside IR block");
  }
  p->terminal = 0;
  /* Use the encoder's exact mnemonic classification before considering
   * extensions. ADC and SBB share the ADD and SUB operations from v19. */
  if (n == 2 && (v[0].kind == REG || v[0].kind == MEM) &&
      (v[1].kind == REG || v[1].kind == IMM || v[1].kind == MEM)) {
    int digit = x86_alu_digit(op);
    int memory = v[0].kind == MEM || v[1].kind == MEM;
    if (digit >= 0) {
      static const unsigned char codes[] = {
          ZIRAN_ASM_ADD, ZIRAN_ASM_OR,  ZIRAN_ASM_ADD, ZIRAN_ASM_SUB,  ZIRAN_ASM_AND,
          ZIRAN_ASM_SUB, ZIRAN_ASM_XOR, ZIRAN_ASM_CMP, ZIRAN_ASM_TEST, ZIRAN_ASM_MOV};
      int carry = digit == 2 || digit == 3 ? ZIRAN_ASM_USE_CARRY : 0;
      if (carry && !v19) {
        return as_fail(a, "unsupported IR instruction");
      }
      if (!memory) {
        return flow_scalar(a, v, codes[digit], carry);
      }
      if (p->flow->wide && p->flow->wide->version >= 2 && p->flow->unit &&
          p->flow->unit->version >= 2) {
        return flow_compound(a, op, v[0], v[1], codes[digit], carry);
      }
    } else if (!memory && !strcmp(op, "movabs")) {
      return flow_scalar(a, v, ZIRAN_ASM_MOV, 0);
    }
  }
  if (v19 && !n && !strcmp(op, "cmc")) {
    return flow_step(a, (ZiranAsmStep64){.op = ZIRAN_ASM_CARRY, .operand = 2});
  }
  int v18 = p->flow->unit && p->flow->unit->version >= 18;
  if (v18 && !n &&
      (!strcmp(op, "pause") || !strcmp(op, "nop") || !strcmp(op, "nopq") ||
       !strcmp(op, "endbr64"))) {
    return 1;
  }
  if (n == 1 && p->flow->unit && p->flow->unit->version >= 17 &&
      (!strcmp(op, "jmp") || !strcmp(op, "call"))) {
    Operand x = v[0];
    if (x.kind == MEM) {
      Operand tmp = {.kind = REG, .reg = ZIRAN_ASM_TEMP, .width = 64};
      if (!flow_memory(a, "mov", tmp, x)) {
        return 0;
      }
      x = tmp;
    } else if (x.kind != REG || x.width != 64 || (unsigned)x.reg >= 16) {
      return as_fail(a, "unsupported indirect operand");
    }
    p->indirect = 1;
    p->terminal = *op == 'j';
    return flow_step(
               a,
               (ZiranAsmStep64){.op = ZIRAN_ASM_TARGET, .reg = x.reg, .width = 64}) &&
           flow_step(
               a, (ZiranAsmStep64){.op = p->terminal ? ZIRAN_ASM_JUMP : ZIRAN_ASM_CALL,
                                   .condition = p->terminal ? 16 : 0});
  }
  if (p->flow->unit && p->flow->unit->version >= 13 &&
      (*op == 'f' || !strcmp(op, "emms"))) {
    return flow_x87(a, op, v, n);
  }
  if (*op == 'v' && p->flow->unit && p->flow->unit->version >= 26) {
    return flow_ymm(a, op, v, n);
  }
  if (p->flow->unit && p->flow->unit->version >= 15) {
    if (p->flow->unit->version >= 25 && (*op == 'a' || !strcmp(op, "pclmulqdq"))) {
      static const char *const names[] = {"aesenc", "aesenclast", "aeskeygenassist",
                                          "pclmulqdq"};
      for (unsigned i = 0; i < sizeof names / sizeof *names; ++i) {
        if (strcmp(op, names[i])) {
          continue;
        }
        int control = i >= ZIRAN_XMM_AESKEYGENASSIST;
        if (n != 2 + control || (control && (v[2].kind != IMM || v[2].symbol)) ||
            (v[1].kind == MEM && v[1].width && v[1].width != 128)) {
          return as_fail(a, "unsupported packed control operands");
        }
        return flow_xmm(a, "extended", v[0], v[1],
                        (i << 8) | (control ? v[2].value & 255 : 0));
      }
    }
    if (n == 3 && !strcmp(op, "cmpps") && v[2].kind == IMM && !v[2].symbol &&
        (v[2].value & 7) == 1) {
      return flow_xmm(a, "cmpltps", v[0], v[1], -1);
    }
    if (n == 3 &&
        (!strcmp(op, "pshufd") || !strcmp(op, "shufps") || !strcmp(op, "pshuflw") ||
         !strcmp(op, "pshufhw")) &&
        v[2].kind == IMM && !v[2].symbol) {
      return flow_xmm(a, op, v[0], v[1], v[2].value & 255);
    }
    if (n == 2 && (!strcmp(op, "bsf") || !strcmp(op, "bsr")) && v[0].kind == REG &&
        (unsigned)v[0].reg < 16) {
      Operand src = v[1];
      if (src.kind == MEM) {
        Operand tmp = {.kind = REG, .reg = ZIRAN_ASM_TEMP, .width = v[0].width};
        if (!flow_memory(a, "mov", tmp, src)) {
          return 0;
        }
        src = tmp;
      } else if (src.kind != REG || (unsigned)src.reg >= 16) {
        return as_fail(a, "unsupported scan source");
      }
      return flow_step(a, (ZiranAsmStep64){.op = ZIRAN_ASM_SCAN,
                                           .reg = v[0].reg,
                                           .operand = src.reg,
                                           .width = v[0].width,
                                           .condition = op[2] == 'r'});
    }
  }
  if (n == 2 && p->flow->unit && p->flow->unit->version >= 12 &&
      (v[0].kind == XMM || v[1].kind == XMM || !strcmp(op, "cvttsd2si") ||
       !strcmp(op, "cvttss2si") || !strcmp(op, "cvtsd2si") ||
       !strcmp(op, "cvtss2si"))) {
    return flow_xmm(a, op, v[0], v[1], -1);
  }
  if (!n && p->flow->unit && p->flow->unit->version >= 11) {
    if (!strcmp(op, "syscall")) {
      uint32_t nr = 0, fd = 0;
      int known = flow_known_word(p, 0, &nr);
      int console = flow_known_word(p, 7, &fd) && fd < 3;
      uint64_t pc = lower_text_address(as_here(a) + 2);
      if (pc > UINT32_MAX) {
        return as_fail(a, "IR syscall address out of range");
      }
      p->terminal = 2;
      return flow_step(a, (ZiranAsmStep64){.op = ZIRAN_ASM_SYSCALL,
                                           .reg = console ? fd : 255,
                                           .condition = known,
                                           .width = 64,
                                           .operand = ((uint64_t)nr << 32) | pc});
    }
    if (!strcmp(op, "hlt") || !strcmp(op, "ud2")) {
      p->terminal = 1;
      return flow_step(a, (ZiranAsmStep64){.op = ZIRAN_ASM_ABORT});
    }
  }
  if (!n && (!strcmp(op, "ret") || !strcmp(op, "retq"))) {
    p->terminal = 1;
    return flow_step(a, (ZiranAsmStep64){.op = ZIRAN_ASM_RETURN});
  }
  if (p->flow->wide && p->flow->wide->version >= 2) {
    if (p->flow->unit && p->flow->unit->version >= 10) {
      if (!n && (!strcmp(op, "clc") || !strcmp(op, "stc"))) {
        return flow_step(
            a, (ZiranAsmStep64){.op = ZIRAN_ASM_CARRY, .operand = *op == 's'});
      }
      if (n == 2 && !strcmp(op, "cmpxchg")) {
        return flow_exchange(a, v[0], v[1], op);
      }
    }
    if (p->flow->unit && p->flow->unit->version >= 9) {
      if (!n && (!strcmp(op, "cld") || !strcmp(op, "std"))) {
        return flow_step(
            a, (ZiranAsmStep64){.op = ZIRAN_ASM_DIRECTION, .operand = *op == 's'});
      }
      /* Do not classify scalar SIMD MOVSD as a string instruction. */
      const char *name = !strncmp(op, "rep ", 4) ? op + 4 : op;
      if (strlen(name) == 5 && strchr("bwldq", name[4]) &&
          (!strncmp(name, "movs", 4) || !strncmp(name, "stos", 4) ||
           !strncmp(name, "lods", 4)) &&
          !vector_register(v[0]) && !vector_register(v[1])) {
        unsigned code = *name == 'm'   ? ZIRAN_ASM_MOVS
                        : *name == 's' ? ZIRAN_ASM_STOS
                                       : ZIRAN_ASM_LODS;
        unsigned bits = name[4] == 'b'   ? 8
                        : name[4] == 'w' ? 16
                        : name[4] == 'q' ? 64
                                         : 32;
        unsigned address = v[0].address == 32 || v[1].address == 32 ? 32 : 64;
        return flow_step(a, (ZiranAsmStep64){.op = code,
                                             .operand = address,
                                             .condition = name != op,
                                             .width = bits});
      }
    }
    if (p->flow->unit && p->flow->unit->version >= 8 && n == 2 &&
        (!strcmp(op, "xchg") || !strcmp(op, "xadd"))) {
      return flow_exchange(a, v[0], v[1], op);
    }
    if (p->flow->unit && p->flow->unit->version >= 7) {
      if (n == 1 && !strncmp(op, "set", 3) && x86_condition(op + 3) >= 0) {
        return flow_unary(a, v[0], ZIRAN_ASM_SET, x86_condition(op + 3));
      }
      if (n == 2 && !strncmp(op, "cmov", 4) && x86_condition(op + 4) >= 0) {
        return flow_cmov(a, v[0], v[1], x86_condition(op + 4));
      }
      if (n == 1 &&
          (!strcmp(op, "neg") || !strcmp(op, "not") || !strcmp(op, "bswap"))) {
        return flow_unary(a, v[0],
                          *op == 'b'     ? ZIRAN_ASM_BSWAP
                          : op[1] == 'e' ? ZIRAN_ASM_NEG
                                         : ZIRAN_ASM_NOT,
                          0);
      }
    }
    if (p->flow->unit && p->flow->unit->version >= 6) {
      if (!n && (!strcmp(op, "cpuid") || !strcmp(op, "xgetbv"))) {
        return flow_step(
            a, (ZiranAsmStep64){.op = *op == 'c' ? ZIRAN_ASM_CPUID : ZIRAN_ASM_XGETBV});
      }
      unsigned modify = !v19                 ? 0
                        : !strcmp(op, "bts") ? ZIRAN_ASM_BIT_SET
                        : !strcmp(op, "btr") ? ZIRAN_ASM_BIT_RESET
                        : !strcmp(op, "btc") ? ZIRAN_ASM_BIT_FLIP
                                             : 0;
      if (n == 2 && (!strcmp(op, "bt") || modify)) {
        int memory = v[0].kind == MEM && p->flow->unit->version >= 23;
        unsigned width = memory && !v[0].width ? v[1].width : v[0].width;
        if ((!memory && (v[0].kind != REG || (unsigned)v[0].reg >= 16)) ||
            (width != 16 && width != 32 && width != 64) || p->locked) {
          return as_fail(a, "unsupported IR bit base");
        }
        Operand temp = {.kind = REG, .reg = ZIRAN_ASM_TEMP, .width = width};
        ZiranAsmStep64 step = {.op = ZIRAN_ASM_BT,
                               .reg = memory ? ZIRAN_ASM_TEMP : v[0].reg,
                               .width = width,
                               .condition = modify};
        unsigned address = 0;
        if (v[1].kind == IMM && !v[1].symbol) {
          step.reg |= ZIRAN_ASM_IMMEDIATE;
          step.operand = v[1].value & (width - 1);
        } else if (v[1].kind == REG && (unsigned)v[1].width == width &&
                   (unsigned)v[1].reg < 16) {
          step.operand = v[1].reg;
          address = ZIRAN_ASM_BIT_STRING | v[1].reg;
        } else {
          return as_fail(a, "unsupported IR bit index");
        }
        if (memory) {
          if (!flow_memory(a, "mov", temp, v[0])) {
            return 0;
          }
          p->steps[p->used - 1].condition = address;
        }
        if (!flow_step(a, step)) {
          return 0;
        }
        if (memory && modify) {
          if (!flow_memory(a, "mov", v[0], temp)) {
            return 0;
          }
          p->steps[p->used - 1].condition = address;
        }
        return 1;
      }
    }
    if (p->flow->unit && p->flow->unit->version >= 5 && (n == 2 || n == 3) &&
        !strcmp(op, "imul")) {
      return flow_imul(a, v, n);
    }
    int signed_ops = p->flow->unit && p->flow->unit->version >= 14;
    Operand dst, src;
    if (!n && signed_ops && accumulator_extension(op, &dst, &src)) {
      return flow_step(
          a, (ZiranAsmStep64){.op = dst.reg ? ZIRAN_ASM_SIGN_HIGH : ZIRAN_ASM_MOV,
                              .width = dst.width,
                              .reg = dst.reg,
                              .condition = dst.reg ? 0 : ZIRAN_ASM_SIGNED | src.width});
    }
    int product = p->flow->unit && p->flow->unit->version >= 22 &&
                  (!strcmp(op, "mul") || !strcmp(op, "imul"));
    if (p->flow->unit && p->flow->unit->version >= 4 && n == 1 &&
        (product || !strcmp(op, "div") || (signed_ops && !strcmp(op, "idiv")))) {
      Operand x = v[0];
      if (x.kind == MEM) {
        Operand tmp = {.kind = REG, .reg = ZIRAN_ASM_TEMP, .width = x.width};
        if (!flow_memory(a, "mov", tmp, x)) {
          return 0;
        }
        x = tmp;
      } else if (x.kind != REG || (unsigned)x.reg >= (x.width == 8 ? 20u : 16u) ||
                 (x.width != 8 && x.width != 16 && x.width != 32 && x.width != 64)) {
        return as_fail(a, "unsupported IR multiplicative operand");
      }
      return flow_step(
          a, (ZiranAsmStep64){.op = product ? ZIRAN_ASM_PRODUCT : ZIRAN_ASM_DIV,
                              .reg = x.reg,
                              .width = x.width,
                              .condition = *op == 'i' ? ZIRAN_ASM_SIGNED : 0});
    }
    int rotate = v18 && (!strcmp(op, "rol") || !strcmp(op, "ror") ||
                         !strcmp(op, "rcl") || !strcmp(op, "rcr"));
    int pair = p->flow->unit && p->flow->unit->version >= 24 && n == 3 &&
               (!strcmp(op, "shld") || !strcmp(op, "shrd"));
    if (pair || (p->flow->unit && p->flow->unit->version >= 3 && (n == 1 || n == 2) &&
                 (!strcmp(op, "shl") || !strcmp(op, "sal") || !strcmp(op, "shr") ||
                  !strcmp(op, "sar") || rotate))) {
      Operand x = v[0], count = n >= 2 ? v[n - 1] : (Operand){.kind = IMM, .value = 1};
      if (pair) {
        if (x.kind == MEM && !x.width) {
          x.width = v[1].width;
        }
        if (v[1].kind != REG || (unsigned)v[1].reg >= 16 || x.width != v[1].width ||
            x.width == 8) {
          return as_fail(a, "unsupported double shift source");
        }
      }
      Operand tmp = {.kind = REG, .reg = ZIRAN_ASM_TEMP, .width = x.width};
      if (count.symbol ||
          (count.kind != IMM &&
           (count.kind != REG || count.reg != 1 || count.width != 8)) ||
          (x.kind != MEM &&
           (x.kind != REG || (unsigned)x.reg >= (x.width == 8 ? 20u : 16u))) ||
          (x.width != 8 && x.width != 16 && x.width != 32 && x.width != 64)) {
        return as_fail(a, "unsupported IR shift operands");
      }
      if (x.kind == MEM && !flow_memory(a, "mov", tmp, x)) {
        return 0;
      }
      ZiranAsmStep64 step = {.op = op[2] == 'l'   ? ZIRAN_ASM_SHL
                                   : op[1] == 'a' ? ZIRAN_ASM_SAR
                                                  : ZIRAN_ASM_SHR,
                             .reg = x.kind == MEM ? ZIRAN_ASM_TEMP : x.reg,
                             .width = x.width,
                             .operand = 1};
      if (pair) {
        step.condition = ZIRAN_ASM_DOUBLE_SHIFT | v[1].reg;
      }
      if (rotate) {
        step.op = ZIRAN_ASM_ROL + (op[1] == 'c' ? 2 : 0) + (op[2] == 'r');
      }
      if (count.kind == IMM) {
        step.reg |= ZIRAN_ASM_IMMEDIATE;
        step.operand = (uint64_t)count.value & (x.width == 64 ? 63 : 31);
      }
      return flow_step(a, step) && (x.kind != MEM || flow_memory(a, "mov", x, tmp));
    }
    if (p->flow->unit && p->flow->unit->version >= 2 && n == 1 &&
        (!strcmp(op, "inc") || !strcmp(op, "dec"))) {
      Operand x = v[0];
      Operand tmp = {.kind = REG, .reg = ZIRAN_ASM_TEMP, .width = x.width};
      if (x.kind == MEM) {
        if (!flow_memory(a, "mov", tmp, x)) {
          return 0;
        }
      } else if (x.kind != REG || (unsigned)x.reg >= (x.width == 8 ? 20u : 16u)) {
        return as_fail(a, "unsupported IR increment operand");
      }
      ZiranAsmStep64 step = {.op = *op == 'i' ? ZIRAN_ASM_ADD : ZIRAN_ASM_SUB,
                             .reg = (x.kind == MEM ? ZIRAN_ASM_TEMP : x.reg) |
                                    ZIRAN_ASM_IMMEDIATE,
                             .width = x.width,
                             .operand = 1,
                             .condition = ZIRAN_ASM_KEEP_CARRY};
      return flow_step(a, step) && (x.kind != MEM || flow_memory(a, "mov", x, tmp));
    }
    if (p->flow->unit && p->flow->unit->version >= 2 && n == 2 &&
        (v[0].kind == MEM || v[1].kind == MEM || !strcmp(op, "movzx") ||
         !strcmp(op, "movsx") || !strcmp(op, "movsxd"))) {
      return flow_compound(a, op, v[0], v[1], -1, 0);
    }
    if (n == 2 && (v[0].kind == MEM || v[1].kind == MEM)) {
      return flow_memory(a, op, v[0], v[1]);
    }
    if (n == 1 && (!strcmp(op, "push") || !strcmp(op, "pop"))) {
      int push = !strcmp(op, "push");
      Operand x = v[0];
      if (v18 && x.kind == MEM && (!x.width || x.width == 64)) {
        Operand tmp = {.kind = REG, .reg = ZIRAN_ASM_TEMP, .width = 64};
        ZiranAsmStep64 step = {.op = push ? ZIRAN_ASM_PUSH : ZIRAN_ASM_POP,
                               .width = 64,
                               .reg = ZIRAN_ASM_TEMP};
        /* PUSH reads the old SP. POP computes its destination after increment. */
        return push ? flow_memory(a, "mov", tmp, x) && flow_step(a, step)
                    : flow_step(a, step) && flow_memory(a, "mov", x, tmp);
      }
      if (push && x.kind == IMM && !x.symbol && (!x.width || x.width == 64)) {
        return flow_step(a, (ZiranAsmStep64){.op = ZIRAN_ASM_PUSH,
                                             .reg = ZIRAN_ASM_IMMEDIATE,
                                             .width = 64,
                                             .operand = (uint64_t)x.value});
      }
      if (x.kind != REG || x.width != 64 || (unsigned)x.reg >= 16) {
        return as_fail(a, "unsupported IR stack operand");
      }
      return flow_step(a, (ZiranAsmStep64){.op = push ? ZIRAN_ASM_PUSH : ZIRAN_ASM_POP,
                                           .reg = x.reg,
                                           .width = 64});
    }
  }
  return as_fail(a, "unsupported IR instruction");
}

static int flow_unit(Assembler *a, uint32_t count) {
  const ZiranAsmUnit *unit = a->portable->flow->unit;
  ZiranAsmSection *sections = calloc(a->sections.count, sizeof *sections);
  if (!sections) {
    return as_fail(a, "cannot allocate IR data sections");
  }
  size_t used = 0;
  for (unsigned i = 1; i <= a->sections.count; ++i) {
    ziran_elf_section *s = &a->sections.items[i - 1];
    uint64_t base = a->sections.info[i].base;
    if (base && s->size) {
      sections[used++] = (ZiranAsmSection){s->data, (uint32_t)base, (uint32_t)s->size,
                                           !!(s->flags & 1)};
      s->data = NULL; /* The flat section list now owns this allocation. */
    }
  }
  as_dispose_tables(a);
  Portable *p = a->portable;
  int ok = p->flow->edit ? p->flow->edit(unit->context, p->steps, count, p->capacity,
                                         sections, used)
                         : unit->emit(unit->context, p->steps, count, sections, used);
  for (size_t i = 0; i < used; ++i) {
    free((void *)sections[i].bytes);
  }
  free(sections);
  return ok;
}

#include "portable_flow_targets.inc"

static int flow_finish(Assembler *a) {
  Portable *p = a->portable;
  if (p->flow->unit && !lower_memory_layout(a)) {
    return 0;
  }
  uint32_t *labels = calloc(a->nsym + 1, sizeof *labels);
  if (!labels) {
    return as_fail(a, "cannot allocate IR labels");
  }
  FlowTarget *targets = p->indirect ? malloc(a->nsym * sizeof *targets) : NULL;
  if (p->indirect && !targets) {
    free(labels);
    return as_fail(a, "cannot allocate IR indirect targets");
  }
  size_t named = 0;
  uint32_t count = 0;
  for (size_t i = 0; i < p->used; i++) {
    ZiranAsmStep64 step = p->steps[i];
    if (step.op == FLOW_ADDRESS) {
      uint64_t base;
      if (!lower_symbol_address(a, a->symbols[step.operand - 1], &base)) {
        free(targets);
        free(labels);
        return as_fail(a, "unresolved IR data address");
      }
      step = p->steps[++i];
      uint64_t disp = (uint32_t)step.operand;
      if (disp >> 31) {
        disp |= UINT64_MAX << 32;
      }
      uint64_t at = base + disp;
      if (p->flow->unit->version >= 17 && step.op == ZIRAN_ASM_LEA && at > INT32_MAX &&
          at <= UINT32_MAX && ziran_asm_base(step.operand) < 0 &&
          ziran_asm_index(step.operand) < 0) {
        step.op = ZIRAN_ASM_MOV;
        step.reg |= ZIRAN_ASM_IMMEDIATE;
        step.operand = at;
      } else if (p->flow->unit->version >= 27 && at > INT32_MAX && at <= UINT32_MAX &&
                 (step.op == ZIRAN_ASM_LOAD || step.op == ZIRAN_ASM_STORE) &&
                 !(step.condition & ZIRAN_ASM_BIT_STRING) &&
                 ziran_asm_base(step.operand) < 0 && ziran_asm_index(step.operand) < 0) {
        /* A fixed reference to a text literal can occupy the upper half
         * of the guest address space. Use addr32 to zero-extend it. Never
         * truncate a register sum or a signed bit-string index this way. */
        step.operand = (step.operand & (UINT64_MAX >> 8)) | (UINT64_C(32) << 56);
      } else if (at > INT32_MAX && at < UINT64_MAX - INT32_MAX) {
        free(targets);
        free(labels);
        return as_fail(a, "IR data displacement out of range");
      }
      step.operand = (step.operand & (UINT64_MAX << 32)) | (uint32_t)at;
    }
    if (step.op == FLOW_LABEL) {
      labels[step.operand] = count + 1;
      /* Forward references allocate symbol IDs out of order. Definitions
       * follow the append-only text section, with aliases adjacent. */
      if (targets) {
        const ziran_elf_symbol *sym = &a->symbols[step.operand - 1];
        if (sym->section == 1) {
          uint32_t address = (uint32_t)lower_text_address(sym->value);
          if (!named || targets[named - 1].address != address) {
            targets[named++] = (FlowTarget){address, count};
          }
        }
      }
    } else {
      p->steps[count++] = step;
    }
  }
  /* Place the dispatcher before private import stubs. Neither the guard
   * nor the stubs are valid named guest instruction addresses. */
  p->used = count;
  if (targets) {
    /* Labels past the final instruction cannot be entered. */
    while (named && targets[named - 1].step == count) {
      --named;
    }
    int ok = flow_targets(a, targets, named);
    free(targets);
    if (!ok) {
      free(labels);
      return 0;
    }
  }
  uint32_t console[2] = {0};
  for (uint32_t i = 0; i < count; i++) {
    ZiranAsmStep64 *step = p->steps + i;
    if (step->op == ZIRAN_ASM_CALL && i + 1 == count) {
      free(labels);
      return as_fail(a, "missing IR call continuation");
    }
    if (step->op == ZIRAN_ASM_JUMP || step->op == ZIRAN_ASM_CALL) {
      if (!step->operand && p->indirect && i &&
          p->steps[i - 1].op == ZIRAN_ASM_TARGET) {
        step->operand = count + 1;
        continue;
      }
      uint32_t target = labels[step->operand];
      /* An absent weak function has address zero. Only trap if control
       * reaches it, sharing the guard before the indirect dispatcher. */
      if (!target && step->operand && p->flow->unit) {
        const ziran_elf_symbol *symbol = &a->symbols[step->operand - 1];
        unsigned version = p->flow->unit->version;
        int weak = a->nasm && symbol->bind == 2;
        int output = !strcmp(symbol->name, "putchar");
        if (!symbol->section && (weak ? version >= 11
                                     : version >= 42 &&
                                           (output || !strcmp(symbol->name, "getchar")))) {
          if (p->used == count &&
              !flow_step(a, (ZiranAsmStep64){.op = ZIRAN_ASM_ABORT})) {
            free(labels);
            return 0;
          }
          if (!weak && !console[output]) {
            console[output] = p->used;
            unsigned op = output ? ZIRAN_ASM_PUTCHAR : ZIRAN_ASM_GETCHAR;
            if (!flow_step(a, (ZiranAsmStep64){.op = op, .width = 64}) ||
                !flow_step(a, (ZiranAsmStep64){.op = ZIRAN_ASM_RETURN})) {
              free(labels);
              return 0;
            }
          }
          /* flow_step may have moved the array. */
          p->steps[i].operand = weak ? count : console[output];
          continue;
        }
      }
      if (!target || target > count) {
        free(labels);
        return as_fail(a, "undefined IR branch target");
      }
      step->operand = target - 1;
    }
  }
  count = p->used;
  free(labels);
  if (!count) {
    return 0;
  }
  if (p->flow->unit) {
    return flow_unit(a, count);
  }
  if (p->flow->wide) {
    return p->flow->wide->emit(p->flow->wide->context, p->steps, count);
  }
  /* Compact in place for the original callback ABI after label resolution.
   * Read each complete source record before writing the shorter one. */
  const ZiranAsmFlow *legacy = p->flow->flow;
  for (uint32_t i = 0; i < count; i++) {
    ZiranAsmStep64 step = p->steps[i];
    ZiranAsmStep old = {
        .op = step.op,
        .line = step.line,
        .operand = (uint32_t)step.operand,
        .immediate = !!(step.reg & ZIRAN_ASM_IMMEDIATE),
        .reg = step.reg & 31,
        .condition = step.width && legacy->version >= 2 ? step.width : step.condition};
    memcpy((unsigned char *)p->steps + i * sizeof old, &old, sizeof old);
  }
  return legacy->emit(legacy->context, (const ZiranAsmStep *)(void *)p->steps, count);
}
