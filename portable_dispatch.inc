/* C99 lowers a switch to a balanced search. Long programs need one return
 * destination per call and one indirect destination per text address. Both
 * values are guest words, including their high bits. */
static int lower_indirect_dispatch(Assembler *a) {
  if (!lower_emit(a, "indirect:switch(x){\n")) {
    return 0;
  }
  /* Two labels can name the same instruction. Keep the first symbol for
   * each address, just as a direct search in symbol order would. */
  size_t end = a->portable->text_end;
  unsigned char *seen = calloc(end / 8 + 1, 1);
  if (!seen) {
    return as_fail(a, "cannot allocate ZX indirect target set");
  }
  int ok = 1;
  for (size_t i = 0; i < a->nsym && ok; ++i) {
    ziran_elf_symbol s = a->symbols[i];
    if (s.section != 1 || s.value >= end) {
      continue;
    }
    unsigned mask = 1u << (s.value & 7);
    if (!(seen[s.value >> 3] & mask)) {
      seen[s.value >> 3] |= mask;
      ok = lower_emit(a, "case %lluULL:goto L%u;\n",
                      (unsigned long long)lower_text_address(s.value), (unsigned)i + 1);
    }
  }
  free(seen);
  return ok && lower_emit(a, "default:abort();}\n");
}

static int lower_return_dispatch(Assembler *a) {
  if (!lower_emit(a, "if(r4!=32768){x=guest_pop(stack,r4);r4+=8;switch(x){\n")) {
    return 0;
  }
  for (unsigned i = 1; i <= a->portable->calls; ++i) {
    if (!lower_emit(a, "case %u:goto C%u;\n", i, i)) {
      return 0;
    }
  }
  return lower_emit(a, "default:abort();}}\n");
}

/* Put the bounds and alignment checks in one place. Pass the old SP by
 * value, so a PUSH using SP itself still reads that register before writing. */
static int lower_stack_prelude(Assembler *a) {
  return lower_emit(a,
                    "#include <stdlib.h>\n"
                    "static unsigned long long guest_push(unsigned long long *st,"
                    "unsigned long long sp,unsigned long long x){"
                    "if(sp<8||sp>32768||(sp&7))abort();sp-=8;st[sp>>3]=x;return sp;}\n"
                    "static unsigned long long guest_pop(unsigned long long *st,"
                    "unsigned long long sp){"
                    "if(sp>=32768||(sp&7))abort();return st[sp>>3];}\n");
}
