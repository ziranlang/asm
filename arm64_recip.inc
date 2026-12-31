#define A64_RECIP_CODE(...) #__VA_ARGS__ "\n"
// clang-format off
static const char a64_estimate_code[] =
#include "arm_fp_estimate.inc"
/* FRSQRTS computes (3-a*b)/2 with one rounding. Halve a normal
 * multiplicand exactly before forming the product, avoiding intermediate
 * overflow. For two tiny operands only the sign of the residual matters. */
A64_RECIP_CODE(
static Word a64_step(Word a,Word b,unsigned w,int root){
  Word sign=1ULL<<(w-1),inf=a64_inf(w),unit=1ULL<<a64_frac(w);
  Word c=a64_bits(root?1.5:2.0,w),x,y,r;
  double p,q,t;
  a=a64_input(a,w)^sign;b=a64_input(b,w);
  x=a&~sign;y=b&~sign;
  if(x>inf||y>inf)return a64_result(a,b,c,0,w,5);
  if(!x||!y)return c;
  if(x==inf||y==inf)return inf|((a^b)&sign);
  if(root){
    if(x>=2*unit)a-=unit;
    else if(y>=2*unit)b-=unit;
    else return a64_direct(c,w,((a^b)&sign)?-1:1);
  }
  p=a64_value(a,w);q=a64_value(b,w);t=a64_value(c,w);
  r=real_bits(fma(p,q,t),64);
  if(w<64){
    /* Round an inexact binary64 intermediate to odd so narrowing cannot
     * misinterpret a nearly halfway result as an exact tie. */
    if(!(r&1)){
      int diff=a64_residual(real_bits(p,64),real_bits(q,64),real_bits(t,64),r,64);
      if(diff)r+=r>>63?-diff:diff;
    }
    r=a64_bits(real_value(r,64),w);
  }
  return a64_result(a,b,c,r,w,5);
}
);
// clang-format on
#undef A64_RECIP_CODE

static int a64_recip(a64_unit *u, const char *op, char **v, int n) {
  size_t len = strcspn(op, ".");
  char name[8];
  if (len != 6 && len != 7) {
    return -1;
  }
  for (size_t i = 0; i < len; i++) {
    name[i] = (char)tolower((unsigned char)op[i]);
  }
  name[len] = 0;
  int step = a64_is(name, "frecps frsqrts");
  if (!step && !a64_is(name, "frecpe frsqrte urecpe ursqrte")) {
    return -1;
  }
  const char *shape = op + len;
  int integer = name[0] == 'u', root = name[2] == 's';
  a64_vec d = a64_fp_operand(v[0], shape);
  a64_vec x = a64_fp_operand(v[1], shape);
  if (n != 2 + step || !a64_same(d, x) || (*shape && d.count == 1) ||
      (integer ? d.bits != 32 || d.count == 1 : d.bits < 16 || d.bits > 64)) {
    return 0;
  }
  if (step) {
    a64_vec y = a64_fp_operand(v[2], shape);
    if (!a64_same(d, y)) {
      return 0;
    }
    a64_read_vec(u, x, "A");
    a64_read_vec(u, y, "B");
    a64_emit(u, "for(i=0;i<%d;i++)R[i]=a64_step(A[i],B[i],%d,%d);", d.count, d.bits,
             root);
    return a64_write_vec(u, d);
  }
  a64_read_vec(u, x, "A");
  a64_emit(u, "for(i=0;i<%d;i++)R[i]=a64_estimate(A[i],%d,%d,%d);", d.count, d.bits,
           root, integer);
  return a64_write_vec(u, d);
}
