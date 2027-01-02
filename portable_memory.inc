/* Guest addresses are integers. Reuse the assembler's ELF section bytes and
 * one-based symbols, including forward references. A symbolic RIP displacement
 * already denotes S + A: the encoder accounts for the next PC in its fixup. */
static int lower_memory_address(Assembler *a, Operand m) {
  if (m.base > 16 || m.index >= 16 || m.address == 16 ||
      (m.base == 16 && (!m.symbol || m.index >= 0))) {
    return as_fail(a, "unsupported ZX memory address");
  }
  a->portable->memory = 1;
  int base = m.base >= 0 && m.base < 16;
  if (base) {
    if (!lower_emit(a, "ma=r%d;", m.base) ||
        (m.value && !lower_emit(a, "ma+=%lluULL;", (unsigned long long)m.value))) {
      return 0;
    }
  } else if (!lower_emit(a, "ma=%lluULL;", (unsigned long long)m.value)) {
    return 0;
  }
  if (m.symbol) {
    unsigned id = as_symbol(a, m.symbol);
    /* An R_X86_64_NONE record keeps this reference for validation even
     * when as_finish resolves a PC-relative fixup within .text. */
    if (!as_fix(a, id, 0, as_here(a), 0) || !lower_emit(a, "ma+=MS%u;", id)) {
      return 0;
    }
  }
  if (m.index >= 0 && !lower_emit(a, "ma+=r%d*%d;", m.index, m.scale)) {
    return 0;
  }
  return m.address != 32 || lower_emit(a, "ma=(unsigned)ma;");
}

static int lower_memory_access(Assembler *a, Operand m, int width) {
  if (width != 8 && width != 16 && width != 32 && width != 64) {
    return as_fail(a, "expected scalar memory width in ZX assembly");
  }
  a->portable->stack = 1;
  return lower_memory_address(a, m);
}

static int lower_memory_read(Assembler *a, const char *name, Operand m, int width) {
  if (m.kind == IMM) {
    return lower_memory_address(a, m) &&
           lower_emit(a, "%s=(%s)ma;", name, lower_type(width));
  }
  int bits = m.width ? m.width : width;
  return lower_memory_access(a, m, bits) &&
         lower_emit(a, "%s=%s(stack,ma,%d,0,0);", name,
                    a->portable->locked ? "mem_raw" : "mem_access", bits / 8);
}

static int lower_memory_write(Assembler *a, Operand m, const char *value) {
  return lower_memory_access(a, m, m.width) &&
         lower_emit(a, "%s(stack,ma,%d,1,(%s));\n",
                    a->portable->locked ? "mem_raw" : "mem_access", m.width / 8, value);
}

/* Static data ends below 2 GiB. Give text labels a separate range based
 * on encoded offsets so aliases compare equal, without exposing host PCs. */
static uint64_t lower_text_address(uint64_t offset) {
  return UINT64_C(0x80000000) + offset;
}

static int lower_symbol_address(Assembler *a, ziran_elf_symbol s, uint64_t *address) {
  if (s.section <= a->sections.count && a->sections.info[s.section].base) {
    *address = a->sections.info[s.section].base + s.value;
  } else if (a->nasm && s.section == 0xfff1) {
    /* A forward EQU can still be symbolic when its operand is emitted. */
    *address = s.value;
  } else if (s.section == 1 &&
             (a->nasm || (a->portable->flow && a->portable->flow->unit &&
                          a->portable->flow->unit->version >= 17))) {
    *address = lower_text_address(s.value);
  } else if (a->nasm && !s.section && s.bind == 2) {
    *address = 0;
  } else {
    return 0;
  }
  return 1;
}

/* Leave a gap around every section so an overrun cannot silently continue
 * into the next array. The stack retains its original [0,32768) addresses. */
static int lower_memory_layout(Assembler *a) {
  uint64_t next = 65536;
  for (unsigned i = 1; i <= a->sections.count; ++i) {
    ziran_elf_section *s = &a->sections.items[i - 1];
    /* Text literals already have their guest text addresses. */
    if (a->sections.info[i].base || (s->flags & 6) != 2) {
      continue;
    }
    uint64_t align = s->align > 16 ? s->align : 16;
    a->sections.info[i].base = (next + align - 1) & ~(align - 1);
    next = a->sections.info[i].base + s->size + 16;
    if (next > INT32_MAX) {
      return as_fail(a, "ZX static address space exceeded");
    }
  }
  for (size_t i = 0; i < a->nrel; ++i) {
    ziran_elf_reloc r = a->relocs[i];
    ziran_elf_symbol target = a->symbols[r.symbol - 1];
    if (r.type && !a->sections.info[r.section].base) {
      continue;
    }
    uint64_t address;
    if (!lower_symbol_address(a, target, &address)) {
      return as_fail(a, r.type ? "unsupported ZX static relocation"
                               : "ZX memory reference requires a data symbol");
    }
    if (!a->sections.info[r.section].base) {
      continue;
    }
    ziran_elf_section *s = &a->sections.items[r.section - 1];
    int bytes = r.type == RX_64 ? 8 : r.type == RX_32 ? 4 : 0;
    if (!bytes || !s->data || r.offset > s->size ||
        (size_t)bytes > s->size - r.offset) {
      return as_fail(a, "unsupported ZX static relocation");
    }
    uint64_t addr = address + (uint64_t)r.addend;
    if (bytes == 4 && addr > UINT32_MAX) {
      return as_fail(a, "ZX static relocation out of range");
    }
    as_put((unsigned char *)s->data + r.offset, addr, bytes);
  }
  return 1;
}

/* A bounded character array omits the literal's implicit trailing NUL. Keep
 * arbitrary bytes (including embedded zeros) in one initializer node instead
 * of constructing a token pair and an expression tree for every element. */
static int lower_bytes(Assembler *a, const unsigned char *data, size_t size) {
  while (size) {
    char line[1024];
    size_t n = 0;
    line[n++] = '"';
    while (size && n + 6 <= sizeof line) {
      unsigned c = *data++;
      --size;
      if (c >= 32 && c < 127 && c != '?' && c != '"' && c != '\\') {
        line[n++] = (char)c;
      } else {
        line[n++] = '\\';
        line[n++] = (char)('0' + (c >> 6));
        line[n++] = (char)('0' + ((c >> 3) & 7));
        line[n++] = (char)('0' + (c & 7));
      }
    }
    line[n++] = '"';
    line[n++] = '\n';
    if (!gas_append(&a->portable->code, line, n)) {
      return as_fail(a, "portable byte initializer limit exceeded");
    }
  }
  return 1;
}

static int lower_memory_prelude(Assembler *a) {
  if (!lower_memory_layout(a)) {
    return 0;
  }
  if (!a->portable->memory) {
    return 1;
  }
  for (size_t i = 0; !a->portable->compact && i < a->nsym; ++i) {
    ziran_elf_symbol s = a->symbols[i];
    uint64_t address;
    if (lower_symbol_address(a, s, &address) &&
        !lower_emit(a, "#define MS%u %lluULL\n", (unsigned)i + 1,
                    (unsigned long long)address)) {
      return 0;
    }
  }
  if (!a->portable->stack) {
    return 1;
  }
  for (unsigned i = 1; i <= a->sections.count; ++i) {
    ziran_elf_section *s = &a->sections.items[i - 1];
    if (!a->sections.info[i].base || !s->size) {
      continue;
    }
    if (!lower_emit(a, "static unsigned char md%u[%zu]", i, s->size)) {
      return 0;
    }
    const unsigned char *data = s->data;
    if (data && (!lower_emit(a, "=") || !lower_bytes(a, data, s->size))) {
      return 0;
    }
    if (!lower_emit(a, ";\n")) {
      return 0;
    }
  }
  /* Transfer at most one word, checking the entire remaining span first.
   * In particular a vector store cannot partially write before trapping. */
  if (!lower_emit(
          a,
          "#include <stdlib.h>\n"
          "static unsigned long long %s(unsigned long long *st,"
          "unsigned long long p,unsigned span,int store,unsigned long long val){\n"
          "unsigned i,k,b,n=span>8?8:span;unsigned long long out=0;"
          "if(p<=32768-span){for(i=0;i<n;++i){k=(unsigned)(p+i)>>3;b=((p+i)&7)*8;"
          "if(store)st[k]=(st[k]&~(255ULL<<b))|(((val>>(8*i))&255ULL)<<b);"
          "else out|=((st[k]>>b)&255ULL)<<(8*i);}return out;}\n",
          a->portable->atomics ? "mem_raw" : "mem_access")) {
    return 0;
  }
  for (unsigned i = 1; i <= a->sections.count; ++i) {
    ziran_elf_section *s = &a->sections.items[i - 1];
    if (!a->sections.info[i].base || !s->size) {
      continue;
    }
    if (!lower_emit(a,
                    "if(p>=%uULL&&p<=%uULL-span){k=(unsigned)p-%u;"
                    "if(store){",
                    (unsigned)a->sections.info[i].base,
                    (unsigned)(a->sections.info[i].base + s->size),
                    (unsigned)a->sections.info[i].base) ||
        !(s->flags & 1
              ? lower_emit(a, "for(i=0;i<n;++i)md%u[k+i]=(unsigned char)(val>>(8*i));",
                           i)
              : lower_emit(a, "abort();")) ||
        !lower_emit(a,
                    "}else for(i=0;i<n;++i)out|=(unsigned long "
                    "long)md%u[k+i]<<(8*i);return out;}\n",
                    i)) {
      return 0;
    }
  }
  if (!lower_emit(a, a->portable->syscalls ? "return map_access(p,span,store,val);}\n"
                                           : "abort();return 0;}\n")) {
    return 0;
  }
  /* One guard covers all aliases, including unaligned and overlapping
   * accesses. C99 machine targets use atomic exchange and store. Saved ZX
   * linear memory is private to one thread (C99 frontend lower.c). */
  return !a->portable->atomics ||
         lower_emit(
             a,
             "static unsigned mem_guard;\n"
             "static void mem_enter(void){while(__atomic_exchange_n(&mem_guard,1,5)){} "
             "}\n"
             "static void mem_leave(void){__atomic_store_n(&mem_guard,0,5);}\n"
             "static unsigned long long mem_access(unsigned long long *st,unsigned "
             "long long p,"
             "unsigned span,int store,unsigned long long val){unsigned long long out;"
             "mem_enter();out=mem_raw(st,p,span,store,val);mem_leave();return out;}\n");
}
