#include "arm_fp_half.inc"
// clang-format off
/* Single and double fixed-point results stay normal for all nonzero inputs.
 * Half needs the original integer guard and sticky bits through gradual
 * underflow, including a scale of 64. Round once after applying the scale. */
static const char a64_fp_scaled_code[] = A64_FP_CODE(
static Word a64_fixed(Word a,unsigned bits,int is_signed,unsigned w,int scale){
  Word sign=0,guard=0,sticky=0;
  int e=25-scale,tiny;
  unsigned m=a64_mode();
  if(w!=16){
    Word r=a64_from_int(a,bits,is_signed,w);
    return r?r-((Word)scale<<a64_frac(w)):0;
  }
  a&=~0ULL>>(64-bits);
  if(!a)return 0;
  if(is_signed&&(a>>(bits-1))){sign=32768;a=(0-a)&(~0ULL>>(64-bits));}
  while(a<1024){a<<=1;e--;}
  while(a>=2048){sticky|=guard;guard=a&1;a>>=1;e++;}
  tiny=e<1;
  if(tiny&&a64_flush(16)){a64_fpsr|=8;return sign;}
  while(e<1){sticky|=guard;guard=a&1;a>>=1;e++;}
  if(guard||sticky){
    a64_fpsr|=tiny?24:16;
    if(m?m==(sign?2:1):guard&&(sticky||(a&1)))a++;
  }
  if(e>=31||(e==30&&a==2048)){
    a64_fpsr|=20;
    return sign|((!m||m==(sign?2:1))?31744:31743);
  }
  return sign|(((Word)(e-1)<<10)+a);
}
)
/* Widen without quieting NaNs. The fused operation arbitrates between
 * signalling operands and the accumulator before applying DN. */
A64_FP_CODE(
static Word a64_long_operand(Word a){
  a=a64_input(a,16);
  if((a&31744)==31744)return ((a&32768)<<16)|0x7f800000ULL|((a&1023)<<13);
  return real_bits(a64_value(a,16),32);
}
);
// clang-format on
