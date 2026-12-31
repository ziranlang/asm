/* ARM EABI base PCS. The dispatcher packs r0:r1 in x and returns t. These
 * software routines neither consult nor modify the hardware FPSCR. */
static int a32_soft_convert(a32_state *s, const char *name) {
  if (a32_in("i2f ui2f i2d ui2d", name)) {
    /* All 32-bit integers are exact in binary64. Ignore the unused r1. */
    A32_OUT("t=real_bits((double)(%s)x,%d);", *name == 'u' ? "unsigned" : "int",
            strchr(name, 'f') ? 32 : 64);
  } else if (a32_in("l2f ul2f l2d ul2d", name)) {
    /* Align the magnitude to bit 63. Round once from all discarded bits,
     * including when a binary64 intermediate would lose a binary32 tie. */
    int single = strchr(name, 'f') != NULL;
    int frac = single ? 23 : 52, bias = single ? 127 : 1023;
    A32_OUT("h=%s;if(h)x=0ULL-x;t=0;if(x){k=%d;while(!(x>>63)){x<<=1;k--;}"
            "y=x<<%d;t=x>>%d;if(y>0x8000000000000000ULL||"
            "(y==0x8000000000000000ULL&&(t&1)))t++;"
            "t=(h<<%d)|((k<<%d)+t);}",
            *name == 'u' ? "0" : "x>>63", bias + 62, frac + 1, 63 - frac,
            single ? 31 : 63, frac);
  } else if (a32_in("f2iz f2uiz d2iz d2uiz", name)) {
    A32_OUT("{double a=real_value(x,%d);", *name == 'f' ? 32 : 64);
    if (strchr(name, 'u')) {
      A32_OUT("t=!(a>0)?0:a>=4294967296.0?4294967295u:(unsigned)a;}");
    } else {
      A32_OUT("t=a!=a?0:a>=2147483648.0?2147483647u:"
              "a<=-2147483648.0?2147483648u:(unsigned)(int)a;}");
    }
  } else if (a32_in("f2lz f2ulz d2lz d2ulz", name)) {
    /* armel libgcc truncates an unsigned magnitude before applying the
     * sign. Clamp at 2^64, even for signed results, and map NaNs to zero. */
    int single = *name == 'f';
    int frac = single ? 23 : 52, bias = single ? 127 : 1023;
    A32_OUT("h=(x>>%d)&1;k=(x>>%d)&%d;y=x&((1ULL<<%d)-1);"
            "if(%sk<%d||(k==%d&&y))t=0;else{"
            "if(k>=%d)t=~0ULL;else t=((y|(1ULL<<%d))<<%d)>>(%d-k);"
            "if(h)t=0ULL-t;}",
            single ? 31 : 63, frac, 2 * bias + 1, frac, strchr(name, 'u') ? "h||" : "",
            bias, 2 * bias + 1, bias + 64, frac, 63 - frac, bias + 63);
  } else if (!strcmp(name, "f2d")) {
    /* Widening retains the sign and payload and quiets signaling NaNs. */
    A32_OUT("x&=4294967295u;t=(x&0x7fffffffU)>0x7f800000U?"
            "((x>>31)<<63)|0x7ff8000000000000ULL|((x&0x7fffffU)<<29):"
            "real_bits(real_value(x,32),64);");
  } else if (!strcmp(name, "d2f")) {
    /* Classify before casting so no finite value outside binary32 range
     * reaches a C float cast. The halfway overflow tie rounds to infinity. */
    A32_OUT("y=x&0x7fffffffffffffffULL;h=(x>>63)<<31;"
            "if(y>0x7ff0000000000000ULL)t=0x7fc00000U;"
            "else if(y>=0x47effffff0000000ULL)t=h|0x7f800000U;"
            "else if(y>0x47efffffe0000000ULL)t=h|0x7f7fffffU;"
            "else t=real_bits(real_value(x,64),32);");
  } else {
    return 0;
  }
  return 1;
}
