/* Exercise the assembler's own data model, including its ELF serialization. */
#include "../ziran_asm.c"

int main(void) {
  GasBuffer source = {0};
  char chunk[8192], error[384] = {0};
  size_t n;
  while ((n = fread(chunk, 1, sizeof chunk, stdin))) {
    if (!gas_append(&source, chunk, n)) {
      return 1;
    }
  }
  unsigned char *bytes = NULL;
  size_t size = 0;
  int ok = !ferror(stdin) && as_assemble(source.data, source.len, &bytes, &size, error,
                                         sizeof error, 0, NULL, 1, NULL, NULL);
  if (ok) {
    ok = fwrite(bytes, 1, size, stdout) == size;
  } else {
    fprintf(stderr, "%s\n", error);
  }
  free(bytes);
  free(source.data);
  return !ok;
}
