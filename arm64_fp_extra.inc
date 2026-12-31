/* Optional AArch64 FP forms. Call before a64_vector, with the same dispatch
 * convention: -1 for unrelated operations, 0 for a malformed operand. */
static int a64_fp_literal(a64_unit *u, a64_vec d, char *symbol) {
  unsigned address;
  if (d.count != 1 || d.lane >= 0 || d.bits < 32 ||
      !a64_reloc(u, symbol, 0, &address)) {
    return 0;
  }
  const a64_label *l = a64_lookup(u, symbol);
  unsigned bytes = d.bits / 8;
  if (!l || l->data != 1 || (address & 3) || address < 4096 ||
      address > 32768 - bytes) {
    return 0;
  }
  a64_emit(u,
           "z[%d]=0;z[%d]=0;for(i=0;i<%u;i++)"
           "z[%d+i/8]|=(Word)m[%u+i]<<((i&7)*8);",
           d.base, d.base + 1, bytes, d.base, address);
  return 1;
}

/* Operate on raw lanes. Signalling NaNs precede quiet NaNs and are quieted
 * without losing their payload. Number variants ignore a lone quiet NaN.
 * The integer ordering also distinguishes negative and positive zero. */
static void a64_fp_binary(a64_unit *u, const char *op, int bits) {
  a64_emit(u, "a=a64_input(a,%d);b=a64_input(b,%d);", bits, bits);
  int minimum = !strncmp(op, "fmin", 4), maximum = !strncmp(op, "fmax", 4);
  a64_emit(u,
           "{Word sign=1ULL<<%d,inf=a64_inf(%d),quiet=1ULL<<%d;"
           "Word ax=a&~sign,bx=b&~sign;"
           "if(ax>inf&&!(a&quiet)){a64_fpsr|=1;R[i]=a|quiet;}"
           "else if(bx>inf&&!(b&quiet)){a64_fpsr|=1;R[i]=b|quiet;}",
           bits - 1, bits,
           bits == 16   ? 9
           : bits == 32 ? 22
                        : 51);
  if (strstr(op, "nm")) {
    a64_emit(u, "else if(ax>inf)R[i]=bx>inf?a:b;else if(bx>inf)R[i]=a;");
  } else {
    a64_emit(u, "else if(ax>inf)R[i]=a;else if(bx>inf)R[i]=b;");
  }
  if (minimum || maximum) {
    a64_emit(u,
             "else {unsigned less=((a^b)&sign)?((a&sign)!=0):"
             "((a&sign)?ax>bx:ax<bx);R[i]=less?%s;}",
             minimum ? "a:b" : "b:a");
  } else {
    a64_emit(
        u,
        "else "
        "R[i]=a64_result(a,b,0,a64_bits(a64_value(a,%d)+a64_value(b,%d),%d),%d,1);",
        bits, bits, bits, bits);
  }
  a64_emit(u, "if((a64_fpcr&0x2000000U)&&a64_nan(R[i],%d))R[i]=inf|quiet;}", bits);
}

static int a64_fp_extra(a64_unit *u, const char *op, char **v, int n) {
  if (n == 2 && a64_is(op, "mrs MRS") && a64_is(v[1], "fpcr FPCR")) {
    if (!a64_gpr(v[0], 64)) {
      return 0;
    }
    a64_emit(u, "r%d=a64_fpcr;", a64_reg(v[0]));
    return 1;
  }
  if (n == 2 && a64_is(op, "msr MSR") && a64_is(v[0], "fpcr FPCR")) {
    if (!a64_gpr(v[1], 64)) {
      return 0;
    }
    /* The mode can be selected at run time. Support RMode, FZ, FZ16 and DN. */
    int r = a64_reg(v[1]);
    a64_emit(u, "if(r%d&0xfc37ffffU)abort();a64_fpcr=(unsigned)r%d;", r, r);
    return 1;
  }
  if (n < 2) {
    return -1;
  }
  a64_vec d = a64_shape(v[0]);
  if (d.base < 0) {
    return -1;
  }
  if (n == 2 && !strcmp(op, "ldr") && *v[1] != '[') {
    return a64_fp_literal(u, d, v[1]);
  }
  int pair = a64_is(op, "faddp fminp fmaxp fminnmp fmaxnmp");
  int reduce = a64_is(op, "fminv fmaxv fminnmv fmaxnmv");
  if (!pair && !reduce && !a64_is(op, "fmin fmax fminnm fmaxnm")) {
    return -1;
  }
  if (d.lane >= 0 || d.bits < 16 || d.bits > 64) {
    return 0;
  }
  a64_vec x = a64_shape(v[1]);
  if (reduce) {
    if (n != 2 || d.count != 1 || x.bits != d.bits || x.count < 4 || x.lane >= 0) {
      return 0;
    }
    /* Reduce adjacent pairs in a balanced tree. NaN selection depends on
     * the order, particularly when a signalling NaN becomes quiet. */
    a64_read_vec(u, x, "A");
    a64_emit(u,
             "{unsigned l;for(l=%d;l>1;l>>=1){for(i=0;i<l/2;i++){a=A[2*i];b=A[2*i+1];",
             x.count);
    a64_fp_binary(u, op, d.bits);
    a64_emit(u, "A[i]=R[i];}}}");
    return a64_write_vec(u, d);
  }
  if (pair && d.count == 1) {
    /* Vn.2H is legal only as a scalar pairwise source. */
    if (d.bits == 16 && v[1][0] == 'v' && isdigit((unsigned char)v[1][1])) {
      char *end;
      long r = strtol(v[1] + 1, &end, 10);
      if (r <= 31 && !strcmp(end, ".2h")) {
        x = (a64_vec){2 * r, 16, 2, -1};
      }
    }
    if (n != 2 || x.bits != d.bits || x.count != 2) {
      return 0;
    }
    a64_read_vec(u, x, "A");
    a64_emit(u, "i=0;a=A[0];b=A[1];");
  } else {
    if (n != 3 || !a64_same(d, x)) {
      return 0;
    }
    a64_vec y = a64_shape(v[2]);
    if (!a64_same(d, y)) {
      return 0;
    }
    a64_read_vec(u, x, "A");
    a64_read_vec(u, y, "B");
    a64_emit(u, "for(i=0;i<%d;i++){", d.count);
    if (pair) {
      a64_emit(u,
               "if(i<%d){a=A[2*i];b=A[2*i+1];}"
               "else{a=B[2*i-%d];b=B[2*i+1-%d];}",
               d.count / 2, d.count, d.count);
    } else {
      a64_emit(u, "a=A[i];b=B[i];");
    }
  }
  a64_fp_binary(u, op, d.bits);
  if (!pair || d.count != 1) {
    a64_emit(u, "}");
  }
  return a64_write_vec(u, d);
}
