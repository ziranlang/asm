/* Pairwise widening admits a single D lane, spelled Vd.1D, whereas
 * across-vector reductions always name a scalar destination. */
static int a64_long_sum(a64_unit *u, const char *op, const char *shape, char **v,
                        int n) {
  int across = op[5] == 'v', accumulate = op[3] == 'a';
  if (n != 2) {
    return 0;
  }
  a64_vec d = across ? a64_shape(v[0]) : a64_list_register(v[0], shape, "");
  a64_vec x = a64_list_register(v[1], shape, "");
  if (*shape && !across) {
    if (!a64_same(d, x)) {
      return 0;
    }
    x.bits /= 2;
    x.count *= 2;
  }
  if (d.base < 0 || x.base < 0 || d.lane >= 0 || x.lane >= 0 || x.bits < 8 ||
      x.bits > 32 || d.bits != 2 * x.bits ||
      (across ? d.count != 1 || x.count < 4 : x.count != 2 * d.count)) {
    return 0;
  }
  a64_read_vec(u, x, "A");
  if (accumulate) {
    a64_read_vec(u, d, "R");
  } else {
    a64_emit(u, "for(i=0;i<%d;i++)R[i]=0;", d.count);
  }
  a64_emit(u, "for(i=0;i<%d;i++){a=A[i];", x.count);
  if (*op == 's') {
    a64_emit(u, "a=(long long)(a<<%d)>>%d;", 64 - x.bits, 64 - x.bits);
  }
  a64_emit(u, "R[%s]+=a;}", across ? "0" : "i/2");
  return a64_write_vec(u, d);
}

static int a64_arithmetic_form(a64_unit *u, const char *op, char **v, int n) {
  size_t len = strcspn(op, ".");
  char name[8];
  if (len >= sizeof name) {
    return -1;
  }
  memcpy(name, op, len);
  name[len] = 0;
  const char *shape = op + len;
  if (a64_is(name, "saddlv uaddlv saddlp uaddlp sadalp uadalp")) {
    return a64_long_sum(u, name, shape, v, n);
  }
  /* For horizontal reductions the suffix describes the source, while
   * the scalar destination still carries its own element width. */
  if (a64_is(name, "addv sminv smaxv uminv umaxv") ||
      (!strcmp(name, "addp") && n == 2)) {
    a64_vec d = a64_shape(v[0]), x = a64_list_register(v[1], shape, "");
    if (n != 2 || d.count != 1 || d.lane >= 0 || d.bits != x.bits || x.lane >= 0) {
      return 0;
    }
    if (!strcmp(name, "addp")) {
      return a64_pair_sum(u, d, x);
    }
    if (strcmp(name, "addv")) {
      return a64_extrema(u, name, n, d, x, x);
    }
    if (x.count < 4) {
      return 0;
    }
    a64_read_vec(u, x, "A");
    a64_emit(u, "R[0]=0;for(i=0;i<%d;i++)R[0]+=A[i];", x.count);
    return a64_write_vec(u, d);
  }
  int compare = a64_is(name, "cmeq cmgt cmge cmhi cmhs cmlt cmle cmlo cmls cmtst");
  if (!compare &&
      (!*shape ||
       !a64_is(name, "add sub neg abs sqneg sqabs sqadd sqsub uqadd uqsub "
                     "sabd uabd saba uaba shadd uhadd srhadd urhadd shsub uhsub "
                     "smin smax umin umax addp sminp smaxp uminp umaxp"))) {
    return -1;
  }
  int unary = a64_is(name, "neg abs sqneg sqabs");
  a64_vec d = *shape ? a64_list_register(v[0], shape, "") : a64_shape(v[0]);
  a64_vec x = *shape ? a64_list_register(v[1], shape, "") : a64_shape(v[1]);
  if (n != (unary ? 2 : 3) || !a64_same(d, x) ||
      (d.count == 1 && (*shape || d.bits != 64))) {
    return 0;
  }
  if (unary) {
    return a64_vec_math(u, name, d, x, x, d, n);
  }
  uint64_t zero;
  if (compare && a64_is(name, "cmeq cmgt cmge cmlt cmle") &&
      a64_immediate(u, v[2], &zero) && !zero) {
    const char *test = !strcmp(name, "cmeq")   ? "!a"
                       : !strcmp(name, "cmgt") ? "a&&!neg"
                       : !strcmp(name, "cmge") ? "!neg"
                       : !strcmp(name, "cmlt") ? "neg"
                                               : "neg||!a";
    a64_read_vec(u, x, "A");
    a64_emit(u, "for(i=0;i<%d;i++){a=A[i];Word neg=a>>%d;R[i]=-(%s);}", d.count,
             d.bits - 1, test);
    return a64_write_vec(u, d);
  }
  a64_vec y = *shape ? a64_list_register(v[2], shape, "") : a64_shape(v[2]);
  if (!a64_same(d, y)) {
    return 0;
  }
  if (a64_is(name, "sminp smaxp uminp umaxp")) {
    return a64_extrema(u, name, n, d, x, y);
  }
  if (compare && name[2] == 'l') {
    const char *reverse = name[3] == 't'   ? "cmgt"
                          : name[3] == 'e' ? "cmge"
                          : name[3] == 'o' ? "cmhi"
                                           : "cmhs";
    return a64_vec_math(u, reverse, d, y, x, d, n);
  }
  return a64_vec_math(u, name, d, x, y, d, n);
}
