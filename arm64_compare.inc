/* Preserve the spelling of other operands, including any symbols. */
static a64_vec a64_fp_operand(const char *s, const char *shape) {
  if (*shape) {
    return a64_list_register(s, shape, "");
  }
  char reg[16];
  size_t len = strlen(s);
  if (len >= sizeof reg) {
    return (a64_vec){-1, 0, 0, -1};
  }
  for (size_t i = 0; i <= len; i++) {
    reg[i] = (char)tolower((unsigned char)s[i]);
  }
  return a64_shape(reg);
}

static int a64_fp_zero(const char *s) {
  if (*s == '#') {
    s++;
  }
  if (*s++ != '0') {
    return 0;
  }
  if (*s == '.') {
    s++;
    while (*s == '0') {
      s++;
    }
  }
  return !*s;
}

/* FCMEQ is quiet. Ordered and absolute comparisons signal invalid for
 * either kind of NaN. Comparisons produce lane masks and leave NZCV alone. */
static int a64_mask_compare(a64_unit *u, const char *op, char **v, int n) {
  if (strcspn(op, ".") != 5) {
    return -1;
  }
  char name[6] = {0};
  for (int i = 0; i < 5; i++) {
    name[i] = (char)tolower((unsigned char)op[i]);
  }
  if (!a64_is(name, "fcmeq fcmge fcmgt fcmle fcmlt facge facgt facle faclt")) {
    return -1;
  }
  const char *shape = op + 5;
  a64_vec d = a64_fp_operand(v[0], shape), x = a64_fp_operand(v[1], shape);
  if (n != 3 || !a64_same(d, x) || d.bits < 16 || d.bits > 64 ||
      (*shape && d.count == 1)) {
    return 0;
  }
  int absolute = name[1] == 'a', zero = !absolute && a64_fp_zero(v[2]);
  if (!zero) {
    /* Clang has no reversed register aliases for scalar half precision. */
    if (d.bits == 16 && d.count == 1 && name[3] == 'l') {
      return 0;
    }
    a64_vec y = a64_fp_operand(v[2], shape);
    if (!a64_same(d, y)) {
      return 0;
    }
    a64_read_vec(u, y, "B");
  }
  a64_read_vec(u, x, "A");
  const char *cmp = name[3] == 'e'   ? "=="
                    : name[3] == 'l' ? (name[4] == 't' ? "<" : "<=")
                                     : (name[4] == 't' ? ">" : ">=");
  a64_emit(u,
           "for(i=0;i<%d;i++){unsigned w=%d;int na,nb;"
           "a=a64_input(A[i],w);b=%s;na=a64_nan(a,w);nb=a64_nan(b,w);"
           "if(na||nb){if(na>%d||nb>%d)a64_fpsr|=1;R[i]=0;}else{",
           d.count, d.bits, zero ? "0" : "a64_input(B[i],w)", name[3] == 'e',
           name[3] == 'e');
  if (absolute) {
    a64_emit(u, "R[i]=-((a&((1ULL<<(w-1))-1))%s(b&((1ULL<<(w-1))-1)));", cmp);
  } else {
    a64_emit(u, "R[i]=-(a64_value(a,w)%sa64_value(b,w));", cmp);
  }
  a64_emit(u, "}}");
  return a64_write_vec(u, d);
}
