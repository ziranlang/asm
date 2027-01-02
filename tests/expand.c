/* cc -std=c99 -Wall -Wextra -Werror tests/expand.c -o "$TMPDIR/test-expand" */
#include "../expand.inc"
#include <assert.h>

static void expect(const char *input, const char *expected) {
  char error[128];
  char *actual = asm_expand(input, strlen(input), 0, error, sizeof error);
  if (!actual || strcmp(actual, expected)) {
    fprintf(stderr, "input:\n%s\nexpected:\n%s\ngot:\n%s\n", input, expected,
            actual ? actual : error);
    abort();
  }
  assert(!error[0]);
  free(actual);
}

static void invalid(const char *input) {
  char error[12];
  assert(!asm_expand(input, strlen(input), 0, error, sizeof error));
  assert(error[0] && memchr(error, 0, sizeof error));
}

static void expression(const char *input, int64_t expected) {
  int64_t value;
  assert(asm_eval(input, &value) && value == expected);
}

int main(void) {
  expression(" -40 + 4 * (16 - 3) ", 12);
  expression("1 + 2 << 3", 17);
  expression("((9))", 9);
  expression("2<>3", -1);
  expression("2!=3", -1);
  expression("2!3", -2);
  expression("2<=2", -1);
  expression("3>3", 0);
  expression("2==2 || 0", 1);
  expression("4 + 1 | 4", 9);
  expression("0xffffffffffffffff", -1);
  expression("0", 0);
  expression("010 + 0x10", 24);
  expression("9223372036854775807", INT64_MAX);
  expression("-9223372036854775808", INT64_MIN);
  expression("9999999999999999999 - 9999999999999999998", 1);
  expression("18446744073709551615 + 2", 1);
  expression("10000000000000000000 >> 1", INT64_C(5000000000000000000));
  expression("(7 >= 3) & 16", 16);
  expression("!0 && (3 < 5)", 1);
  expression("'A' + 1", 66);
  int64_t value;
  assert(!asm_eval("(1+2", &value));
  assert(!asm_eval("1/0", &value));
  assert(!asm_eval("1)", &value));
  assert(!asm_eval("1=", &value));
  assert(!asm_eval("1<", &value));
  assert(!asm_eval("1f", &value));
  assert(!asm_eval("08", &value));
  assert(!asm_eval("99999999999999999999 + 1", &value));
  assert(!asm_eval("18446744073709551616", &value));

  expect("", "");
  expect("// comment\n# comment\n/* multi\nline */\n", "");
  expect(
      ".Lx: .ascii \";//#/* */\\n\\\\\"; .set len, . - .Lx\n"
      "mov $len, %eax; cmp al, ';' # comment\n.byte '#', ',' // rest\n",
      ".Lx:\n.ascii \";//#/* */\\n\\\\\"\nmov $11, %eax\ncmp al, 59\n.byte 35, 44\n");
  expect(
      ".macro key text, pad=8\n.Lkey\\@:\n.ascii \"\\text\"\n"
      ".if (.-.Lkey\\@) < \\pad\n.zero \\pad-(.-.Lkey\\@)\n.endif\n.endm\n"
      "key if\nkey else,4\n.purgem key\n.macro key x\ncall \\x\\()_fn\n.endm\nkey done",
      ".Lkey0:\n.ascii \"if\"\n.zero 8-(2)\n.Lkey1:\n.ascii \"else\"\ncall done_fn\n");
  expect(".set .Lbyte_A,65\n.set .Lbyte_B,66\n.macro scan reg, rest:vararg\n"
         ".ifnb \\rest\n.irp event,\\rest\ncmp \\reg, .Lbyte_\\event\n.endr\n"
         ".else\nret\n.endif\n.endm\nscan al,A,B\nscan cl\n",
         "cmp al, 65\ncmp al, 66\nret\n");
  expect(".set i,0\n.macro invert width\n.set acc,0\n.set t,i\n.rept \\width\n"
         ".set acc,(acc<<1)|(t&1)\n.set t,t>>1\n.endr\n.endm\n.rept 4\ninvert 2\n"
         ".if acc<1\n.byte 10\n.elseif acc<3\n.byte acc\n.else\n.byte 11\n.endif\n"
         ".set i,i+1\n.endr",
         ".byte 10\n.byte 2\n.byte 1\n.byte 11\n");
  expect(".if 0;.if missing;bad;.endif;.else;nop;.endif;.rept 0;bogus;.endr", "nop\n");
  expect(".macro load addr\nmov eax, \\addr\n.endm\nload [rsp + 8]\n",
         "mov eax, [rsp + 8]\n");
  expect(".size f, .-f\n.org .Lbase+12\n.byte i",
         ".size f, .-f\n.org .Lbase+12\n.byte i\n");
  const char raw[] = {'r', 'e', 't'};
  char *out = asm_expand(raw, sizeof raw, 0, NULL, 0);
  assert(out && !strcmp(out, "ret\n"));
  free(out);
  assert(!asm_expand("a\0b", 3, 0, NULL, 0));
  invalid("/* open");
  invalid(".ascii \"open");
  invalid(".set A,1/0");
  invalid(".if missing\n.endif");
  invalid(".if 1\n.else\n.else\n.endif");
  invalid(".if 0");
  invalid(".endif");
  invalid(".macro a\n.endr");
  invalid(".macro a\n.endm\n.macro a\n.endm");
  invalid(".macro loop\nloop\n.endm\nloop");
  invalid(".rept -1\n.endr");
  invalid(".rept 1000001\n.endr");
  invalid(".irp x,a,b\n");
  return 0;
}
