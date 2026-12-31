#include "arm_fp_half.inc"

/* ARM alternative half precision uses exponent 31 for finite values. In the
 * upper binades convert at half magnitude, then restore the exponent. AHP
 * overflow saturates with IOC instead of the IEEE overflow/inexact pair. */
#define A32_HALF_CODE(...) #__VA_ARGS__ "\n"
// clang-format off
static const char a32_half_code[] = A32_HALF_CODE(
static Word a32_half_convert(Word a,unsigned w){
  if(a64_fpcr&0x4000000U){
    if(w==16){
      if((a&31744)==31744)return ((a&32768)<<16)|0x47800000U|((a&1023)<<13);
    }else{
      Word mag=a&0x7fffffffU,sign=(a>>16)&32768;
      if(mag>=0x48000000U){
        a64_fpsr|=1;
        return mag>0x7f800000U?sign:sign|32767;
      }
      if(mag>=0x47000000U){
        unsigned saved=a64_fpsr;
        Word r=a64_half_precision(a-0x800000U,32,16);
        if((r&32767)==31744){a64_fpsr=saved|1;return sign|32767;}
        return r+1024;
      }
    }
  }
  return a64_half_precision(a,w,48-w);
}
);
// clang-format on
#undef A32_HALF_CODE

static int a32_half(a32_state *s, const char *op, const char *type, a32_vec d,
                    a32_vec src) {
  int narrow = !strcmp(type, "f16.f32");
  if (!narrow && strcmp(type, "f32.f16")) {
    return 0;
  }
  int w = narrow ? 32 : 16;
  if (!strcmp(op, "vcvt")) {
    if (src.size != 4 * w || d.size != 4 * (48 - w) || !a32_vread(s, src, "A", w)) {
      return 0;
    }
    /* Advanced SIMD uses standard FPSCR controls except for AHP. */
    A32_OUT("a64_fpcr=(fpscr&0x4000000U)|0x3000000U;a64_fpsr=0;"
            "for(vi=0;vi<4;vi++)R[vi]=a32_half_convert(A[vi],%d);fpscr|=a64_fpsr;",
            w);
    return a32_vwrite(s, d, 48 - w);
  }
  if (d.size != 32 || src.size != 32 || !a32_vread(s, src, "A", 32)) {
    return 0;
  }
  int shift = !strcmp(op, "vcvtt") ? 16 : 0;
  A32_OUT("a64_fpcr=(unsigned)fpscr;a64_fpsr=0;");
  if (narrow) {
    if (!a32_vread(s, d, "D", 32)) {
      return 0;
    }
    A32_OUT("R[0]=(D[0]&%uu)|(a32_half_convert(A[0],32)<<%d);",
            shift ? 65535u : 0xffff0000u, shift);
  } else {
    A32_OUT("R[0]=a32_half_convert((A[0]>>%d)&65535,16);", shift);
  }
  A32_OUT("fpscr|=a64_fpsr;");
  return a32_vwrite(s, d, 32);
}
