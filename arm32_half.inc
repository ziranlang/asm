#include "arm_fp_half.inc"

/* ARM alternative half precision uses exponent 31 for finite values. In the
 * upper binades convert at half magnitude, then restore the exponent. AHP
 * overflow saturates with IOC instead of the IEEE overflow/inexact pair. */
#define A32_HALF_CODE(...) #__VA_ARGS__ "\n"
// clang-format off
static const char a32_half_code[] = A32_HALF_CODE(
static Word a32_half_convert(Word a,unsigned w,unsigned d){
  if(a64_fpcr&0x4000000U){
    if(w==16){
      if((a&31744)==31744){
        Word bits=((a&32768)<<16)|0x47800000U|((a&1023)<<13);
        return d==32?bits:real_bits(real_value(bits,32),64);
      }
    }else{
      Word mag=a&((1ULL<<(w-1))-1),sign=(a>>(w-16))&32768;
      Word unit=1ULL<<a64_frac(w),upper=w==32?0x47800000U:0x40f0000000000000ULL;
      if(mag>=upper+unit){
        a64_fpsr|=1;
        return mag>a64_inf(w)?sign:sign|32767;
      }
      if(mag>=upper-unit){
        unsigned saved=a64_fpsr;
        Word r=a64_half_precision(a-unit,w,16);
        if((r&32767)==31744){a64_fpsr=saved|1;return sign|32767;}
        return r+1024;
      }
    }
  }
  return a64_half_precision(a,w,d);
}
);
// clang-format on
#undef A32_HALF_CODE

/* The last target directive in this assembly unit selects the FPU. */
static int a32_half_double_enabled(a32_state *s) {
  for (int i = s->index - 1; i >= 0 && s->lines[i].file == s->lines[s->index].file;
       i--) {
    a32_line *l = &s->lines[i];
    if (!l->op || l->count != 1) {
      continue;
    }
    const char *name = l->arg[0];
    if (!strcmp(l->op, ".fpu")) {
      return a32_in("fp-armv8 neon-fp-armv8 crypto-neon-fp-armv8", name);
    }
    if (!strcmp(l->op, ".arch")) {
      return a32_in("armv8-a armv8.1-a armv8.2-a armv8.3-a armv8.4-a armv8.5-a "
                    "armv8.6-a armv8.7-a armv8.8-a armv8.9-a armv8-r",
                    name);
    }
    if (!strcmp(l->op, ".cpu")) {
      return a32_in("cortex-a32 cortex-a35 cortex-a53 cortex-a55 cortex-a57 cortex-a72 "
                    "cortex-a73 cortex-a75 cortex-a76 cortex-a77 cortex-a78 cortex-r52",
                    name);
    }
  }
  return 0;
}

static int a32_half(a32_state *s, const char *op, const char *type, a32_vec d,
                    a32_vec src) {
  int wide = a32_in("f16.f64 f64.f16", type) ? 64 : 32;
  int narrow = a32_in("f16.f32 f16.f64", type);
  if ((!narrow && !a32_in("f32.f16 f64.f16", type)) ||
      (wide == 64 && (!strcmp(op, "vcvt") || !a32_half_double_enabled(s))) ||
      s->lines[s->index].close || s->lines[s->index].write) {
    return 0;
  }
  int w = narrow ? wide : 16;
  if (!strcmp(op, "vcvt")) {
    if (src.size != 4 * w || d.size != 4 * (48 - w) || !a32_vread(s, src, "A", w)) {
      return 0;
    }
    /* Advanced SIMD uses standard FPSCR controls except for AHP. */
    A32_OUT("a64_fpcr=(fpscr&0x4000000U)|0x3000000U;a64_fpsr=0;"
            "for(vi=0;vi<4;vi++)R[vi]=a32_half_convert(A[vi],%d,%d);fpscr|=a64_fpsr;",
            w, 48 - w);
    return a32_vwrite(s, d, 48 - w);
  }
  if (d.size != (narrow ? 32 : wide) || src.size != (narrow ? wide : 32) ||
      !a32_vread(s, src, "A", src.size)) {
    return 0;
  }
  int shift = !strcmp(op, "vcvtt") ? 16 : 0;
  A32_OUT("a64_fpcr=(unsigned)fpscr;a64_fpsr=0;");
  if (narrow) {
    if (!a32_vread(s, d, "D", 32)) {
      return 0;
    }
    A32_OUT("R[0]=(D[0]&%uu)|(a32_half_convert(A[0],%d,16)<<%d);",
            shift ? 65535u : 0xffff0000u, wide, shift);
  } else {
    A32_OUT("R[0]=a32_half_convert((A[0]>>%d)&65535,16,%d);", shift, wide);
  }
  A32_OUT("fpscr|=a64_fpsr;");
  return a32_vwrite(s, d, d.size);
}

/* Full FP16 Advanced SIMD conversions use standard rounding controls and
 * IEEE half values even when VFP alternative half precision is selected. */
static int a32_half_integer(a32_state *s, a32_vec d, a32_vec src, const char *type,
                            const char *rounding, unsigned scale) {
  const a32_line *line = &s->lines[s->index];
  if (line->close || line->write || d.size != src.size ||
      (d.size != 64 && d.size != 128) || !(a32_fpscr_mask(s) & 0x80000u) ||
      !a32_vread(s, src, "A", 16)) {
    return 0;
  }
  int floating = *type == 'f';
  int sign = (floating ? type[4] : type[0]) == 's';
  A32_OUT("a64_fpcr=fpscr&0x80000U;a64_fpsr=0;for(vi=0;vi<%d;vi++){", d.size / 16);
  if (floating) {
    A32_OUT("vp=(double)((int)(A[vi]^%d)-%d)/%u.0;"
            "R[vi]=a64_half_precision(real_bits(vp,64),64,16);"
            "if(a64_flush(16)&&(R[vi]&32767)&&(R[vi]&32767)<1024){"
            "R[vi]&=32768;a64_fpsr|=8;}",
            sign << 15, sign << 15, 1u << scale);
  } else {
    int low = sign ? -32768 : 0, high = low + 65535;
    A32_OUT("vp=a64_value(a64_input(A[vi],16),16)*%u.0;vq=%s;"
            "if(vp!=vp){a64_fpsr|=1;R[vi]=0;}"
            "else if(vq<%d.0){a64_fpsr|=1;R[vi]=%d;}"
            "else if(vq>%d.0){a64_fpsr|=1;R[vi]=%d;}"
            "else{if(vq!=vp)a64_fpsr|=16;R[vi]=(int)vq;}",
            1u << scale, rounding, low, low, high, high);
  }
  A32_OUT("}fpscr|=a64_fpsr;");
  return a32_vwrite(s, d, 16);
}
