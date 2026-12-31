/* Standalone emitter test. Use the module's parser, encoder, checked memory
 * and scalar bit conversions without changing the production dispatcher. */
#include "../ziran_asm.c"
#include "../portable_x87.inc"

static int instruction(Assembler *a, char *line) {
  char *op = as_strip(line);
  char *args = op + strcspn(op, " \t");
  if (*args) {
    *args++ = 0;
  }
  char *parts[2];
  int n = as_fields(as_strip(args), parts, 2);
  Operand v[2] = {as_empty(), as_empty()};
  if (n < 0 || *op != 'f') {
    return 0;
  }
  for (int i = 0; i < n; ++i) {
    if ((!x87_nasm_register(parts[i], &v[i]) && !as_operand(a, parts[i], &v[i], 0)) ||
        v[i].symbol || (v[i].kind == MEM && (v[i].base != 4 || v[i].index >= 0))) {
      return 0;
    }
  }
  unsigned char bytes[16];
  int disp, imm;
  return encode_x86(64, 1, op, v[0], v[1], as_empty(), as_empty(), bytes, &disp,
                    &imm) &&
         lower_x87(a, op, v, n);
}

int main(void) {
  Portable p = {.memory = 1, .stack = 1};
  Assembler a = {.mode = 64, .intel = 1, .nasm = 1, .portable = &p};
  uint64_t base[ASM_SECTIONS + 1] = {0};
  if (!lower_memory_prelude(&a, base)) {
    return 2;
  }
  size_t prelude = p.code.len;
  char line[256];
  while (fgets(line, sizeof line, stdin)) {
    if (!instruction(&a, line)) {
      fprintf(stderr, "%s\n", a.reason ? a.reason : "invalid x87 operand");
      free(p.code.data);
      return 1;
    }
  }
  puts("#include <stdio.h>\ntypedef unsigned long long Word;");
  puts(vector_fp_helpers);
  /* Input and output occupy the top 32 bytes of the guest stack. */
  fwrite(p.code.data, 1, prelude, stdout);
  puts("int main(void){static Word stack[4096];Word r4=32736,x,ma;unsigned i;");
  puts(x87_locals);
  puts("for(i=0;i<32;++i)mem_access(stack,r4+i,1,1,getchar());");
  puts(p.code.data + prelude);
  puts("if(fn)return "
       "3;for(i=0;i<32;++i)putchar((int)mem_access(stack,r4+i,1,0,0));return 0;}");
  free(p.code.data);
  return 0;
}
