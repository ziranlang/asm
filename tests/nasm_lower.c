#include "../ziran_asm.h"
#include <assert.h>
#include <stdlib.h>
#include <string.h>

static const char *read_include(void *context, const char *from, const char *name,
                                const char **path, size_t *length) {
  int *reads = context;
  ++*reads;
  const char *text;
  if (!strcmp(name, "macro.inc")) {
    assert(!strcmp(from, "main.asm"));
    *path = "include/macro.inc";
    text = "%include 'value.inc'\n%macro answer 0\nmov eax, VALUE\n%endmacro";
  } else if (!strcmp(name, "value.inc")) {
    assert(!strcmp(from, "include/macro.inc"));
    *path = "include/value.inc";
    text = "%define VALUE 42";
  } else {
    return NULL;
  }
  *length = strlen(text);
  return text;
}

int main(void) {
  int reads = 0;
  ZiranAsmIncludes includes = {&reads, "main.asm", read_include};
  const char *source = "%define HEADER 'macro.inc'\n%include HEADER\n"
                       "%if 0\n%include 'unused'\n%endif\n"
                       "section .text\nglobal main\nmain: answer\nret\n";
  char *program, *reference, error[256];
  assert(ziran_asm_lower_file(source, strlen(source), 1, &includes, &program, error,
                              sizeof error));
  assert(reads == 2);
  const char *plain = "section .text\nglobal main\nmain: mov eax, 42\nret\n";
  assert(
      ziran_asm_lower_x86_64(plain, strlen(plain), 1, &reference, error, sizeof error));
  assert(!strcmp(program, reference));
  free(reference);
  free(program);
  assert(!ziran_asm_lower_x86_64(source, strlen(source), 1, &program, error,
                                 sizeof error));
  assert(!program && strstr(error, "macro.inc"));
  const char *mac = "default rel\n%include 'missing.inc'\n";
  assert(!ziran_asm_lower_file(mac, strlen(mac), 1, &includes, &program, error,
                               sizeof error));
  assert(!program && strstr(error, "missing.inc"));
  return 0;
}
