/* One execution context owns the entire byte array. Accesses already run in
 * program order, with no external observers or outstanding device accesses.
 * This local monitor does not implement inter-thread synchronization. */
#include "arm_exclusive.inc"

static int a64_exclusive(const char *op) {
  return a64_is(op, "ldxr ldxrb ldxrh ldaxr ldaxrb ldaxrh stxr stxrb stxrh stlxr "
                    "stlxrb stlxrh ldxp ldaxp stxp stlxp clrex");
}

/* a is the checked start of the complete transfer, including pairs/lists. */
static void a64_store_range(a64_unit *u, int bytes) {
  if (u->exclusive) {
    a64_emit(u, ARM_MONITOR_INVALIDATE("a", "%d"), bytes);
  }
}

static int a64_barrier(a64_unit *u, const char *op, char **v, int n) {
  uint64_t imm = 15;
  if (!strcmp(op, "clrex")) {
    if (n > 1 || (n && (!a64_immediate(u, v[0], &imm) || imm > 15))) {
      return 0;
    }
    a64_emit(u, ARM_MONITOR_CLEAR);
    return 1;
  }
  int isb = !strcmp(op, "isb");
  if (!n) {
    return isb;
  }
  if (n != 1) {
    return 0;
  }
  if (a64_immediate(u, v[0], &imm)) {
    /* DSB #0 and #4 encode SSBB and PSSBB respectively. */
    if (!strcmp(op, "dsb") && (imm == 0 || imm == 4)) {
      return 1;
    }
    return isb ? imm == 15 : imm <= 15 && (imm & 3) != 0;
  }
  for (char *p = v[0]; *p; p++) {
    *p = (char)tolower((unsigned char)*p);
  }
  return a64_is(v[0], isb ? "sy"
                          : "sy ld st ish ishld ishst nsh nshld nshst osh oshld oshst");
}

/* Pass NULL for forms that allow only a zero offset. */
static int a64_base_imm9(a64_unit *u, char **v, int n, uint64_t *imm9) {
  if ((n != 1 && n != 2) || *v[0] != '[') {
    return -1;
  }
  char *end = strchr(v[n - 1], ']');
  if (!end || end[1]) {
    return -1;
  }
  *end = 0;
  uint64_t offset = 0;
  if (n == 2 &&
      (!a64_immediate(u, v[1], &offset) || (imm9 ? offset + 256 > 511 : offset != 0))) {
    return -1;
  }
  if (imm9) {
    *imm9 = offset;
  }
  int base = a64_reg(v[0] + 1);
  return base == 32 || a64_word_reg(v[0] + 1) ? -1 : base;
}

static void a64_atomic_address(a64_unit *u, int base, int bytes, uint64_t offset) {
  a64_emit(u, "a=r%d+%lluULL;if(a<4096||a>%d||(a&%d))abort();", base,
           (unsigned long long)offset, 65536 - bytes, bytes - 1);
}

/* Save both words before writing any destination, including a base alias. */
static void a64_atomic_read(a64_unit *u, int size, int pair) {
  for (int j = 0; j <= pair; j++) {
    const char *out = j ? "lo" : "t";
    a64_emit(u, "%s=0;for(i=0;i<%d;i++)%s|=(unsigned long long)m[a+%d+i]<<(8*i);", out,
             size, out, j * size);
  }
}

static void a64_atomic_write(a64_unit *u, int size, int first, int second) {
  a64_emit(u, "for(i=0;i<%d;i++)m[a+i]=(unsigned char)(r%d>>(8*i));", size, first);
  if (second >= 0) {
    a64_emit(u, "for(i=0;i<%d;i++)m[a+%d+i]=(unsigned char)(r%d>>(8*i));", size, size,
             second);
  }
}

static void a64_atomic_result(a64_unit *u, int first, int second) {
  if (first != 32) {
    a64_emit(u, "r%d=t;", first);
  }
  if (second >= 0 && second != 32) {
    a64_emit(u, "r%d=lo;", second);
  }
}

#include "arm64_lse.inc"

static int a64_atomic(a64_unit *u, const char *op, char **v, int n) {
  /* The private guest has no speculative execution or branch history.
   * These barriers preserve the local monitor and all architectural state. */
  if (a64_is(op, "sb ssbb pssbb csdb clrbhb")) {
    return !n;
  }
  if (a64_is(op, "dmb dsb isb clrex")) {
    return a64_barrier(u, op, v, n);
  }
  int exclusive = a64_exclusive(op);
  int unscaled = a64_is(
      op, "ldapur ldapurb ldapurh ldapursb ldapursh ldapursw stlur stlurb stlurh");
  if (!exclusive && !unscaled &&
      !a64_is(op, "ldar ldarb ldarh stlr stlrb stlrh ldapr ldaprb ldaprh")) {
    return a64_lse(u, op, v, n);
  }
  int load = *op == 'l', status = exclusive && !load;
  char suffix = op[strlen(op) - 1];
  int pair = suffix == 'p', address = 1 + status + pair;
  if (n <= address) {
    return 0;
  }
  int sign = unscaled && strstr(op, "rs");
  int word = a64_word_reg(v[status]);
  int size = suffix == 'b' ? 1 : suffix == 'h' ? 2 : word || suffix == 'w' ? 4 : 8;
  int bytes = size * (1 + pair), width = size == 8 ? 64 : 32;
  int data = a64_reg(v[status]), second = pair ? a64_reg(v[status + 1]) : -1;
  if (sign) {
    width = size == 4 || !word ? 64 : 32;
  }
  uint64_t offset = 0;
  int base = a64_base_imm9(u, v + address, n - address, unscaled ? &offset : NULL);
  if (base < 0 || !a64_gpr(v[status], width) ||
      (pair && (!a64_gpr(v[status + 1], width) || (load && data == second)))) {
    return 0;
  }
  int result = a64_reg(v[0]);
  if (status &&
      (!a64_gpr(v[0], 32) || result == data || result == second || result == base)) {
    return 0;
  }
  a64_atomic_address(u, base, bytes, offset);
  if (load) {
    a64_atomic_read(u, size, pair);
    if (sign) {
      unsigned bit = size * 8 - 1;
      a64_emit(u, "t=%s((t^(1ULL<<%u))-(1ULL<<%u));", word ? "(unsigned)" : "", bit,
               bit);
    }
    if (exclusive) {
      a64_emit(u, ARM_MONITOR_SET("a", "%d") "a64_pair=%d;", bytes, pair);
    }
    a64_atomic_result(u, data, second);
  } else {
    if (status) {
      /* A pair of W registers and one X register span the same eight bytes
       * but must not satisfy each other's reservations. Every attempt clears. */
      a64_emit(u,
               "t=!" ARM_MONITOR_MATCH("a", "%d") "||a64_pair!=%d;" ARM_MONITOR_CLEAR
                                                  "if(!t){",
               bytes, pair);
    } else {
      a64_store_range(u, bytes);
    }
    a64_atomic_write(u, size, data, second);
    if (status) {
      a64_emit(u, "}");
      a64_atomic_result(u, result, -1);
    }
  }
  return 1;
}
