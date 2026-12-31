/* Use the same unpacked lanes as vector arithmetic. In particular, scalar
 * ADDP reads both halves before clearing the upper half of its destination. */
static int a64_pair_sum(a64_unit *u, a64_vec d, a64_vec x) {
  if (d.bits != 64 || d.count != 1 || x.bits != 64 || x.count != 2) {
    return 0;
  }
  a64_read_vec(u, x, "A");
  a64_emit(u, "R[0]=A[0]+A[1];");
  return a64_write_vec(u, d);
}

static int a64_lane_bits(a64_unit *u, const char *op, a64_vec d, a64_vec x) {
  int reverse = !strcmp(op, "rbit");
  if (!a64_same(d, x) || d.count < 2 || d.bits > 32 || (reverse && d.bits != 8)) {
    return 0;
  }
  a64_read_vec(u, x, "A");
  a64_emit(u, "for(i=0;i<%d;i++){a=A[i];R[i]=0;", d.count);
  if (reverse) {
    a64_emit(u, "for(b=0;b<8;b++){R[i]=(R[i]<<1)|(a&1);a>>=1;}");
  } else {
    /* CLS excludes the sign bit. Complement negative lanes so the remaining
     * leading sign bits can be counted with the same loop as CLZ. */
    int sign = !strcmp(op, "cls");
    if (sign) {
      a64_emit(u, "if(a>>%d)a=~a;", d.bits - 1);
    }
    a64_emit(u, "for(b=1ULL<<%d;b&&!(a&b);b>>=1)R[i]++;", d.bits - 1 - sign);
  }
  a64_emit(u, "}");
  return a64_write_vec(u, d);
}

/* Clang emits ZIP1.8H Vd,Vn,Vm on Darwin and ZIP1 Vd.8H,Vn.8H,Vm.8H
 * on Linux. Keep the original case of symbols in EXT offsets. */
static int a64_permutation(a64_unit *u, const char *op, char **v, int n) {
  if (*v[0] != 'v' && *v[0] != 'V') {
    return -1;
  }
  size_t len = strcspn(op, ".");
  char name[6];
  if (len >= sizeof name) {
    return -1;
  }
  for (size_t i = 0; i < len; i++) {
    name[i] = (char)tolower((unsigned char)op[i]);
  }
  name[len] = 0;
  int table = a64_is(name, "tbl tbx"), extract = !strcmp(name, "ext");
  int unary = a64_is(name, "rev16 rev32 rev64 cnt rbit clz cls");
  if (!table && !extract && !unary && !a64_is(name, "zip1 zip2 uzp1 uzp2 trn1 trn2")) {
    return -1;
  }
  const char *shape = op + len;
  a64_vec d = a64_list_register(v[0], shape, "");
  if (d.count < 2) {
    return 0;
  }
  if (table) {
    return n >= 3 && a64_table(u, name, v, n, d, shape);
  }
  a64_vec x = a64_list_register(v[1], shape, "");
  if (n != (unary ? 2 : extract ? 4 : 3) || !a64_same(d, x)) {
    return 0;
  }
  if (unary) {
    if (a64_is(name, "rbit clz cls")) {
      return a64_lane_bits(u, name, d, x);
    }
    int block = name[0] == 'c' ? 0 : name[3] == '1' ? 16 : name[3] == '3' ? 32 : 64;
    if (block ? block <= d.bits : d.bits != 8) {
      return 0;
    }
    a64_read_vec(u, x, "A");
    if (block) {
      a64_emit(u, "for(i=0;i<%d;i++)R[i]=A[i^%d];", d.count, block / d.bits - 1);
    } else {
      a64_emit(u, "for(i=0;i<%d;i++){a=A[i];R[i]=0;while(a){a&=a-1;R[i]++;}}", d.count);
    }
    return a64_write_vec(u, d);
  }
  a64_vec y = a64_list_register(v[2], shape, "");
  if (!extract) {
    return a64_vec_math(u, name, d, x, y, d, n);
  }
  uint64_t k;
  if (d.bits != 8 || !a64_same(d, y) || !a64_immediate(u, v[3], &k) ||
      k >= (unsigned)d.count) {
    return 0;
  }
  a64_read_vec(u, x, "A");
  a64_read_vec(u, y, "B");
  a64_emit(u, "for(i=0;i<%d;i++){a=i+%u;R[i]=a<%d?A[a]:B[a-%d];}", d.count, (unsigned)k,
           d.count, d.count);
  return a64_write_vec(u, d);
}
