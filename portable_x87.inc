#ifndef ZIRAN_ASM_PORTABLE_X87_INC
#define ZIRAN_ASM_PORTABLE_X87_INC

/* Voyager uses the default rounding mode and a contiguous x87 stack. The ZX
 * arithmetic type is binary64. Narrow only at an explicit single store.
 * Check depth at execution time because branches and calls share this stack. */
static const char x87_locals[] = "double fp[8],ft;unsigned fn=0;\n";

/* NASM spells ST(i) as sti. Only recognize it in x87 operand position. */
static int x87_nasm_register(const char *s, Operand *v) {
  if (strncmp(s, "st", 2) || s[2] < '0' || s[2] > '7' || s[3]) {
    return 0;
  }
  v->kind = ST;
  v->width = 80;
  v->reg = s[2] - '0';
  return 1;
}

static int lower_x87_memory(Assembler *a, const char *op, Operand m) {
  int load = !strcmp(op, "fld") || !strcmp(op, "flds") || !strcmp(op, "fldl");
  int pop = !strcmp(op, "fstp") || !strcmp(op, "fstps") || !strcmp(op, "fstpl");
  if (!load && !pop) {
    return as_fail(a, "unsupported ZX x87 memory operation");
  }
  if (!m.width && !a->intel) {
    m.width = op[strlen(op) - 1] == 'l' ? 64 : 32;
  }
  if (m.width != 32 && m.width != 64) {
    return as_fail(a, "ZX x87 requires single or double memory");
  }
  if (load) {
    return lower_emit(a, "if(fn==8)abort();") &&
           lower_memory_read(a, "x", m, m.width) &&
           lower_emit(a, "fp[fn]=real_value(x,%d);++fn;\n", m.width);
  }
  return lower_emit(a, "if(!fn)abort();x=real_bits(fp[fn-1],%d);", m.width) &&
         lower_memory_write(a, m, "x") && lower_emit(a, "--fn;\n");
}

/* Operands have already passed x86_x87 encoding validation. */
static int lower_x87(Assembler *a, const char *op, Operand *v, int n) {
  Operand d = v[0], s = v[1];
  if (d.kind == MEM || s.kind == MEM) {
    return lower_x87_memory(a, op, d.kind == MEM ? d : s);
  }
  if (!n && !strcmp(op, "fld1")) {
    return lower_emit(a, "if(fn==8)abort();fp[fn]=1.0;++fn;\n");
  }
  if (n && d.kind == ST && (n == 1 || s.kind == ST)) {
    int i = n == 2 && !d.reg ? s.reg : d.reg;
    if (!lower_emit(a, "if(fn<=%d)abort();", i)) {
      return 0;
    }
    if (!strcmp(op, "fld")) {
      return lower_emit(a, "if(fn==8)abort();fp[fn]=fp[fn-%d];++fn;\n", i + 1);
    }
    if (!strcmp(op, "fstp")) {
      return lower_emit(a, "fp[fn-%d]=fp[fn-1];--fn;\n", i + 1);
    }
    if (!strcmp(op, "fxch")) {
      return lower_emit(a, "ft=fp[fn-1];fp[fn-1]=fp[fn-%d];fp[fn-%d]=ft;\n", i + 1,
                        i + 1);
    }
    if (!strcmp(op, "faddp")) {
      return lower_emit(a, "fp[fn-%d]+=fp[fn-1];--fn;\n", i + 1);
    }
    if (!strcmp(op, "fsub") || !strcmp(op, "fsubr")) {
      int dst = n == 2 ? d.reg : 0, src = n == 2 ? s.reg : d.reg;
      /* GNU reverses the subtraction spelling for an ST(i) destination. */
      int reverse = (!strcmp(op, "fsubr")) != (!a->intel && dst != 0);
      return lower_emit(a, "fp[fn-%d]=fp[fn-%d]-fp[fn-%d];\n", dst + 1,
                        (reverse ? src : dst) + 1, (reverse ? dst : src) + 1);
    }
  }
  if (n) {
    return as_fail(a, "unsupported ZX x87 register operation");
  }
  if (!strcmp(op, "fyl2x")) {
    /* Split off the exact binary exponent before multiplying. This avoids
     * amplifying log2 rounding error when CSS subtracts the integral part. */
    return lower_emit(a, "if(fn<2)abort();ft=fp[fn-1];"
                         "if(ft>0&&isfinite(ft)&&isfinite(fp[fn-2])&&fp[fn-2]!=0){"
                         "int e;ft=frexp(ft,&e);if(ft<0.7071067811865476){ft*=2;--e;}"
                         "fp[fn-2]=fma(fp[fn-2],e,fp[fn-2]*log2(ft));}"
                         "else fp[fn-2]*=log2(ft);--fn;\n");
  }
  if (!strcmp(op, "fpatan")) {
    return lower_emit(a, "if(fn<2)abort();fp[fn-2]=atan2(fp[fn-2],fp[fn-1]);--fn;\n");
  }
  if (!strcmp(op, "frndint")) {
    return lower_emit(a, "if(!fn)abort();fp[fn-1]=rint(fp[fn-1]);\n");
  }
  if (!strcmp(op, "f2xm1")) {
    /* expm1 retains small fractions that exp2(x)-1 would round to zero. */
    return lower_emit(a, "if(!fn||fabs(fp[fn-1])>1.0)abort();"
                         "fp[fn-1]=expm1(fp[fn-1]*0.69314718055994530942);\n");
  }
  if (!strcmp(op, "fscale")) {
    /* Bound the integer conversion beyond the binary64 exponent span. */
    return lower_emit(
        a, "if(fn<2)abort();ft=fp[fn-2];"
           "if(isnan(ft))fp[fn-1]=ft;"
           "else if(isinf(ft))fp[fn-1]*=ft<0?0.0:INFINITY;"
           "else fp[fn-1]=scalbn(fp[fn-1],ft>2098?2099:ft< -2098?-2099:(int)ft);\n");
  }
  if (!strcmp(op, "fsincos") || !strcmp(op, "fsin") || !strcmp(op, "fcos")) {
    /* Finite arguments outside the reduction range leave ST unchanged and
     * FSINCOS does not push. The status word is outside this subset. */
    return lower_emit(
        a, "if(!fn)abort();ft=fp[fn-1];if(!isfinite(ft)||fabs(ft)<0x1p63){%s}\n",
        !strcmp(op, "fsincos")
            ? "if(fn==8)abort();fp[fn-1]=sin(ft);fp[fn]=cos(ft);++fn;"
        : !strcmp(op, "fsin") ? "fp[fn-1]=sin(ft);"
                              : "fp[fn-1]=cos(ft);");
  }
  return as_fail(a, "unsupported ZX x87 instruction");
}
#endif
