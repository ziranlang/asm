/* FCVTXN narrows toward zero, then forces an odd significand when any
 * discarded bit was set. Work from the binary64 encoding to avoid rounding
 * once through the host float conversion. FPCR.RMode does not participate. */
#define A64_ROUND_CODE(...) #__VA_ARGS__ "\n"
// clang-format off
static const char a64_narrow_code[] = A64_ROUND_CODE(
static Word a64_odd(Word a){
  Word sign,mag,sig,packed;
  unsigned exp,shift;
  a=a64_input(a,64);
  sign=(a>>32)&0x80000000U;mag=a&0x7fffffffffffffffULL;
  if(!mag||mag>=a64_inf(64))return a64_precision(a,64);
  exp=(unsigned)(mag>>52);
  if(exp>=1151){a64_fpsr|=20;return sign|0x7f7fffffU;}
  if(exp<897&&a64_flush(32)){a64_fpsr|=8;return sign;}
  if(exp<874){a64_fpsr|=24;return sign|1;}
  sig=a64_sig(a,64);
  shift=29+(exp<897?897-exp:0);
  packed=(sig>>shift)+(exp<897?0:((Word)(exp-897)<<23));
  if(sig&((1ULL<<shift)-1)){
    a64_fpsr|=exp<897?24:16;
    packed|=1;
  }
  return sign|packed;
}
/* BF16 shares the binary32 exponent. Round the discarded low half once,
 * preserving the NaN sign and high payload unless default NaNs are enabled. */
static Word a64_bfloat(Word a){
  Word hi,lo;
  unsigned m=a64_mode();
  int nan;
  a=a64_input(a,32);
  hi=a>>16;lo=a&65535;
  nan=a64_nan(a,32);
  if(nan){
    if(nan==2)a64_fpsr|=1;
    return (a64_fpcr&0x2000000U)?0x7fc0:hi|64;
  }
  if(lo){
    a64_fpsr|=(hi&0x7fff)<128?24:16;
    if(m?m==(hi>>15?2:1):lo>32768||(lo==32768&&(hi&1)))hi++;
    if((hi&0x7fff)==0x7f80)a64_fpsr|=4;
  }
  return hi;
}
/* Standard BFDOT rounds each product and each sum to odd, with overflow
 * to infinity. Extended BFDOT rounds the sum of exact products once before
 * adding the accumulator. Neither form updates cumulative exceptions. */
static Word a64_dot_round(double x){
  Word bits=real_bits(x,64);
  if(a64_fpcr&8192)return a64_precision(bits,64);
  if((bits&0x7fffffffffffffffULL)>=0x47f0000000000000ULL&&!a64_nan(bits,64))
    return ((bits>>32)&0x80000000U)|0x7f800000U;
  return a64_odd(bits);
}
static Word a64_dot_sum(double x,double y){
  double sum=x+y,error;
  Word bits;
  if(isfinite(sum)){
    if(sum==0&&a64_mode()==2&&((real_bits(x,64)^real_bits(y,64))>>63))return 0x80000000U;
    /* Preserve a lost low term across the intermediate binary64 rounding. */
    error=fabs(x)>=fabs(y)?(x-sum)+y:(y-sum)+x;
    bits=real_bits(sum,64);
    if(error!=0&&!(bits&1))sum=real_value((error>0)==(sum>0)?bits+1:bits-1,64);
  }
  return a64_dot_round(sum);
}
static Word a64_bfdot(Word d,Word x,Word y,Word u,Word v){
  unsigned control=a64_fpcr,status=a64_fpsr;
  double p,q;
  Word pair,result;
  a64_fpcr=(control&8192)?control|0x2000000U:0x3000000U;
  p=real_value(a64_input(x<<16,32),32)*real_value(a64_input(y<<16,32),32);
  q=real_value(a64_input(u<<16,32),32)*real_value(a64_input(v<<16,32),32);
  if(!(control&8192)){
    p=real_value(a64_dot_round(p),32);
    q=real_value(a64_dot_round(q),32);
  }
  pair=a64_dot_sum(p,q);
  result=a64_dot_sum(real_value(a64_input(d,32),32),real_value(pair,32));
  a64_fpcr=control;a64_fpsr=status;
  return result;
}
/* Test the rounded value against the signed range before raising IXC.
 * Invalid inputs return the signed minimum, including both NaN classes. */
static Word a64_bounded(Word a,unsigned w,unsigned bits,int zero){
  double limit=bits==32?2147483648.0:9223372036854775808.0;
  double x,r;
  a=a64_input(a,w);
  if((a&((1ULL<<(w-1))-1))<a64_inf(w)){
    x=a64_value(a,w);r=zero?trunc(x):a64_integral(x);
    if(r>=-limit&&r<limit){
      if(r!=x)a64_fpsr|=16;
      return a64_bits(r,w);
    }
  }
  a64_fpsr|=1;
  return a64_bits(-limit,w);
}
);
// clang-format on
#undef A64_ROUND_CODE

static int a64_round_form(a64_unit *u, const char *op, char **v, int n) {
  if (n == 3 && a64_is(op, "bfdot bfmmla")) {
    int matrix = !strcmp(op, "bfmmla");
    a64_vec d = a64_shape(v[0]), x = a64_shape(v[1]), y;
    if (d.bits != 32 || d.count < 2 || x.bits != 16 || x.count != 2 * d.count) {
      return 0;
    }
    char *index = strchr(v[2], '[');
    if (matrix && (d.count != 4 || index)) {
      return 0;
    }
    uint64_t lane = 0;
    if (index) {
      char *end = strchr(index + 1, ']');
      if (!end || end[1] || index[1] == '#' || index - v[2] < 5 ||
          (memcmp(index - 3, ".2h", 3) && memcmp(index - 3, ".2H", 3))) {
        return 0;
      }
      *end = index[-3] = 0;
      y = a64_list_register(v[2], ".8h", "");
      if (y.base < 0 || !a64_immediate(u, index + 1, &lane) || lane > 3) {
        return 0;
      }
    } else {
      y = a64_shape(v[2]);
      if (!a64_same(x, y)) {
        return 0;
      }
    }
    a64_read_vec(u, d, "D");
    a64_read_vec(u, x, "A");
    a64_read_vec(u, y, "B");
    if (matrix) {
      /* A holds two rows, B two columns. Accumulate the low pair first,
       * retaining the intermediate FP32 rounding for each output element. */
      a64_emit(u, "for(i=0;i<4;i++){unsigned r=4*(i/2),c=4*(i&1);"
                  "R[i]=a64_bfdot(D[i],A[r],B[c],A[r+1],B[c+1]);"
                  "R[i]=a64_bfdot(R[i],A[r+2],B[c+2],A[r+3],B[c+3]);}");
    } else {
      a64_emit(u, "for(i=0;i<%d;i++){unsigned j=%s%d;"
                  "R[i]=a64_bfdot(D[i],A[2*i],B[j],A[2*i+1],B[j+1]);}",
               d.count, index ? "" : "2*i+", (int)lane * 2);
    }
    return a64_write_vec(u, d);
  }
  if (a64_is(op, "bfcvt bfcvtn bfcvtn2 bfcvtn.4h bfcvtn2.8h")) {
    int scalar = !strcmp(op, "bfcvt"), high = !scalar && op[6] == '2';
    const char *shape = op + strcspn(op, ".");
    a64_vec d = a64_fp_operand(v[0], shape), x = a64_fp_operand(v[1], *shape ? ".4s" : "");
    if (n != 2 || d.base < 0 || x.base < 0 || d.lane >= 0 || x.lane >= 0 ||
        d.bits != 16 || x.bits != 32 || x.count != (scalar ? 1 : 4) ||
        d.count != (scalar ? 1 : high ? 8 : 4)) {
      return 0;
    }
    a64_read_vec(u, x, "A");
    if (high) {
      a64_read_vec(u, d, "R");
    }
    a64_emit(u, "for(i=0;i<%d;i++)R[i+%d]=a64_bfloat(A[i]);", x.count, high ? 4 : 0);
    return a64_write_vec(u, d);
  }
  if (a64_is(op, "fcvtxn fcvtxn2")) {
    int high = op[6] == '2';
    a64_vec d = a64_fp_operand(v[0], ""), x = a64_fp_operand(v[1], "");
    if (n != 2 || d.bits != 32 || x.bits != 64 || d.lane >= 0 || x.lane >= 0 ||
        (high ? d.count != 4 || x.count != 2 : d.count != x.count)) {
      return 0;
    }
    a64_read_vec(u, x, "A");
    if (high) {
      a64_read_vec(u, d, "R");
    }
    a64_emit(u, "for(i=0;i<%d;i++)R[i+%d]=a64_odd(A[i]);", x.count, high ? 2 : 0);
    return a64_write_vec(u, d);
  }
  if (strncmp(op, "frint", 5)) {
    return -1;
  }
  size_t len = strcspn(op, ".");
  if (len == 6 && op[len] == '.') {
    char mode[7];
    memcpy(mode, op, len);
    mode[len] = 0;
    a64_vec d = a64_fp_operand(v[0], op + len), x = a64_fp_operand(v[1], op + len);
    return n == 2 && d.count >= 2 && a64_vec_math(u, mode, d, x, x, d, n);
  }
  if (len != 8) {
    return -1;
  }
  char name[9];
  memcpy(name, op, 8);
  name[8] = 0;
  if (!a64_is(name, "frint32x frint32z frint64x frint64z")) {
    return -1;
  }
  a64_vec d = a64_fp_operand(v[0], op + 8), x = a64_fp_operand(v[1], op + 8);
  if (n != 2 || !a64_same(d, x) || (d.bits != 32 && d.bits != 64) ||
      (op[8] && d.count == 1)) {
    return 0;
  }
  a64_read_vec(u, x, "A");
  a64_emit(u, "for(i=0;i<%d;i++)R[i]=a64_bounded(A[i],%d,%d,%d);", d.count, d.bits,
           op[5] == '3' ? 32 : 64, op[7] == 'z');
  return a64_write_vec(u, d);
}
