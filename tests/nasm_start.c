/* Standalone driver for the three production emitter hooks. */
#include <stdarg.h>
#include <stdio.h>

typedef FILE Assembler;
static int lower_emit(Assembler *out, const char *format, ...) {
  char line[512];
  va_list args;
  va_start(args, format);
  int n = vsnprintf(line, sizeof line, format, args);
  va_end(args);
  return n >= 0 && (size_t)n < sizeof line && fputs(line, out) >= 0;
}
#include "../portable_start.inc"

int main(void) {
  if (!lower_start_prelude(stdout)) {
    return 1;
  }
  puts("#include <stdio.h>\n#include <string.h>\n"
       "static unsigned long long stack[4096];\n"
       "static void inspect(unsigned long long sp,int argc,char **argv);\n"
       "int main(int argc,char **argv){unsigned long long r4;");
  if (!lower_start_init(stdout)) {
    return 1;
  }
  puts("if(argc==2&&!strcmp(argv[1],\"--bad-ret\")){r4-=8;stack[r4>>3]=1;goto done;}\n"
       "inspect(r4,argc,argv);++entry_depth;r4-=8;stack[r4>>3]=1;done:;\n");
  if (!lower_start_return(stdout)) {
    return 1;
  }
  puts("if(entry_depth||stack[r4>>3]!=1){return 2;}return 0;}");
  return ferror(stdout) != 0;
}
