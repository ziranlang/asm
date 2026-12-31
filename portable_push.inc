/* NASM's qword describes the stack slot. The shared encoder still checks
 * that the immediate can be sign-extended from imm8 or imm32. */
static int nasm_push_operand(Assembler *a, char *text, Operand *value) {
  int qword = nasm_keyword(text, "qword");
  if (qword) {
    text = as_strip(text + 5);
  }
  if (!as_operand(a, text, value, 0)) {
    return 0;
  }
  if (qword) {
    if (value->width && (value->kind != REG || value->width != 64)) {
      return 0;
    }
    value->width = 64;
  }
  return value->kind != MEM || value->width == 64;
}

static int lower_push(Assembler *a, Operand source, int count) {
  if (count != 1 || (source.width && source.width != 64) ||
      (source.kind != IMM && source.kind != REG && source.kind != MEM)) {
    return as_fail(a, "expected a 64-bit push operand in ZX assembly");
  }
  a->portable->stack = 1;
  /* Both PUSH RSP and a memory source based on RSP use its old value. */
  return lower_read(a, "x", source, 64) &&
         lower_emit(a, "if(r4<8||r4>32768||(r4&7))abort();r4-=8;stack[r4>>3]=x;\n");
}
