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

/* Vn.2H is valid for widening FML and scalar pairwise operations only. */
static a64_vec a64_half_source(const char *s) {
  if (s[0] == 'v' && isdigit((unsigned char)s[1])) {
    char *end;
    long r = strtol(s + 1, &end, 10);
    if (r <= 31 && !strcmp(end, ".2h")) {
      return (a64_vec){2 * r, 16, 2, -1};
    }
  }
  return a64_shape(s);
}

static int a64_fml_long(a64_unit *u, const char *op, char **v, a64_vec d) {
  a64_vec x = a64_half_source(v[1]), y = a64_half_source(v[2]);
  int bf = op[0] == 'b';
  if (d.bits != 32 || d.count < 2 || (bf && d.count != 4) || x.bits != 16 ||
      x.count != (bf ? 8 : d.count) ||
      (y.lane >= 0 ? y.bits != 16 || y.base >= 32 : !a64_same(x, y))) {
    return 0;
  }
  int offset = bf ? op[6] == 't' : op[5] == '2' ? d.count : 0;
  a64_read_vec(u, x, "A");
  a64_read_vec(u, y, "B");
  a64_read_vec(u, d, "D");
  /* BFMLAL selects alternating halfwords. The BF16 encoding is the high
   * half of binary32, so FPCR.FZ applies to these operands, not FZ16. */
  if (bf) {
    a64_emit(u, "for(i=0;i<4;i++){a=a64_input(A[2*i+%d]<<16,32);", offset);
    if (y.lane >= 0) {
      a64_emit(u, "b=a64_input(B[%d]<<16,32);", y.lane);
    } else {
      a64_emit(u, "b=a64_input(B[2*i+%d]<<16,32);", offset);
    }
  } else {
    a64_emit(u, "for(i=0;i<%d;i++){a=a64_long_operand(A[i+%d])%s;", d.count, offset,
             op[3] == 's' ? "^0x80000000U" : "");
    if (y.lane >= 0) {
      a64_emit(u, "b=a64_long_operand(B[%d]);", y.lane);
    } else {
      a64_emit(u, "b=a64_long_operand(B[i+%d]);", offset);
    }
  }
  a64_emit(u, "D[i]=a64_input(D[i],32);R[i]=a64_result(a,b,D[i],real_bits("
              "fma(real_value(a,32),real_value(b,32),real_value(D[i],32)),32),32,5);}");
  return a64_write_vec(u, d);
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
    /* The mode can be selected at run time. Support RMode, FZ, FZ16, DN and EBF. */
    int r = a64_reg(v[1]);
    a64_emit(u, "if(r%d&0xfc37dfffU)abort();a64_fpcr=(unsigned)r%d;", r, r);
    return 1;
  }
  if (n < 2) {
    return -1;
  }
  a64_vec d = a64_shape(v[0]);
  if (d.base >= 0 && n == 2 && !strcmp(op, "ldr") && *v[1] != '[') {
    return a64_fp_literal(u, d, v[1]);
  }
  if (d.base >= 0 && n == 3 && a64_is(op, "fmlal fmlal2 fmlsl fmlsl2 bfmlalb bfmlalt")) {
    return a64_fml_long(u, op, v, d);
  }
  size_t len = strcspn(op, ".");
  char name[8];
  if (len >= sizeof name) {
    return -1;
  }
  const char *shape = op + len;
  memcpy(name, op, len);
  name[len] = 0;
  op = name;
  int pair = a64_is(op, "faddp fminp fmaxp fminnmp fmaxnmp");
  int reduce = a64_is(op, "fminv fmaxv fminnmv fmaxnmv");
  if (!pair && !reduce && !a64_is(op, "fmin fmax fminnm fmaxnm")) {
    return -1;
  }
  /* A two-operand pairwise operation has a scalar result. In the
   * three-operand form all registers use the mnemonic's arrangement. */
  if (*shape && n == 3) {
    d = a64_list_register(v[0], shape, "");
    if (d.count < 2) {
      return 0;
    }
  }
  if (d.lane >= 0 || d.bits < 16 || d.bits > 64) {
    return 0;
  }
  a64_vec x = *shape ? a64_list_register(v[1], shape, "") : a64_shape(v[1]);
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
    if (d.bits == 16 && !*shape) {
      x = a64_half_source(v[1]);
    } else if (d.bits == 16 && !strcmp(shape, ".2h")) {
      /* Vn.2H is shorter than a normal vector arrangement. */
      x = a64_list_register(v[1], ".4h", "");
      if (x.base >= 0) {
        x.count = 2;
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
    a64_vec y = *shape ? a64_list_register(v[2], shape, "") : a64_shape(v[2]);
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
