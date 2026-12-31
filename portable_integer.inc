/* The encoder validates widths before lowering. Both spellings reach us. */
static int lower_accumulator_extension(Assembler *a, const char *op) {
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
    return lower_read(a, "x", src, src.width) &&
           lower_emit(a, "y=0ULL-(x>>%d);", src.width - 1) &&
           (dst.reg || lower_emit(a, "y=x|(y<<%d);", src.width)) &&
           lower_write(a, dst, "y");
  }
  return -1;
}

/* Compute the unsigned high half first. Each negative factor contributes
 * -2^w times the other factor to the signed double-width product. */
static int lower_implicit_product(Assembler *a, int w, int sign) {
  if (w == 64) {
    /* Add the two cross products in stages so neither sum can wrap. */
    if (!lower_emit(a,
                    "t=x*y;u=(x>>32)*(unsigned)y+(((x&4294967295ULL)*(unsigned)y)>>32);"
                    "v=(x>>32)*(y>>32)+(u>>32);u=(unsigned)u+(y>>32)*(unsigned)x;"
                    "v+=u>>32;")) {
      return 0;
    }
  } else if (!lower_emit(a, "t=x*y;v=t>>%d;t=(%s)t;", w, lower_type(w))) {
    return 0;
  }
  if (sign) {
    return lower_emit(a,
                      "if(x>>%d)v-=y;if(y>>%d)v-=x;v=(%s)v;"
                      "cf=of=v!=(%s)(0ULL-(t>>%d));\n",
                      w - 1, w - 1, lower_type(w), lower_type(w), w - 1);
  }
  return lower_emit(a, "cf=of=v!=0;\n");
}

/* x is the divisor, y:t the dividend. Divide unsigned magnitudes so even
 * the most negative double-width dividend is well-defined in C99. */
static int lower_signed_division(Assembler *a, int w) {
  a->portable->division = 1;
  if (!lower_emit(a,
                  "{unsigned neg=y>>%d,qneg=neg^(x>>%d);"
                  "if(x>>%d)x=(%s)(0ULL-x);"
                  "if(neg){y=(%s)(~y+(t==0));t=(%s)(0ULL-t);}"
                  "if(y>=x)abort();",
                  w - 1, w - 1, w - 1, lower_type(w), lower_type(w), lower_type(w))) {
    return 0;
  }
  if (w == 64) {
    /* The remainder is below x <= 2^63, so shifting it cannot lose a bit. */
    if (!lower_emit(a, "if(!y){y=t%%x;t/=x;}else{for(u=64;u;--u){"
                       "y=(y<<1)|(t>>63);t<<=1;if(y>=x){y-=x;t|=1;}}}")) {
      return 0;
    }
  } else if (!lower_emit(a, "u=(y<<%d)|t;t=u/x;y=u%%x;", w)) {
    return 0;
  }
  return lower_emit(a,
                    "if(t>((1ULL<<%d)-!qneg))abort();"
                    "if(qneg)t=0ULL-t;v=neg?0ULL-y:y;}\n",
                    w - 1);
}

/* SHLD/SHRD snapshot both halves and CL before writing the destination.
 * Mask the count before shifting, and never shift a C value by 64. */
static int lower_double_shift(Assembler *a, Operand *v, int left) {
  Operand d = v[0];
  int w = d.width = v[1].width;
  if (!lower_read(a, "x", d, w) || !lower_read(a, "y", v[1], w) ||
      !lower_read(a, "u", v[2], 8) ||
      !lower_emit(a, "u&=%d;t=x;if(u){", w == 64 ? 63 : 31)) {
    return 0;
  }
  /* For architecturally undefined word counts above 16, continue through
   * the other half of the pair. Keep the original count for OF. */
  if (!lower_emit(a, "v=u;") ||
      (w == 16 && !lower_emit(a, "if(u>16){u-=16;x=y;y=t;}"))) {
    return 0;
  }
  if (left) {
    if (!lower_emit(a, "cf=(x>>(%d-u))&1;t=(%s)((x<<u)|(y>>(%d-u)));", w, lower_type(w),
                    w)) {
      return 0;
    }
  } else if (!lower_emit(a, "cf=(x>>(u-1))&1;t=(%s)((x>>u)|(y<<(%d-u)));",
                         lower_type(w), w)) {
    return 0;
  }
  return lower_emit(a, "if(v==1)of=(x^t)>>%d;", w - 1) && lower_status(a, w, 0) &&
         lower_emit(a, "}") && lower_write(a, d, "t");
}

/* One provider call snapshots all output words before changing any register.
 * Keep the leaf and subleaf in the low halves, and zero-extend every result. */
static int lower_cpu_query(Assembler *a, int cpuid) {
  a->portable->cpu = 1;
  if (!lower_emit(a,
                  "{zx_value cpu=zxv_call3(zxv_native(\"host.machine\"),"
                  "zxv_number(%d),zxv_number((unsigned)%s),zxv_number((unsigned)r1));"
                  "if(zxv_as_number(zxv_get(cpu,zxv_number(0))))"
                  "zxv_throw(zxv_get(cpu,zxv_number(1)));\n",
                  cpuid ? 5 : 6, cpuid ? "r0" : "r1")) {
    return 0;
  }
  static const int order[] = {0, 3, 1, 2};
  for (int i = 0; i < (cpuid ? 4 : 2); ++i) {
    if (!lower_emit(a, "r%d=(unsigned)zxv_as_number(zxv_get(cpu,zxv_number(%d)));",
                    cpuid ? order[i] : 2 * i, i + 1)) {
      return 0;
    }
  }
  return lower_emit(a, "}\n");
}

#include "portable_syscall.inc"

static int lower_integer_extra(Assembler *a, const char *op, Operand *v, int n) {
  if (n == 3 && (!strcmp(op, "shld") || !strcmp(op, "shrd"))) {
    return lower_double_shift(a, v, op[2] == 'l');
  }
  if (!n && (!strcmp(op, "cpuid") || !strcmp(op, "xgetbv"))) {
    return lower_cpu_query(a, *op == 'c');
  }
  if (!n && !strcmp(op, "syscall")) {
    return lower_syscall(a);
  }
  if (!n && (!strcmp(op, "hlt") || !strcmp(op, "ud2"))) {
    /* A user-mode HLT or UD2 terminates this path with a guest trap. */
    a->portable->terminal = 1;
    a->portable->stack = 1;
    return lower_emit(a, "abort();\n");
  }
  if (!n && !strcmp(op, "pause")) {
    return lower_emit(a, "__builtin_ia32_pause();\n");
  }
  if (!n) {
    return lower_accumulator_extension(a, op);
  }
  int divide = !strcmp(op, "idiv"), sign = !strcmp(op, "imul");
  if (n != 1 || (!divide && !sign && strcmp(op, "mul"))) {
    return -1;
  }
  int w = v[0].width;
  Operand lo = {.kind = REG, .width = w, .reg = 0};
  Operand hi = {.kind = REG, .width = w, .reg = w == 8 ? 16 : 2};
  /* Snapshot the explicit operand before either implicit register changes. */
  if (!lower_read(a, "x", v[0], w)) {
    return 0;
  }
  if (divide) {
    if (!lower_read(a, "y", hi, w) || !lower_read(a, "t", lo, w) ||
        !lower_signed_division(a, w)) {
      return 0;
    }
  } else if (!lower_read(a, "y", lo, w) || !lower_implicit_product(a, w, sign)) {
    return 0;
  }
  return lower_write(a, lo, "t") && lower_write(a, hi, "v");
}
