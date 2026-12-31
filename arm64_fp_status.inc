/* Generated C99 uses integer checks rather than the host floating-point
 * environment. Default FPCR: nearest-even, gradual underflow, payload NaNs.
 * Keep helper bodies readable while embedding them in the lowered program. */
#define A64_FP_CODE(...) #__VA_ARGS__ "\n"
// clang-format off
static const char a64_fp_exact_code[] = A64_FP_CODE(
static unsigned a64_frac(unsigned w){return w==16?10:w==32?23:52;}
static unsigned a64_flush(unsigned w){return a64_fpcr&(w==16?0x80000U:0x1000000U);}
static Word a64_inf(unsigned w) {
  return w==16 ? 0x7c00ULL : w==32 ? 0x7f800000ULL : 0x7ff0000000000000ULL;
}
static Word a64_input(Word a,unsigned w) {
  Word sign=1ULL<<(w-1),mag=a&(sign-1);
  if(a64_flush(w)&&mag&&mag<(1ULL<<a64_frac(w))){
    if(w!=16)a64_fpsr|=128;return a&sign;
  }
  return (a&sign)|mag;
}
static int a64_nan(Word a,unsigned w) {
  Word mag=a&((1ULL<<(w-1))-1);
  if(mag<=a64_inf(w))return 0;
  return (mag&(1ULL<<(a64_frac(w)-1)))?1:2;
}
static Word a64_sig(Word x,unsigned w) {
  Word hidden=1ULL<<a64_frac(w);
  return (x&(hidden-1))|((x&a64_inf(w))?hidden:0);
}
static int a64_power(Word x,unsigned w) {
  int e=(int)((x&a64_inf(w))>>a64_frac(w));
  return (e?e:1)-(w==16?25:w==32?150:1075);
}
static int a64_digit(Word x,int shift) {
  if(shift>=64||shift<=-16)return 0;
  return (int)((shift<0?x<<(-shift):x>>shift)&65535);
}
)
/* Compare a*b+c with r exactly, including subnormal products. A 53x53-bit
 * product fits in two words. Scan signed radix-65536 digits from low to high
 * so discarded nonzero digits survive cancellation in the leading terms. */
A64_FP_CODE(
static int a64_residual(Word a,Word b,Word c,Word r,unsigned w) {
  Word x=a64_sig(a,w),y=a64_sig(b,w),z=a64_sig(c,w),t=a64_sig(r,w);
  Word lo=(Word)(unsigned)x*(unsigned)y;
  Word mid=(x>>32)*(unsigned)y+(y>>32)*(unsigned)x+(lo>>32);
  Word hi=(x>>32)*(y>>32)+(mid>>32);
  int p=a64_power(a,w)+a64_power(b,w),q=a64_power(c,w),s=a64_power(r,w);
  int u=((a^b)>>(w-1))?-1:1,v=(c>>(w-1))?-1:1,h=(r>>(w-1))?1:-1;
  int pos,end,carry=0,sticky=0;
  lo=(unsigned)lo|(mid<<32);
  if(!x||!y)p=z?q:s;
  if(!z)q=p;
  if(!t)s=p;
  pos=p; if(q<pos)pos=q; if(s<pos)pos=s;
  end=p+106; if(q+53>end)end=q+53; if(s+53>end)end=s+53;
  for(;pos<end;pos+=16){
    int digit=carry+u*(a64_digit(lo,pos-p)+a64_digit(hi,pos-p-64))
        +v*a64_digit(z,pos-q)+h*a64_digit(t,pos-s);
    sticky|=digit&65535;
    carry=(digit-(digit&65535))/65536;
  }
  return carry<0?-1:(carry||sticky);
}
);

/* diff compares the exact result with the nearest representable candidate.
 * Consecutive magnitudes differ by one in the IEEE encoding, even at the
 * normal boundary. For an infinite candidate the residual instead compares
 * with the first power of two beyond the finite range (same exponent bits,
 * implicit leading one). Inward rounding below that power raises IXC only. */
static const char a64_fp_round_code[] = A64_FP_CODE(
static unsigned a64_mode(void){return (a64_fpcr>>22)&3;}
static double a64_integral(double x){
  unsigned m=a64_mode();
  return m==1?ceil(x):m==2?floor(x):m==3?trunc(x):rint(x);
}
static Word a64_direct(Word r,unsigned w,int diff){
  Word sign=1ULL<<(w-1),inf=a64_inf(w),t=r&~sign;
  unsigned m=a64_mode();
  int outward=m==((r&sign)?2:1),delta=(r&sign)?-diff:diff;
  if(t==inf){
    a64_fpsr|=16;
    if(!m||outward||delta>=0)a64_fpsr|=4;
    return m&&!outward?r-1:r;
  }
  if(!diff)return r;
  a64_fpsr|=16;
  if(m&&outward&&delta>0){if(t==inf-1)a64_fpsr|=4;return r+1;}
  if(m&&!outward&&delta<0)return r-1;
  return r;
}
)
/* Pack the unsigned magnitude directly, avoiding double rounding of 64-bit
 * integers through double and casts of out-of-range rounded integers. */
A64_FP_CODE(
static Word a64_from_int(Word a,unsigned bits,int is_signed,unsigned w){
  unsigned f=a64_frac(w),e=w==16?15:w==32?127:1023,m=a64_mode();
  Word hidden=1ULL<<f,sign=0,guard=0,sticky=0;
  a&=~0ULL>>(64-bits);
  if(!a)return 0;
  if(is_signed&&(a>>(bits-1))){sign=1ULL<<(w-1);a=0-a;a&=~0ULL>>(64-bits);}
  if(w==16&&a>65504){
    int overflow=m?m==(sign?2:1):a>=65520;
    a64_fpsr|=(overflow||a>=65536)?20:16;
    return sign|(overflow?31744:31743);
  }
  e+=f;
  while(a<hidden){a<<=1;e--;}
  while(a>=2*hidden){sticky|=guard;guard=a&1;a>>=1;e++;}
  if(guard||sticky){
    a64_fpsr|=16;
    if(m?m==(sign?2:1):guard&&(sticky||(a&1)))a++;
  }
  return sign|(((Word)(e-1)<<f)+a);
}
);

/* op 1: sum, 2: product, 3: quotient, 4: root, 5: fused product plus
 * addend, 6: integral rounding, 7: integral rounding with inexact. */
static const char a64_fp_status_code[] = A64_FP_CODE(
static Word a64_result(Word a,Word b,Word c,Word r,unsigned w,unsigned op) {
  Word sign=1ULL<<(w-1),inf=a64_inf(w),quiet=1ULL<<(a64_frac(w)-1);
  Word x=a&~sign,y=b&~sign,z=c&~sign,t=r&~sign;
  int na=a64_nan(a,w),nb=a64_nan(b,w),nc=a64_nan(c,w),diff=0;
  int badmul=(op==2||op==5)&&((!x&&y==inf)||(!y&&x==inf));
  if(na==2||nb==2||nc==2||badmul)a64_fpsr|=1;
  if((a64_fpcr&0x2000000U)&&(na||nb||nc))return inf|quiet;
  if(nc==2)return c|quiet;
  if(na==2)return a|quiet;
  if(nb==2)return b|quiet;
  if(badmul)return inf|quiet;
  if(nc)return c;
  if(na)return a;
  if(nb)return b;
  if((op==1&&x==inf&&y==inf&&a!=b)||
     (op==3&&((!x&&!y)||(x==inf&&y==inf)))||
     (op==4&&x&&(a&sign))||
     (op==5&&(x==inf||y==inf)&&z==inf&&((a^b^c)&sign))){
    a64_fpsr|=1;return inf|quiet;
  }
  if(op==3&&!y){if(x!=inf)a64_fpsr|=2;return inf|((a^b)&sign);}
  if(x==inf||y==inf||z==inf)return r;
  if(op>=6){if(op==7&&a!=r)a64_fpsr|=16;return r;}
  if(op==1)diff=a64_residual(a,w==16?0x3c00ULL:w==32?0x3f800000ULL:0x3ff0000000000000ULL,b,r,w);
  if(op==2||op==5)diff=a64_residual(a,b,c,r,w);
  if(op==3){diff=a64_residual(r,b,0,a,w);if(!(b&sign))diff=-diff;}
  if(op==4)diff=-a64_residual(r,r,0,a,w);
  {
    Word normal=quiet<<1;
    int tiny=t<normal||(t==normal&&((r&sign)?diff>0:diff<0));
    if(a64_flush(w)&&tiny&&(t||diff)){a64_fpsr|=8;return r&sign;}
    if(diff&&tiny)a64_fpsr|=8;
    if(!t&&!diff&&a64_mode()==2&&
       ((op==1&&((a^b)&sign))||(op==5&&((a^b^c)&sign))))return sign;
  }
  return a64_direct(r,w,diff);
}
)
A64_FP_CODE(
static Word a64_precision(Word a,unsigned w) {
  unsigned d=96-w;
  Word sign=1ULL<<(d-1),r,mag;
  a=a64_input(a,w);
  int nan=a64_nan(a,w);
  double input;
  if(nan){
    if(nan==2)a64_fpsr|=1;
    if(a64_fpcr&0x2000000U)return a64_inf(d)|(1ULL<<(d==32?22:51));
    r=w==32?a<<29:a>>29;
    return ((a&(1ULL<<(w-1)))?sign:0)|a64_inf(d)|(r&((1ULL<<(d==32?22:51))-1))|(1ULL<<(d==32?22:51));
  }
  input=real_value(a,w);r=real_bits(input,d);mag=r&~sign;
  if(w==64&&(a64_fpcr&0x1000000U)&&(a&0x7fffffffffffffffULL)&&
     (a&0x7fffffffffffffffULL)<0x3810000000000000ULL){a64_fpsr|=8;return r&sign;}
  if(w==64&&input!=real_value(r,d)){
    double candidate=real_value(r,d);
    if(mag==a64_inf(d))candidate=real_value(((a>>63)<<63)|0x47f0000000000000ULL,64);
    if((a&0x7fffffffffffffffULL)<0x3810000000000000ULL)a64_fpsr|=8;
    return a64_direct(r,d,(input>candidate)-(input<candidate));
  }
  return r;
}
);
#include "arm64_fp_half.inc"
// clang-format on
#undef A64_FP_CODE

/* Normalize the signs of subtract and negated fused forms before testing
 * the exact expression. FNMUL negates the rounded product, including NaNs. */
static void a64_fp_flags(a64_unit *u, const char *op) {
  int kind = a64_is(op, "fadd fsub")                             ? 1
             : a64_is(op, "fmul fnmul")                          ? 2
             : !strcmp(op, "fdiv")                               ? 3
             : !strcmp(op, "fsqrt")                              ? 4
             : a64_is(op, "fmadd fmsub fnmadd fnmsub fmla fmls") ? 5
             : !strcmp(op, "frintx")                             ? 7
             : !strncmp(op, "frint", 5)                          ? 6
                                                                 : 0;
  if (!kind) {
    if (a64_is(op, "fcmeq fcmgt fcmge")) {
      a64_emit(u, "if(a64_nan(a,w)>%d||a64_nan(b,w)>%d)a64_fpsr|=1;",
               !strcmp(op, "fcmeq"), !strcmp(op, "fcmeq"));
    }
    return;
  }
  a64_emit(u, "{Word sign=1ULL<<(w-1);R[i]=a64_result(%s,%s,%s,%s,w,%d)%s;}",
           a64_is(op, "fmsub fnmadd fmls") ? "a^sign" : "a",
           kind == 4 || kind >= 6 ? "0"
           : !strcmp(op, "fsub")  ? "a64_nan(b,w)?b:b^sign"
                                  : "b",
           kind != 5                     ? "0"
           : a64_is(op, "fnmadd fnmsub") ? "D[i]^sign"
                                         : "D[i]",
           !strcmp(op, "fnmul") ? "R[i]^sign" : "R[i]", kind,
           !strcmp(op, "fnmul") ? "^sign" : "");
}
