/* NEON structure lists are expressed in D registers after expanding Q aliases.
 * A negative lane denotes a whole register (-1) or a broadcast load (-2). */
typedef struct {
  int reg[4], count, lane;
} a32_structure_list;

static int a32_take(char **p, char c) {
  if (**p != c) {
    return 0;
  }
  *p = a32_skip(*p + 1);
  return 1;
}

static int a32_structure_reg(char **p, int vector) {
  char name[5];
  int n = 0;
  while (isalnum((unsigned char)**p) && n < 4) {
    name[n++] = (char)tolower((unsigned char)*(*p)++);
  }
  name[n] = 0;
  *p = a32_skip(*p);
  if (!vector) {
    return a32_reg(name);
  }
  a32_vec reg = a32_vreg(name);
  return reg.size >= 64 ? reg.base : -1;
}

static int a32_structure_regs(char **p, a32_structure_list *list, int w) {
  int braces = a32_take(p, '{'), range = 0;
  int previous = -1;
  for (;;) {
    int group = tolower((unsigned char)**p) == 'q' ? 2 : 1;
    int base = a32_structure_reg(p, 1), lane = -1;
    if (base < 0 || (range && base < previous)) {
      return 0;
    }
    if (a32_take(p, '[')) {
      lane = -2;
      if (isdigit((unsigned char)**p)) {
        long index = strtol(*p, p, 0);
        if (index >= 64 / w) {
          return 0;
        }
        lane = (int)index;
        *p = a32_skip(*p);
      }
      if (!a32_take(p, ']')) {
        return 0;
      }
    }
    if (list->count && lane != list->lane) {
      return 0;
    }
    list->lane = lane;
    /* Expand each range from its own start, after mapping Q aliases to
     * D pairs. A list may mix ranges and individual registers. */
    int first = range ? list->reg[list->count - 1] + 1 : base;
    int end = base + group;
    if (end < first || list->count + end - first > 4) {
      return 0;
    }
    for (int i = first; i < end; i++) {
      list->reg[list->count++] = i;
    }
    if (!braces || a32_take(p, '}')) {
      return a32_take(p, ',');
    }
    previous = base;
    range = !range && a32_take(p, '-');
    if (!range && !a32_take(p, ',')) {
      return 0;
    }
  }
}

static int a32_structure_align(int bits, int fields, int regs, int w, int lane) {
  if (lane == -1) {
    return bits == 64 || (bits == 128 && !(regs & 1)) || (bits == 256 && regs == 4);
  }
  return fields != 3 &&
         ((bits == fields * w && bits >= 16) || (fields == 4 && w == 32 && bits == 64));
}

static int a32_structure(a32_state *s, const char *op, const char *type, char *p) {
  int fields = op[3] - '0', load = op[1] == 'l';
  if (!a32_in("8 16 32 64 i8 i16 i32 i64 u8 u16 u32 u64 s8 s16 s32 s64 f32 f64 p8 p16",
              type)) {
    return 0;
  }
  int w = atoi(type + !!isalpha((unsigned char)*type));
  a32_structure_list list = {0};
  if (!a32_structure_regs(&p, &list, w) || !a32_take(&p, '[')) {
    return 0;
  }
  int n = list.count, lane = list.lane, full = lane == -1, replicate = lane == -2;
  if ((w == 64 && (!full || fields != 1)) || (replicate && !load) ||
      !(n == fields || (full && (fields == 1 || (fields == 2 && n == 4))) ||
        (replicate && fields == 1 && n == 2))) {
    return 0;
  }
  int step = n > 1 ? list.reg[1] - list.reg[0] : 1;
  if (step != 1 && !(step == 2 && fields > 1 && n == fields && (lane < 0 || w != 8))) {
    return 0;
  }
  for (int i = 1; i < n; i++) {
    if (list.reg[i] != list.reg[0] + i * step) {
      return 0;
    }
  }
  int base = a32_structure_reg(&p, 0);
  if (base < 0 || base == 15) {
    return 0;
  }
  int alignment = 1;
  if (*p == ',' || *p == ':') {
    a32_take(&p, ',');
    if (!a32_take(&p, ':') || !isdigit((unsigned char)*p)) {
      return 0;
    }
    long bits = strtol(p, &p, 0);
    if (bits > 256 || !a32_structure_align((int)bits, fields, n, w, lane)) {
      return 0;
    }
    alignment = (int)bits / 8;
    p = a32_skip(p);
  }
  if (!a32_take(&p, ']')) {
    return 0;
  }
  int size = w / 8, bytes = full ? n * 8 : fields * size;
  A32_OUT("addr=r%d;if(addr>%du)abort();", base, 65536 - bytes);
  if (!load && !a32_store_range(s, bytes)) {
    return 0;
  }
  if (alignment > 1) {
    A32_OUT("if(addr&%du)abort();", alignment - 1);
  }
  if (a32_take(&p, '!')) {
    A32_OUT("r%d=addr+%d;", base, bytes);
  } else if (a32_take(&p, ',')) {
    int post = a32_structure_reg(&p, 0);
    if (post < 0 || post == 13 || post == 15) {
      return 0;
    }
    A32_OUT("r%d=(unsigned)(addr+r%d);", base, post);
  }
  if (*p) {
    return 0;
  }
  /* VLD2 with four registers places field zero in the first two D registers.
   * For lane transfers only the selected bytes change. Broadcasts repeatedly
   * read the same element and advance the base by just one structure. */
  int per = n / fields;
  for (int i = 0; i < n; i++) {
    int offset = (i / per) * size + (full ? (i % per) * 8 * fields : 0);
    if (!load || lane >= 0) {
      A32_OUT("read_lanes(R,%d,8,64);", list.reg[i]);
    }
    A32_OUT("for(vi=0;vi<%d;vi++){k=addr+%d+(vi/%d)*%d+vi%%%d;", lane >= 0 ? size : 8,
            offset, size, full ? fields * size : 0, size);
    int start = lane >= 0 ? lane * size : 0;
    if (load) {
      A32_OUT("R[%d+vi]=mem[k];}write_lanes(%d,8,64);", start, list.reg[i]);
    } else {
      A32_OUT("mem[k]=R[%d+vi];}", start);
    }
  }
  return 1;
}
