/* One execution context owns the entire byte array. Accesses already run in
 * program order, with no external observers or outstanding device accesses.
 * This local monitor does not implement inter-thread synchronization. */
#include "arm_exclusive.inc"

static int a64_exclusive(const char *op) {
  return a64_is(op, "ldxr ldxrb ldxrh ldaxr ldaxrb ldaxrh stxr stxrb stxrh stlxr "
                    "stlxrb stlxrh clrex");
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
    /* Exclude reserved encodings and the speculation barriers SSBB/PSSBB. */
    return isb ? imm == 15 : imm <= 15 && (imm & 3) != 0;
  }
  for (char *p = v[0]; *p; p++) {
    *p = (char)tolower((unsigned char)*p);
  }
  return a64_is(v[0], isb ? "sy"
                          : "sy ld st ish ishld ishst nsh nshld nshst osh oshld oshst");
}

/* Only [Xn|SP] and the assembler's explicit zero offset are encodable. */
static int a64_atomic_base(a64_unit *u, char **v, int n) {
  if ((n != 1 && n != 2) || *v[0] != '[') {
    return -1;
  }
  char *end = strchr(v[n - 1], ']');
  if (!end || end[1]) {
    return -1;
  }
  *end = 0;
  uint64_t offset;
  if (n == 2 && (!a64_immediate(u, v[1], &offset) || offset)) {
    return -1;
  }
  int base = a64_reg(v[0] + 1);
  return base == 32 || a64_word_reg(v[0] + 1) ? -1 : base;
}

static int a64_atomic(a64_unit *u, const char *op, char **v, int n) {
  if (a64_is(op, "dmb dsb isb clrex")) {
    return a64_barrier(u, op, v, n);
  }
  int exclusive = a64_exclusive(op);
  if (!exclusive && !a64_is(op, "ldar ldarb ldarh stlr stlrb stlrh")) {
    return -1;
  }
  int load = *op == 'l', status = exclusive && !load;
  if (n < 2 + status) {
    return 0;
  }
  char suffix = op[strlen(op) - 1];
  int size = suffix == 'b' ? 1 : suffix == 'h' ? 2 : a64_word_reg(v[status]) ? 4 : 8;
  int data = a64_reg(v[status]),
      base = a64_atomic_base(u, v + 1 + status, n - 1 - status);
  if (base < 0 || !a64_gpr(v[status], size == 8 ? 64 : 32)) {
    return 0;
  }
  int result = a64_reg(v[0]);
  if (status && (!a64_gpr(v[0], 32) || result == data || result == base)) {
    return 0;
  }
  a64_emit(u, "a=r%d;if(a<4096||a>%d||(a&%d))abort();", base, 65536 - size, size - 1);
  if (load) {
    a64_emit(u, "t=0;for(i=0;i<%d;i++)t|=(unsigned long long)m[a+i]<<(8*i);", size);
    if (exclusive) {
      a64_emit(u, ARM_MONITOR_SET("a", "%d"), size);
    }
    if (data != 32) {
      a64_emit(u, "r%d=t;", data);
    }
  } else {
    if (status) {
      /* Every attempt consumes the reservation, including a failed one. */
      a64_emit(u, "t=!" ARM_MONITOR_MATCH("a", "%d") ";" ARM_MONITOR_CLEAR "if(!t){",
               size);
    } else {
      a64_store_range(u, size);
    }
    a64_emit(u, "for(i=0;i<%d;i++)m[a+i]=(unsigned char)(r%d>>(8*i));", size, data);
    if (status) {
      a64_emit(u, "}");
      if (result != 32) {
        a64_emit(u, "r%d=t;", result);
      }
    }
  }
  return 1;
}
