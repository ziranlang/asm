#include "arm_fp_status.inc"

/* Use the shared exact residual to choose the directed neighbour and update
 * exceptions. For a binary32 fused operation, round the binary64 intermediate
 * to odd so that an addend below half an ulp still breaks a binary32 tie. */
#define A32_VFP_CODE(...) #__VA_ARGS__ "\n"
// clang-format off
static const char a32_vfp_code[] =
#include "arm_fp_estimate.inc"
A32_VFP_CODE(
static Word a32_calc(Word a,Word b,Word c,unsigned w,unsigned op){
  double x,y,z,r;
  a=a64_input(a,w);b=a64_input(b,w);c=a64_input(c,w);
  x=real_value(a,w);y=real_value(b,w);z=real_value(c,w);
  if(op==1)r=x+y;
  else if(op==2)r=x*y;
  else if(op==3)r=x/y;
  else if(op==4)r=sqrt(x);
  else if(w==64)r=fma(x,y,z);
  else{
    double product=x*y,error;
    Word bits;
    r=product+z;
    if(isfinite(r)){
      error=fabs(product)>=fabs(z)?(product-r)+z:(z-r)+product;
      bits=real_bits(r,64);
      if(error!=0&&!(bits&1))r=real_value((error>0)==(r>0)?bits+1:bits-1,64);
    }
  }
  return a64_result(a,b,c,real_bits(r,w),w,op);
}
);
// clang-format on
#undef A32_VFP_CODE

static int a32_vfp(a32_state *s, const char *op, char **a, int count, int w) {
  a32_vec d = a32_vreg(a[0]), b = a32_vreg(a[1]);
  int root = !strcmp(op, "vsqrt"), fused = op[1] == 'f';
  int mac = a32_in("vmla vmls vnmla vnmls", op);
  int kind = root                      ? 4
             : fused                   ? 5
             : !strcmp(op, "vdiv")     ? 3
             : a32_in("vadd vsub", op) ? 1
                                       : 2;
  if (count != 3 - root || d.size != w || b.size != w || !a32_vread(s, b, "A", w)) {
    return 0;
  }
  if (!root) {
    a32_vec c = a32_vreg(a[2]);
    if (c.size != w || !a32_vread(s, c, "B", w)) {
      return 0;
    }
  }
  if ((mac || fused) && !a32_vread(s, d, "D", w)) {
    return 0;
  }
  A32_OUT("a64_fpcr=(unsigned)fpscr;a64_fpsr=0;va=A[0];vb=%s;", root ? "0" : "B[0]");
  if (!strcmp(op, "vsub")) {
    A32_OUT("if(!a64_nan(vb,%d))vb^=1ULL<<%d;", w, w - 1);
  }
  if (a32_in("vfms vfnma", op)) {
    A32_OUT("va^=1ULL<<%d;", w - 1);
  }
  if (a32_in("vfnma vfnms vnmla vnmls", op)) {
    A32_OUT("D[0]^=1ULL<<%d;", w - 1);
  }
  A32_OUT("R[0]=a32_calc(va,vb,%s,%d,%d);", fused ? "D[0]" : "0", w, kind);
  if (a32_in("vnmul vmls vnmla", op)) {
    A32_OUT("R[0]^=1ULL<<%d;", w - 1);
  }
  if (mac) {
    /* VMLA rounds twice. Both the product and sum contribute sticky flags. */
    A32_OUT("R[0]=a32_calc(D[0],R[0],0,%d,1);", w);
  }
  A32_OUT("fpscr|=a64_fpsr;");
  return a32_vwrite(s, d, w);
}

/* The immediate VFP form encodes just one S or D register. Its low 16 or
 * 32 bits hold the fixed-point value. Floating results use nearest-even and
 * integer results truncate, independently of the FPSCR rounding mode. */
static int a32_fixed(a32_state *s, a32_vec d, a32_vec src, const char *to,
                     const char *from, unsigned scale) {
  int floating = *to == 'f';
  const char *fp = floating ? to : from, *fixed = floating ? from : to;
  int w = !strcmp(fp, "f64") ? 64 : 32;
  unsigned bits = fixed[1] == '1' ? 16 : 32;
  if (!a32_in("f32 f64", fp) || !a32_in("s16 u16 s32 u32", fixed) || scale > bits ||
      (bits == 32 && !scale) || d.size != w || src.size != w || d.base != src.base ||
      d.half != src.half || !a32_vread(s, d, "A", w)) {
    return 0;
  }
  long long span = 1LL << bits, bias = *fixed == 's' ? span / 2 : 0;
  if (floating) {
    A32_OUT("vp=(double)((long long)((A[0]&%lldULL)^%lldULL)-%lldLL)/%llu.0;", span - 1,
            bias, bias, 1ULL << scale);
    if (w == 32) {
      A32_OUT("vi=0;");
      if (!a32_pack_single(s, 0)) {
        return 0;
      }
    } else {
      A32_OUT("R[0]=real_bits(vp,64);");
    }
  } else {
    A32_OUT("a64_fpcr=(unsigned)fpscr;a64_fpsr=0;"
            "vp=real_value(a64_input(A[0],%d),%d)*%llu.0;fpscr|=a64_fpsr;"
            "vq=trunc(vp);if(vp!=vp){fpscr|=1;R[0]=0;}"
            "else if(vq<%lld.0){fpscr|=1;R[0]=%lldLL;}"
            "else if(vq>%lld.0){fpscr|=1;R[0]=%lldLL;}"
            "else{if(vq!=vp)fpscr|=16;R[0]=(long long)vq;}",
            w, w, 1ULL << scale, -bias, -bias, span - bias - 1, span - bias - 1);
  }
  return a32_vwrite(s, d, w);
}
