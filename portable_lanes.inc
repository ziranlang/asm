/* Unpack into scratch lanes before a permutation so aliases never see a
 * partially updated register. All shifts operate on unsigned 64-bit values. */
static const char vector_helpers[] =
    "typedef unsigned long long Word;static Word K[8],z[264],A[64],B[64],D[64],R[64];\n"
    "static void read_lanes(Word *p,unsigned base,unsigned w,unsigned size){"
    "unsigned k;for(k=0;k<size;k+=w)p[k/w]=(z[base+k/64]>>(k&63))&(~0ULL>>(64-w));}\n"
    "static void write_lanes(unsigned base,unsigned w,unsigned size){"
    "unsigned k;for(k=0;k<size;k+=64)z[base+k/64]=0;"
    "for(k=0;k<size;k+=w)z[base+k/64]|=(R[k/w]&(~0ULL>>(64-w)))<<(k&63);}\n";

static int vector_read(Assembler *a, const char *name, Operand r, int w) {
  return vector_register(r) &&
         lower_emit(a, "read_lanes(%s,%d,%d,%d);", name, vector_base(r), w, r.width);
}

static int vector_result(Assembler *a, Operand d, int vex, int bits, int size) {
  return lower_emit(a, "write_lanes(%d,%d,%d);\n", vector_base(d), bits, size) &&
         vector_clear_upper(a, d, vex);
}

#include "portable_pack.inc"
#include "portable_shuffle.inc"

static int vector_lanes(Assembler *a, const char *op, Operand *v, int n, int vex) {
  Operand d = v[0], s = v[1];
  if (!vector_register(d) || n < 2) {
    return as_fail(a, "expected a vector destination");
  }
  int imm = v[n - 1].kind == IMM;
  if (imm && v[n - 1].symbol) {
    return as_fail(a, "expected constant vector control");
  }
  int count = n - imm;
  for (int k = 1; k < count; k++) {
    if (!vector_register(v[k]) &&
        !(v[k].kind == MEM && k == 1 + vex && !strcmp(op, "pshufb"))) {
      return as_fail(a, "expected vector register input");
    }
  }
  int control = imm ? (unsigned char)v[n - 1].value : 0;
  Operand left = count == 2 && !vex ? d : s, right = v[count - 1];
  size_t len = strlen(op);
  int w = vector_bits(op[len - 1]), out = w, size = d.width,
      block = d.width == 64 ? 64 : 128;
  const char *expr = NULL;
  if (!strncmp(op, "packss", 6) || !strncmp(op, "packus", 6)) {
    return vector_pack(a, op, d, left, right, vex);
  }
  if (!strncmp(op, "pmov", 4) && strncmp(op, "pmovsx", 6) && strncmp(op, "pmovzx", 6)) {
    return vector_narrow(a, d, s, op);
  }
  if (!strcmp(op, "alignd") || !strcmp(op, "alignq")) {
    expr = "i+(c&(N-1))<N?B[i+(c&(N-1))]:A[i+(c&(N-1))-N]";
  } else if (!strcmp(op, "pternlogd") || !strcmp(op, "pternlogq")) {
    return vector_read(a, "A", left, w) && vector_read(a, "B", right, w) &&
           vector_read(a, "D", d, w) &&
           lower_emit(a,
                      "c=%d;for(i=0;i<%d;++i){t=0;for(j=0;j<%d;++j){b=((D[i]>>j)&1)*4+("
                      "(A[i]>>j)&1)*2+((B[i]>>j)&1);t|=((Word)((c>>b)&1))<<j;}R[i]=t;}",
                      control, size / w, w) &&
           vector_result(a, d, 1, w, size);
  } else if (!strncmp(op, "popcnt", 6) || !strncmp(op, "plzcnt", 6)) {
    left = s;
    expr = op[1] == 'l' ? "count_lane(x,w,1)" : "count_lane(x,w,0)";
  } else if (!strncmp(op, "pshld", 5) || !strncmp(op, "pshrd", 5)) {
    if (imm) {
      expr = op[3] == 'l' ? "(c&(w-1))?(x<<(c&(w-1)))|(y>>((-c)&(w-1))):x"
                          : "(c&(w-1))?(x>>(c&(w-1)))|(y<<((-c)&(w-1))):x";
    } else {
      expr = op[3] == 'l' ? "(y&(w-1))?(D[i]<<(y&(w-1)))|(x>>((-y)&(w-1))):D[i]"
                          : "(y&(w-1))?(D[i]>>(y&(w-1)))|(x<<((-y)&(w-1))):D[i]";
    }
  } else if (!strcmp(op, "pmuludq") || !strcmp(op, "pmuldq")) {
    w = 32;
    out = 64;
    expr = op[4] == 'u' ? "A[i*2]*B[i*2]" : "((A[i*2]^h)-h)*((B[i*2]^h)-h)";
  } else if (!strcmp(op, "pmulhrsw")) {
    expr = "((((x^h)-h)*((y^h)-h))+16384)>>15";
  } else if (!strcmp(op, "pmaddwd")) {
    w = 16;
    out = 32;
    expr = "((A[2*i]^h)-h)*((B[2*i]^h)-h)+((A[2*i+1]^h)-h)*((B[2*i+1]^h)-h)";
  } else if (!strcmp(op, "pmaddubsw")) {
    w = 8;
    out = 16;
    expr = "narrow(A[2*i]*((B[2*i]^h)-h)+A[2*i+1]*((B[2*i+1]^h)-h),64,16,3)";
  } else if (!strncmp(op, "phadd", 5) || !strncmp(op, "phsub", 5)) {
    if (len != 6 && strcmp(op, "phaddsw") && strcmp(op, "phsubsw")) {
      return as_fail(a, "unsupported horizontal operation");
    }
    if (!vector_read(a, "A", left, w) || !vector_read(a, "B", right, w)) {
      return 0;
    }
    return lower_emit(a,
                      "l=%d;for(i=0;i<%d;++i){j=i%%l;b=i-j+2*(j%%(l/2));x=j<l/"
                      "2?A[b]:B[b];y=j<l/2?A[b+1]:B[b+1];R[i]=%s;}",
                      block / w, size / w,
                      len == 6       ? (op[2] == 'a' ? "x+y" : "x-y")
                      : op[2] == 'a' ? "narrow((x^32768)+(y^32768)-65536,64,16,3)"
                                     : "narrow((x^32768)-(y^32768),64,16,3)") &&
           vector_result(a, d, vex, w, size);
  } else if (!strcmp(op, "psadbw")) {
    if (!vector_read(a, "A", left, 8) || !vector_read(a, "B", right, 8)) {
      return 0;
    }
    return lower_emit(a,
                      "for(i=0;i<%d;++i){t=0;for(j=8*i;j<8*i+8;++j)t+=A[j]>B[j]?A[j]-B["
                      "j]:B[j]-A[j];R[i]=t;}",
                      size / 64) &&
           vector_result(a, d, vex, 64, size);
  } else if (!strncmp(op, "broadcast", 9)) {
    w = out = op[9] == 's' && op[10] == 's' ? 32 : 64;
    if (len == 11) {
      expr = "A[0]";
    } else if (len == 14) {
      w = out = op[10] == '3' ? 32 : 64;
      expr = op[13] == '2' ? "A[i%2]" : op[13] == '4' ? "A[i%4]" : "A[i%8]";
    }
  } else if (!strncmp(op, "insertf", 7) || !strncmp(op, "inserti", 7) ||
             !strncmp(op, "extractf", 8) || !strncmp(op, "extracti", 8)) {
    if (!imm) {
      return as_fail(a, "expected lane selector");
    }
    int insert = *op == 'i', small = (insert ? right.width : d.width) / 64;
    int offset = control % ((insert ? d.width : s.width) / (64 * small)) * small;
    if (!vector_read(a, "A", s, 64) || !vector_read(a, "B", right, 64)) {
      return 0;
    }
    return (insert
                ? lower_emit(a, "for(i=0;i<%d;++i)R[i]=(i>=%d&&i<%d)?B[i-%d]:A[i];",
                             size / 64, offset, offset + small, offset)
                : lower_emit(a, "for(i=0;i<%d;++i)R[i]=A[i+%d];", size / 64, offset)) &&
           vector_result(a, d, vex, 64, size);
  } else if (!strncmp(op, "psll", 4) || !strncmp(op, "psrl", 4) ||
             !strncmp(op, "psra", 4) || !strncmp(op, "prol", 4) ||
             !strncmp(op, "pror", 4)) {
    int rotate = op[1] == 'r', variable = op[4] == 'v';
    if (!strcmp(op, "pslldq") || !strcmp(op, "psrldq")) {
      left = vex ? s : d;
      w = out = 8;
      expr = op[2] == 'l' ? "j<c?0:A[i-c]" : "j+c>=l?0:A[i+c]";
    } else {
      if (imm) {
        left = vex ? s : d;
      }
      if (!imm && !variable && !lower_emit(a, "u=z[%d];", vector_base(right))) {
        return 0;
      }
      if (!lower_emit(a, "c=%d;", control)) {
        return 0;
      }
      if (rotate) {
        expr = op[3] == 'l' ? "(x<<(u&(w-1)))|(x>>((-u)&(w-1)))"
                            : "(x>>(u&(w-1)))|(x<<((-u)&(w-1)))";
      } else if (op[2] == 'l') {
        expr = "u>=w?0:x<<u";
      } else if (op[3] == 'a') {
        expr = "u>=w?((x&h)?m:0):((x&h)?~((m^x)>>u):x>>u)";
      } else {
        expr = "u>=w?0:x>>u";
      }
    }
  } else if (!strncmp(op, "pabs", 4)) {
    left = s;
    expr = "x&h?0ULL-x:x";
  } else if (!strncmp(op, "punpck", 6) || !strncmp(op, "unpck", 5)) {
    const char *p = op + (*op == 'p' ? 6 : 5);
    w = out = p[1] == 'p' ? (p[2] == 's' ? 32 : 64) : vector_bits(p[1]);
    expr = *p == 'h' ? "(i&1)?B[b+l/2+j/2]:A[b+l/2+j/2]" : "(i&1)?B[b+j/2]:A[b+j/2]";
  } else if (!strncmp(op, "pmovsx", 6) || !strncmp(op, "pmovzx", 6)) {
    w = vector_bits(op[6]);
    left = s;
    expr = op[4] == 's' ? "(x^h)-h" : "x";
  } else if (!strncmp(op, "pbroadcast", 10)) {
    left = s;
    expr = "A[0]";
  } else if (!strcmp(op, "movsldup") || !strcmp(op, "movshdup") ||
             !strcmp(op, "movddup")) {
    w = out = op[3] == 's' ? 32 : 64;
    left = s;
    expr = op[4] == 'h' ? "A[i|1]" : "A[i&~1u]";
  } else if (!strcmp(op, "pshufb")) {
    expr = "y&128?0:A[b+(y&(l-1))]";
  } else if (!strcmp(op, "pshufd") || !strcmp(op, "pshufw") || !strcmp(op, "pshuflw") ||
             !strcmp(op, "pshufhw")) {
    left = s;
    expr = op[5] == 'h'   ? "j<4?x:A[b+4+((c>>(2*(j-4)))&3)]"
           : op[5] == 'l' ? "j>=4?x:A[b+((c>>(2*j))&3)]"
                          : "A[b+((c>>(2*j))&3)]";
  } else if (!strcmp(op, "shufps") || !strcmp(op, "shufpd")) {
    w = out = op[5] == 's' ? 32 : 64;
    expr = w == 32 ? "j<2?A[b+((c>>(2*j))&3)]:B[b+((c>>(2*j))&3)]"
                   : "j?B[b+((c>>i)&1)]:A[b+((c>>i)&1)]";
  } else if (!strcmp(op, "palignr")) {
    w = out = 8;
    expr = "j+c<l?B[b+j+c]:j+c<2*l?A[b+j+c-l]:0";
  } else if (!strcmp(op, "pblendw") || !strcmp(op, "pblendd") ||
             !strcmp(op, "blendps") || !strcmp(op, "blendpd")) {
    if (*op == 'b') {
      w = out = op[6] == 's' ? 32 : 64;
    }
    expr = "(c>>(i&7))&1?y:x";
  } else if (!strcmp(op, "permilps") || !strcmp(op, "permilpd")) {
    w = out = op[7] == 's' ? 32 : 64;
    expr = imm ? (w == 32 ? "A[b+((c>>(2*j))&3)]" : "A[b+((c>>i)&1)]")
               : (w == 32 ? "A[b+(y&3)]" : "A[b+((y>>1)&1)]");
  } else if (!strcmp(op, "permd") || !strcmp(op, "permq") || !strcmp(op, "permps") ||
             !strcmp(op, "permpd") || !strcmp(op, "permb") || !strcmp(op, "permw")) {
    if (len == 6) {
      w = out = op[5] == 's' ? 32 : 64;
    }
    expr = imm ? "A[(i&~3u)+((c>>(2*(i&3)))&3)]" : "B[x&(N-1)]";
  } else if (!strncmp(op, "permi2", 6) || !strncmp(op, "permt2", 6)) {
    if (len == 8) {
      w = out = op[7] == 's' ? 32 : 64;
    }
    expr = op[4] == 'i' ? "D[i]&N?B[D[i]&(N-1)]:A[D[i]&(N-1)]"
                        : "x&N?B[x&(N-1)]:D[x&(N-1)]";
  }
  if (!expr || !w || !out) {
    return as_fail(a, "unsupported ZX vector operation");
  }
  int shift = !strncmp(op, "psll", 4) || !strncmp(op, "psrl", 4) ||
              !strncmp(op, "psra", 4) || !strncmp(op, "prol", 4) ||
              !strncmp(op, "pror", 4);
  if (!vector_read(a, "A", left, w) || !vector_lane_source(a, right, d, w, vex) ||
      !vector_read(a, "D", d, out)) {
    return 0;
  }
  return lower_emit(a,
                    "w=%d;c=%d;N=%d;l=%d;m=~0ULL>>(64-w);h=1ULL<<(w-1);for(i=0;i<N;++i)"
                    "{j=i%%l;b=i-j;x=A[i];y=B[i];%sR[i]=%s;}\n",
                    w, control, size / out, block / w,
                    shift ? (imm            ? "u=c;"
                             : op[4] == 'v' ? "u=y;"
                                            : "")
                          : "",
                    expr) &&
         vector_result(a, d, vex, out, size);
}
