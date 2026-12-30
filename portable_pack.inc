/* Clamp a two's-complement value using unsigned magnitudes. Narrow VPMOVUS
 * takes an unsigned input, while PACKUS takes a signed input. */
static const char vector_pack_helpers[] =
    "static Word narrow(Word x,unsigned w,unsigned o,unsigned mode){"
    "Word h=1ULL<<(w-1),limit=(1ULL<<o)-1;"
    "if(mode==0)return x;if(mode==1)return x>limit?limit:x;"
    "if(mode==2)return (x&h)?0:x>limit?limit:x;"
    "limit>>=1;if(x&h){x=(x^h)-h;return 0ULL-x>limit+1?limit+1:x;}return "
    "x>limit?limit:x;}\n"
    "static Word count_lane(Word x,unsigned w,unsigned leading){unsigned k=0;"
    "if(leading){while(k<w&&!(x&(1ULL<<(w-k-1))))++k;}else{while(x){x&=x-1;++k;}}"
    "return k;}\n";

static int vector_narrow(Assembler *a, Operand d, Operand s, const char *op) {
  size_t n = strlen(op);
  int w = vector_bits(op[n - 2]), out = vector_bits(op[n - 1]);
  int mode = op[4] == 'u' ? 1 : op[4] == 's' ? 3 : 0;
  if (!w || !out || out >= w || s.kind != XMM || d.kind != XMM) {
    return as_fail(a, "unsupported narrowing operation");
  }
  return vector_read(a, "A", s, w) &&
         lower_emit(a, "for(i=0;i<%d;++i)R[i]=i<%d?narrow(A[i],%d,%d,%d):0;",
                    d.width / out, s.width / w, w, out, mode) &&
         vector_result(a, d, 1, out, d.width);
}

static int vector_pack(Assembler *a, const char *op, Operand d, Operand left,
                       Operand right, int vex) {
  int out = op[7] == 'b' ? 8 : 16, w = 2 * out, half = (d.width == 64 ? 64 : 128) / w;
  return vector_read(a, "A", left, w) && vector_read(a, "B", right, w) &&
         lower_emit(a,
                    "l=%d;for(i=0;i<%d;++i){j=i%%(2*l);b=i/"
                    "(2*l)*l;R[i]=narrow(j<l?A[b+j]:B[b+j-l],%d,%d,%d);}",
                    half, d.width / out, w, out, op[4] == 'u' ? 2 : 3) &&
         vector_result(a, d, vex, out, d.width);
}
