/* FEAT_LSE operates on the same private guest memory as the local monitor.
 * Acquire/release order is inherent in this single execution context. */
static int a64_casp_regs(char **v, int width) {
  int first = a64_reg(v[0]);
  return a64_gpr(v[0], width) && a64_gpr(v[1], width) && first < 31 && !(first & 1) &&
         a64_reg(v[1]) == (first == 30 ? 32 : first + 1);
}

static int a64_lse(a64_unit *u, const char *op, char **v, int n) {
  static const char *const names[] = {"add",  "clr",  "eor",  "set",
                                      "smax", "smin", "umax", "umin"};
  int pair = !strncmp(op, "casp", 4), cas = !strncmp(op, "cas", 3),
      swap = !strncmp(op, "swp", 3);
  int store = !strncmp(op, "st", 2), kind = -1;
  const char *suffix;
  if (cas || swap) {
    suffix = op + 3 + pair;
  } else {
    if (!store && strncmp(op, "ld", 2)) {
      return -1;
    }
    for (int k = 0; k < 8; k++) {
      if (!strncmp(op + 2, names[k], strlen(names[k]))) {
        kind = k;
        break;
      }
    }
    if (kind < 0) {
      return -1;
    }
    suffix = op + 2 + strlen(names[kind]);
  }
  if (!store && *suffix == 'a') {
    suffix++;
  }
  if (*suffix == 'l') {
    suffix++;
  }
  if (*suffix && (pair || !a64_is(suffix, "b h"))) {
    return 0;
  }
  int address = pair ? 4 : store ? 1 : 2;
  if (n != address + 1) {
    return 0;
  }
  int size = *suffix == 'b' ? 1 : *suffix == 'h' ? 2 : a64_word_reg(v[0]) ? 4 : 8;
  int width = size == 8 ? 64 : 32, bytes = size * (1 + pair);
  int base = a64_atomic_base(u, v + address, 1, NULL);
  if (base < 0 || !a64_gpr(v[0], width) || (!store && !a64_gpr(v[1], width)) ||
      (pair && (!a64_casp_regs(v, width) || !a64_casp_regs(v + 2, width)))) {
    return 0;
  }
  int src = a64_reg(v[0]), dst = store ? 32 : a64_reg(v[1]);
  unsigned long long mask = ~0ULL >> (64 - size * 8);
  a64_atomic_address(u, base, bytes, 0);
  a64_atomic_read(u, size, pair);
  a64_emit(u, "b=r%d&%lluULL;", src, mask);
  if (cas) {
    /* Compare the full pair before committing either word. The expected
     * registers always receive the original bytes, even on failure. */
    if (pair) {
      a64_emit(u, "if(t==b&&lo==(r%d&%lluULL)){", dst, mask);
    } else {
      a64_emit(u, "if(t==b){");
    }
    a64_store_range(u, bytes);
    a64_atomic_write(u, size, pair ? a64_reg(v[2]) : dst, pair ? a64_reg(v[3]) : -1);
    a64_emit(u, "}");
    a64_atomic_result(u, src, pair ? dst : -1);
  } else {
    if (kind >= 4) {
      /* Flip the element sign bit for an unsigned comparison in signed order. */
      unsigned long long bias = kind < 6 ? 1ULL << (size * 8 - 1) : 0;
      a64_emit(u, "if((t^%lluULL)%s(b^%lluULL))b=t;", bias, kind & 1 ? "<" : ">", bias);
    } else if (!swap) {
      static const char *const expr[] = {"t+b", "t&~b", "t^b", "t|b"};
      a64_emit(u, "b=%s;", expr[kind]);
    }
    a64_store_range(u, size);
    a64_emit(u, "for(i=0;i<%d;i++)m[a+i]=(unsigned char)(b>>(8*i));", size);
    a64_atomic_result(u, dst, -1);
  }
  return 1;
}
