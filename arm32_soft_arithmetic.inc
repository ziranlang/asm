/* Reuse the portable C99 float helpers for ordinary values. Handle exceptional
 * operands as bits because armel libgcc selects NaN signs and payloads before
 * arithmetic, independently of the host and the guest VFP control register. */
static int a32_soft_arithmetic(a32_state *s, const char *name) {
  int flags = *name == 'c';
  int w = name[flags] == 'd' ? 64 : 32;
  const char *op = name + flags + 1;
  A32_OUT("%s", w == 64 ? "x=r0|(r1<<32);y=r2|(r3<<32);" : "x=r0;y=r1;");
  if (!strcmp(op, "neg")) {
    A32_OUT("t=x^(1ULL<<%d);", w - 1);
    return 1;
  }
  if (strstr(op, "cmp")) {
    A32_OUT("{double a=real_value(x,%d),b=real_value(y,%d);", w, w);
    if (flags) {
      /* CMP result,#0 followed by CMNMI result,#0. Unordered acts as greater. */
      A32_OUT("n=a%sb;z=a==b;c=!n;v=0;", *op == 'r' ? ">" : "<");
    } else if (!strcmp(op, "cmpun")) {
      A32_OUT("t=a!=a||b!=b;");
    } else {
      const char *test = op + 3;
      const char *relation = !strcmp(test, "eq")   ? "=="
                             : !strcmp(test, "lt") ? "<"
                             : !strcmp(test, "le") ? "<="
                             : !strcmp(test, "gt") ? ">"
                                                   : ">=";
      A32_OUT("t=a%sb;", relation);
    }
    A32_OUT("}");
    return 1;
  }
  int mul = !strcmp(op, "mul"), div = !strcmp(op, "div");
  A32_OUT("{Word sign=1ULL<<%d,inf=%s,quiet=1ULL<<%d;", w - 1,
          w == 64 ? "0x7ff0000000000000ULL" : "0x7f800000U", w == 64 ? 51 : 22);
  if (!strcmp(op, "sub")) {
    A32_OUT("y^=sign;");
  } else if (!strcmp(op, "rsub")) {
    A32_OUT("x^=sign;");
  }
  A32_OUT("h=x&(sign-1);k=y&(sign-1);");
  if (!mul && !div) {
    A32_OUT("if(h>=inf)t=h==inf&&(x==y||k<inf)?x:x|quiet;else "
            "if(k>=inf)t=k==inf?y:y|quiet;");
  } else {
    if (div) {
      /* For two exceptional exponents the single routine selects the
       * denominator after an infinite numerator, the double picks x. */
      A32_OUT("if(h>=inf&&k>=inf)t=%s|quiet;else ", w == 64 ? "x" : "(h>inf?x:y)");
    }
    A32_OUT("if(h>inf)t=x|quiet;else if(k>inf)t=y|quiet;");
    if (mul) {
      A32_OUT("else if((h==inf&&!k)||(k==inf&&!h))t=(h?x:y)|quiet;");
    } else {
      A32_OUT("else if(!h&&!k)t=x|inf|quiet;else if(!k)t=((x^y)&sign)|inf;");
    }
  }
  A32_OUT("else {x=real_bits(real_value(x,%d)%sreal_value(y,%d),64);", w,
          mul   ? "*"
          : div ? "/"
                : "+",
          w);
  if (w == 32) {
    /* Narrow through the same overflow boundary as __aeabi_d2f. */
    if (!a32_soft_convert(s, "d2f")) {
      return 0;
    }
  } else {
    A32_OUT("t=x;");
  }
  A32_OUT("}}");
  return 1;
}
