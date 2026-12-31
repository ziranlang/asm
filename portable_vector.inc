/* The vector register file has 32 overlapping XMM/YMM/ZMM registers and
 * eight separate MMX words. Extract lanes by value before writing any result,
 * including when an input and the destination are the same register. */
static int vector_base(Operand r) {
  return r.kind == MM ? 256 + r.reg : r.reg * 8;
}

static int vector_register(Operand r) {
  return r.kind == MM || r.kind == XMM;
}

static int vector_clear_upper(Assembler *a, Operand d, int vex) {
  return !vex || d.width == 512 ||
         lower_emit(a, "for(i=%d;i<8;++i)z[%d+i]=0;\n", d.width / 64, vector_base(d));
}

/* Compute the guest address once. The first word checks the entire vector,
 * including section permissions. Later words use the same checked range. */
static int vector_memory(Assembler *a, Operand mem, int bits, int aligned,
                         const char *file, int base, int store) {
  if (mem.kind != MEM ||
      (bits != 32 && bits != 64 && bits != 128 && bits != 256 && bits != 512)) {
    return as_fail(a, "unsupported ZX vector memory operand");
  }
  a->portable->stack = 1;
  if (!lower_memory_address(a, mem) ||
      (aligned && !lower_emit(a, "if(ma&%d)abort();", bits / 8 - 1)) ||
      !lower_emit(a, "for(i=0;i<%d;++i)", (bits + 63) / 64)) {
    return 0;
  }
  if (store) {
    return lower_emit(a, "mem_access(stack,ma+8*i,%d-8*i,1,%s[%d+i]);\n", bits / 8,
                      file, base);
  }
  return lower_emit(a, "%s[%d+i]=mem_access(stack,ma+8*i,%d-8*i,0,0);\n", file, base,
                    bits / 8);
}

static int vector_move(Assembler *a, Operand d, Operand s, int vex, int aligned) {
  Operand reg = d.kind == MEM ? s : d;
  int words = reg.width / 64;
  if (vector_register(d) && vector_register(s) && d.width == s.width) {
    return lower_emit(a, "for(i=0;i<%d;++i)z[%d+i]=z[%d+i];\n", words, vector_base(d),
                      vector_base(s)) &&
           vector_clear_upper(a, d, vex);
  }
  Operand mem = d.kind == MEM ? d : s;
  return vector_register(reg) &&
         vector_memory(a, mem, reg.width, aligned, "z", vector_base(reg),
                       d.kind == MEM) &&
         (d.kind == MEM || vector_clear_upper(a, d, vex));
}

static int vector_bits(char c) {
  return c == 'b' ? 8 : c == 'w' ? 16 : c == 'd' ? 32 : c == 'q' ? 64 : 0;
}

/* Lanes x and y are unsigned. XOR with the high bit orders signed lanes
 * without relying on implementation-defined signed conversions. */
static const char *vector_binary(const char *op, int *bits) {
  size_t n = strlen(op);
  *bits = vector_bits(op[n - 1]);

  static const struct {
    const char *name, *expr;
  } ops[] = {{"padd", "x+y"},
             {"psub", "x-y"},
             {"pavg", "(x+y+1)>>1"},
             {"paddus", "x+y>m?m:x+y"},
             {"psubus", "x<y?0:x-y"},
             {"padds", "((x^h)+(y^h)<h?0:(x^h)+(y^h)>m+h?m:(x^h)+(y^h)-h)^h"},
             {"psubs", "((x^h)+h<(y^h)?0:(x^h)+h>(y^h)+m?m:(x^h)+h-(y^h))^h"},
             {"pminu", "x<y?x:y"},
             {"pmaxu", "x>y?x:y"},
             {"pmins", "(x^h)<(y^h)?x:y"},
             {"pmaxs", "(x^h)>(y^h)?x:y"},
             {"pcmpeq", "0ULL-(x==y)"},
             {"pcmpgt", "0ULL-((x^h)>(y^h))"},
             {"pmull", "x*y"},
             {"pmulh", "(((x^h)-h)*((y^h)-h))>>16"},
             {"pmulhu", "(x*y)>>16"},
             {"psign", "y==0?0:(y&h)?0ULL-x:x"}};

  for (size_t j = 0; j < sizeof ops / sizeof *ops; ++j) {
    if (*bits && strlen(ops[j].name) == n - 1 && !strncmp(op, ops[j].name, n - 1)) {
      return ops[j].expr;
    }
  }
  *bits = 64;
  if (!strcmp(op, "pand") || !strcmp(op, "pandd") || !strcmp(op, "pandq") ||
      !strcmp(op, "andps") || !strcmp(op, "andpd")) {
    return "x&y";
  }
  if (!strcmp(op, "pandn") || !strcmp(op, "pandnd") || !strcmp(op, "pandnq") ||
      !strcmp(op, "andnps") || !strcmp(op, "andnpd")) {
    return "~x&y";
  }
  if (!strcmp(op, "por") || !strcmp(op, "pord") || !strcmp(op, "porq") ||
      !strcmp(op, "orps") || !strcmp(op, "orpd")) {
    return "x|y";
  }
  if (!strcmp(op, "pxor") || !strcmp(op, "pxord") || !strcmp(op, "pxorq") ||
      !strcmp(op, "xorps") || !strcmp(op, "xorpd")) {
    return "x^y";
  }
  return NULL;
}

#include "portable_lanes.inc"
#include "portable_float.inc"
#include "portable_mask.inc"

static int lower_vector(Assembler *a, const char *op, Operand *v, int n) {
  int vex = *op == 'v';
  op += vex;
  Operand d = v[0], s = v[1];
  a->portable->vectors = 1;
  if (vex && (!strncmp(op, "pcompress", 9) || !strncmp(op, "compress", 8) ||
              !strncmp(op, "pexpand", 7) || !strncmp(op, "expand", 6) ||
              !strncmp(op, "pblendm", 7) || !strncmp(op, "blendm", 6))) {
    return vector_select(a, op, d, s, v[2]);
  }
  for (int k = 0; k < n; ++k) {
    if (v[k].mask || v[k].zero || v[k].broadcast || v[k].rounding || v[k].evex == 2) {
      return as_fail(a, "unsupported ZX vector decorator");
    }
  }
  if (n == 2 + vex && (!strcmp(op, "cvtsi2sd") || !strcmp(op, "cvtsi2ss"))) {
    return scalar_from_int(a, d, vex ? s : d, v[n - 1], op[7] == 'd' ? 64 : 32, vex);
  }
  if (n == 2 && (!strcmp(op, "cvttsd2si") || !strcmp(op, "cvttss2si") ||
                 !strcmp(op, "cvtsd2si") || !strcmp(op, "cvtss2si"))) {
    int chop = op[3] == 't';
    return scalar_to_int(a, d, s, op[4 + chop] == 'd' ? 64 : 32, chop);
  }
  if (n == 2 && (!strcmp(op, "ucomisd") || !strcmp(op, "ucomiss") ||
                 !strcmp(op, "comisd") || !strcmp(op, "comiss"))) {
    return scalar_compare(a, d, s, op[strlen(op) - 1] == 'd' ? 64 : 32);
  }
  if (n == 2 && !strncmp(op, "cvt", 3)) {
    return vector_convert(a, op, d, s, vex);
  }
  if (n == 2 && (d.kind == MEM || s.kind == MEM) &&
      (!strcmp(op, "movss") || !strcmp(op, "movsd") || !strcmp(op, "movd") ||
       !strcmp(op, "movq"))) {
    int bits = !strcmp(op, "movss") || !strcmp(op, "movd") ? 32 : 64;
    int store = d.kind == MEM;
    Operand reg = store ? s : d;
    if (!vector_register(reg) ||
        !vector_memory(a, store ? d : s, bits, 0, "z", vector_base(reg), store)) {
      return 0;
    }
    /* Narrow loads zero the rest of the XMM register. Legacy encodings
     * preserve the upper YMM/ZMM words, VEX encodings clear them. */
    return store || reg.kind == MM ||
           (lower_emit(a, "z[%d]=0;\n", vector_base(d) + 1) &&
            vector_clear_upper(a, d, vex));
  }
  if (n == 2 &&
      (!strcmp(op, "movaps") || !strcmp(op, "movapd") || !strcmp(op, "movdqa") ||
       !strcmp(op, "movdqa32") || !strcmp(op, "movdqa64") || !strcmp(op, "movntdq") ||
       !strcmp(op, "movntdqa") || !strcmp(op, "movntpd") || !strcmp(op, "movntps"))) {
    return vector_move(a, d, s, vex, 1);
  }
  if (*op == 'k') {
    return lower_mask(a, op, v, n);
  }
  if (d.kind == KREG || s.kind == KREG) {
    return vector_mask(a, op, v, n);
  }
  if (n == 2 &&
      ((!strcmp(op, "movq") && (d.kind == MM || s.kind == MM)) ||
       !strcmp(op, "movups") || !strcmp(op, "movupd") || !strcmp(op, "movdqu") ||
       !strcmp(op, "movdqu8") || !strcmp(op, "movdqu16") || !strcmp(op, "movdqu32") ||
       !strcmp(op, "movdqu64"))) {
    return vector_move(a, d, s, vex, 0);
  }
  Operand left = vex ? s : d, right = v[1 + vex];
  int w;
  const char *expr = vector_binary(op, &w);
  if (!expr &&
      (!strncmp(op, "add", 3) || !strncmp(op, "sub", 3) || !strncmp(op, "mul", 3) ||
       !strncmp(op, "div", 3) || !strncmp(op, "min", 3) || !strncmp(op, "max", 3) ||
       !strncmp(op, "sqrt", 4) || *op == 'f')) {
    const char *end = op + strlen(op) - 2;
    if (!strcmp(end, "ss") || !strcmp(end, "sd") || !strcmp(end, "ps") ||
        !strcmp(end, "pd")) {
      if (*end == 's' && (n == 2 || n == 3) && v[n - 1].kind == MEM && d.kind == XMM &&
          d.width == 128) {
        /* Only the low scalar is consumed. Borrow a word outside the live
         * inputs and restore it after the common FP and merge logic. */
        Operand args[3] = {d, s, v[2]};
        Operand temp = {.kind = XMM, .width = 128};
        while (temp.reg == d.reg || (n == 3 && temp.reg == s.reg)) {
          ++temp.reg;
        }
        args[n - 1] = temp;
        int base = vector_base(temp);
        return lower_emit(a, "{Word saved=z[%d];", base) &&
               vector_memory(a, v[n - 1], end[1] == 's' ? 32 : 64, 0, "z", base, 0) &&
               vector_float(a, op, args, n, vex) &&
               lower_emit(a, "z[%d]=saved;}\n", base);
      }
      return vector_float(a, op, v, n, vex);
    }
  }
  if (!expr) {
    return vector_lanes(a, op, v, n, vex);
  }
  int memory = right.kind == MEM;
  if (n != 2 + vex || !vector_register(d) || left.kind != d.kind ||
      left.width != d.width ||
      (!memory && (right.kind != d.kind || right.width != d.width))) {
    return as_fail(a, "unsupported ZX vector operation");
  }
  /* Snapshot a memory source before modifying any destination word. Legacy
   * packed SSE operations require alignment, unlike their VEX forms. */
  if (memory && !vector_memory(a, right, d.width, !vex && d.kind == XMM, "B", 0, 0)) {
    return 0;
  }
  return lower_emit(a,
                    "m=~0ULL>>%d;h=1ULL<<%d;for(i=0;i<%d;++i){u=z[%d+i];v=%s[%d+i];t=0;"
                    "for(j=0;"
                    "j<64;j+=%d){x=(u>>j)&m;y=(v>>j)&m;t|=((%s)&m)<<j;}z[%d+i]=t;}\n",
                    64 - w, w - 1, d.width / 64, vector_base(left), memory ? "B" : "z",
                    memory ? 0 : vector_base(right), w, expr, vector_base(d)) &&
         vector_clear_upper(a, d, vex);
}
