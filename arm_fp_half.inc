#ifndef ZIRAN_ARM_FP_HALF_INCLUDED
#define ZIRAN_ARM_FP_HALF_INCLUDED
#define ARM_HALF_CODE(...) #__VA_ARGS__ "\n"
/* Binary16 is stored as raw bits. Widen exactly to binary64, then round
 * directly from binary64 to avoid double rounding via binary32. */
// clang-format off
static const char a64_fp_half_code[] = ARM_HALF_CODE(
static double a64_value(Word a,unsigned w){
  Word sign,frac;
  unsigned e;
  if(w!=16)return real_value(a,w);
  sign=(a&32768)<<48;frac=a&1023;e=(unsigned)(a>>10)&31;
  if(e==31)e=2047;
  else if(e)e+=1008;
  else if(frac){
    e=1009;
    while(frac<1024){frac<<=1;e--;}
    frac-=1024;
  }
  return real_value(sign|((Word)e<<52)|(frac<<42),64);
}
static Word a64_bits(double value,unsigned w){
  Word a,sign,sig,low,mid,r;
  unsigned e,shift;
  if(w!=16)return real_bits(value,w);
  a=real_bits(value,64);sign=(a>>48)&32768;e=(unsigned)(a>>52)&2047;
  if(e<998)return sign;
  if(e>1038)return sign|31744;
  sig=a64_sig(a,64);shift=e<1009?1051-e:42;
  low=sig&((1ULL<<shift)-1);mid=1ULL<<(shift-1);
  r=(sig>>shift)+(e<1009?0:((e-1009)<<10));
  if(low>mid||(low==mid&&(r&1)))r++;
  return sign|r;
}
)
/* FCVT ignores FZ16 on both the half source and the half destination.
 * FZ still applies to a single or double source. Preserve the high payload
 * bits without passing a signalling NaN through host floating arithmetic. */
ARM_HALF_CODE(
static Word a64_half_precision(Word a,unsigned w,unsigned d){
  Word sign=1ULL<<(d-1),r,payload,quiet=1ULL<<(a64_frac(d)-1);
  int nan;
  double input,candidate;
  a=w==16?a&65535:a64_input(a,w);
  nan=a64_nan(a,w);
  if(nan){
    if(nan==2)a64_fpsr|=1;
    if(a64_fpcr&0x2000000U)return a64_inf(d)|quiet;
    payload=a&((1ULL<<a64_frac(w))-1);
    payload=w==16?payload<<(a64_frac(d)-10):payload>>(a64_frac(w)-10);
    return ((a>>(w-1))?sign:0)|a64_inf(d)|quiet|payload;
  }
  input=a64_value(a,w);r=a64_bits(input,d);
  if(w==16)return r;
  candidate=a64_value(r,d);
  if(input==candidate)return r;
  if((r&32767)==31744)candidate=(r&sign)?-65536.0:65536.0;
  if(input<0.00006103515625&&input>-0.00006103515625)a64_fpsr|=8;
  return a64_direct(r,d,(input>candidate)-(input<candidate));
}
);
// clang-format on
#undef ARM_HALF_CODE
#endif
