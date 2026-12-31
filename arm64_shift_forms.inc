/* Use unsigned distances to each limit so 64-bit mixed sums need no wider
 * temporary. The destination is also the accumulator and may alias x. */
static int a64_mixed_add(a64_unit *u, const char *op, a64_vec d, a64_vec x) {
  if (!a64_same(d, x) || d.bits > 64) {
    return 0;
  }
  a64_read_vec(u, d, "D");
  a64_read_vec(u, x, "A");
  a64_emit(u, "for(i=0;i<%d;i++){Word top=1ULL<<%d,mask=top+(top-1);a=D[i];b=A[i];",
           d.count, d.bits - 1);
  if (*op == 's') {
    /* Flipping the sign bit maps the signed accumulator to [0,mask]. */
    a64_emit(u, "R[i]=b>mask-(a^top)?a64_saturated(top-1):a+b;}");
  } else {
    a64_emit(u, "if(b&top){b=(0-b)&mask;R[i]=a<b?a64_saturated(0):a-b;}"
                "else R[i]=a>mask-b?a64_saturated(mask):a+b;}");
  }
  return a64_write_vec(u, d);
}

/* In the mnemonic-qualified syntax the arrangement describes the result.
 * Derive the source shape, then reuse the normal lane and immediate checks. */
static int a64_shift_form(a64_unit *u, const char *op, char **v, int n) {
  const char *dot = strchr(op, '.');
  char name[16];
  if (!dot || dot == op || (size_t)(dot - op) >= sizeof name) {
    return -1;
  }
  memcpy(name, op, dot - op);
  name[dot - op] = 0;
  int mixed = a64_is(name, "suqadd usqadd");
  int same = a64_is(name, "shl sshr ushr srshr urshr ssra usra srsra ursra sli sri "
                          "sshl ushl srshl urshl sqshl uqshl sqshlu sqrshl uqrshl");
  int high = dot[-1] == '2';
  if (high) {
    name[dot - op - 1] = 0;
  }
  int narrow = a64_is(name, "xtn sqxtn uqxtn sqxtun shrn rshrn sqshrn uqshrn sqshrun "
                            "sqrshrn uqrshrn sqrshrun");
  int wide = a64_is(name, "sshll ushll sxtl uxtl");
  if (!mixed && !same && !narrow && !wide) {
    return -1;
  }
  if (high) {
    name[dot - op - 1] = '2';
  }
  if (n < 2 || n > 3) {
    return 0;
  }
  a64_vec d = a64_list_register(v[0], dot, ""), x = a64_list_register(v[1], dot, "");
  if (!a64_same(d, x) || d.count < 2) {
    return 0;
  }
  if (mixed) {
    return n == 2 && a64_mixed_add(u, name, d, x);
  }
  if (narrow || wide) {
    if (narrow) {
      if (d.bits == 64) {
        return 0;
      }
      x.bits *= 2;
      x.count = 128 / x.bits;
    } else {
      if (d.bits == 8) {
        return 0;
      }
      x.bits /= 2;
      x.count *= 1 + high;
    }
    return a64_resize(u, name, v, n, d, x);
  }
  if (n != 3) {
    return 0;
  }
  char third[16];
  const char *operand = v[2];
  if ((*operand == 'v' || *operand == 'V') && isdigit((unsigned char)operand[1])) {
    a64_vec y = a64_list_register(operand, dot, "");
    if (!a64_same(d, y)) {
      return 0;
    }
    snprintf(third, sizeof third, "v%d%s", y.base / 2, dot);
    operand = third;
  }
  return a64_shift(u, name, d, x, operand);
}
