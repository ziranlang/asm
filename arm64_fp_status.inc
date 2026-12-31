#include "arm_fp_status.inc"
#define A64_FP_CODE(...) #__VA_ARGS__ "\n"
#include "arm64_fp_half.inc"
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
