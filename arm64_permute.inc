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
