/* ARM ELF uses variant I TLS. The thread pointer precedes an eight-byte
 * control block and the aligned template. Keep initialized and zero-filled
 * storage separate, even when input units interleave their sections. */
enum { A32_DATA, A32_TDATA, A32_TBSS };

static int a32_tls_sections(a32_state *s) {
  int section = A32_DATA;
  for (s->index = 0; s->index < s->count; s->index++) {
    a32_line *l = s->lines + s->index;
    const char *op = l->op ? l->op : "";
    if (s->index && l->file != l[-1].file) {
      section = A32_DATA;
    }
    if (a32_in(".text .data .bss .rodata .section .tdata .tbss", op)) {
      if (!strcmp(op, ".section") && !l->count) {
        return 0;
      }
      const char *name = !strcmp(op, ".section") ? l->arg[0] : op;
      section = A32_DATA;
      if (!strncmp(name, ".tdata", 6) && (!name[6] || name[6] == '.')) {
        section = A32_TDATA;
      } else if (!strncmp(name, ".tbss", 5) && (!name[5] || name[5] == '.')) {
        section = A32_TBSS;
      }
      /* Clang permits arbitrary section names on _Thread_local objects.
       * SHF_TLS and the ELF section type identify their storage class. */
      if (!strcmp(op, ".section") && l->count >= 2 && strchr(l->arg[1], 'T')) {
        if (l->count < 3 || !a32_in("%progbits %nobits", l->arg[2])) {
          return 0;
        }
        int type = !strcmp(l->arg[2], "%nobits") ? A32_TBSS : A32_TDATA;
        if (section && section != type) {
          return 0;
        }
        section = type;
      }
      if (section && !s->tls_align) {
        s->tls_align = 8;
      }
    }
    if (section && *op && *op != '.') {
      return 0;
    }
    if (section && a32_in(".align .p2align .balign", op)) {
      unsigned align;
      if (!l->count || !a32_number(l->arg[0], &align) || align > 32768) {
        return 0;
      }
      if (strcmp(op, ".balign")) {
        if (align > 15) {
          return 0;
        }
        align = 1u << align;
      }
      if (!align || (align & (align - 1))) {
        return 0;
      }
      if (align > s->tls_align) {
        s->tls_align = align;
      }
    }
    l->tls = a32_in(".comm .lcomm .set .equ .equiv .thumb_set", op) ? 0 : section;
  }
  return 1;
}

/* TPIDRURO is the only supported coprocessor register here. */
static int a32_read_tp(a32_state *s, char **a, int count) {
  unsigned opc1, opc2;
  if (count != 6 || strcmp(a[0], "p15") || !a32_number(a[1], &opc1) || opc1 ||
      strcmp(a[3], "c13") || strcmp(a[4], "c0") || !a32_number(a[5], &opc2) ||
      opc2 != 3 || *a[1] == '=' || *a[5] == '=') {
    return 0;
  }
  int dst = a32_reg(a[2]);
  return dst >= 0 && dst < 15 && !(dst == 13 && s->lines[s->index].thumb) &&
         a32_emit(s, "r%d=%u;", dst, s->tp);
}

static int a32_tls_offset(a32_state *s, const char *expr, unsigned *value) {
  char name[256], kind[16];
  int end = 0;
  if (sscanf(expr, "%255[^(](%15[^)])%n", name, kind, &end) != 2 || !end || expr[end] ||
      !a32_in("TPOFF TLSLDO", kind)) {
    return 0;
  }
  int i = a32_lookup(s, name);
  if (i < 0 || !s->lines[i].tls) {
    return 0;
  }
  *value = s->lines[i].address - s->tp - (!strcmp(kind, "TLSLDO") ? s->tls_align : 0);
  return 1;
}
