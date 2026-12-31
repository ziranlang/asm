/* The encoder has validated the implicit operands (including explicit spellings).
 * Read and write each element in instruction order: an overlapping MOVS can
 * read a value stored by the preceding iteration. */
static int lower_string(Assembler *a, const char *op, Operand *v, int n) {
  if (!n && (!strcmp(op, "cld") || !strcmp(op, "std"))) {
    return lower_emit(a, "df=%d;\n", *op == 's');
  }
  int unequal = !strncmp(op, "repne ", 6);
  int repeat = unequal || !strncmp(op, "rep ", 4) || !strncmp(op, "repe ", 5);
  if (repeat) {
    op = strchr(op, ' ') + 1;
  }
  if (strlen(op) != 5 || !strchr("bwldq", op[4])) {
    return -1;
  }
  int move = !strncmp(op, "movs", 4), store = !strncmp(op, "stos", 4);
  int load = !strncmp(op, "lods", 4), compare = !strncmp(op, "cmps", 4);
  int scan = !strncmp(op, "scas", 4);
  if (!move && !store && !load && !compare && !scan) {
    return -1;
  }
  int bits = op[4] == 'b' ? 8 : op[4] == 'w' ? 16 : op[4] == 'q' ? 64 : 32;
  int address = v[0].address == 32 || v[1].address == 32 ? 32 : 64;
  const char *type = lower_type(address);
  Operand src = as_empty();
  src.kind = MEM;
  src.base = 6;
  src.address = address;
  src.width = bits;
  Operand dst = src;
  dst.base = 7;
  Operand acc = {.kind = REG, .width = bits, .reg = 0};
  if (repeat && !lower_emit(a, "while((%s)r1){\n", type)) {
    return 0;
  }
  if (!lower_read(a, "x", store || scan ? acc : src, bits)) {
    return 0;
  }
  if (compare || scan) {
    if (!lower_read(a, "y", dst, bits) || !lower_arithmetic(a, "cmp", acc, 2)) {
      return 0;
    }
  } else if (!lower_write(a, load ? acc : dst, "x")) {
    return 0;
  }
  if (!lower_emit(a, "t=df?0ULL-%d:%d;", bits / 8, bits / 8) ||
      (!(store || scan) && !lower_emit(a, "r6=(%s)(r6+t);", type)) ||
      (!load && !lower_emit(a, "r7=(%s)(r7+t);", type))) {
    return 0;
  }
  if (!repeat) {
    return 1;
  }
  return lower_emit(a, "r1=(%s)(r1-1);", type) &&
         (!(compare || scan) || lower_emit(a, "if(%szf)break;", unequal ? "" : "!")) &&
         lower_emit(a, "}\n");
}
