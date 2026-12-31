/* Exercise the assembler's own data model, including its ELF serialization. */
#include "../ziran_asm.c"
#ifndef ZIRAN_NASM_DATA_INCLUDED
#include "../nasm_data.inc"
#endif

int main(void) {
  GasBuffer source = {0};
  char chunk[8192], error[384] = {0};
  size_t n;
  while ((n = fread(chunk, 1, sizeof chunk, stdin))) {
    if (!gas_append(&source, chunk, n)) {
      return 1;
    }
  }
  char *lines;
  if (!ziran_nasm_expand(source.data, source.len, &lines, error, sizeof error)) {
    fprintf(stderr, "%s\n", error);
    free(source.data);
    return 1;
  }
  free(source.data);
  Assembler a = {0};
  a.nasm = a.intel = 1;
  a.mode = 64;
  a.section = as_section(&a, ".text", 6, 1);
  int ok = a.section != 0;
  for (char *p = lines; ok && *p;) {
    char *next = strchr(p, '\n');
    if (next) {
      *next++ = 0;
    }
    char original[150];
    snprintf(original, sizeof original, "%.145s", p);
    ok = nasm_data_statement(&a, p);
    if (!ok) {
      fprintf(stderr, "%s: %s\n", a.reason ? a.reason : "bad declaration", original);
    }
    if (!next) {
      break;
    }
    p = next;
  }
  if (ok) {
    ok = nasm_data_finish(&a) && as_finish(&a);
    if (!ok) {
      fprintf(stderr, "%s\n", a.reason ? a.reason : "invalid fixup");
    }
  }
  unsigned char *bytes = NULL;
  size_t size = 0;
  ziran_elf_object model = {a.sections, a.count, a.symbols, a.nsym,
                            a.relocs,   a.nrel,  0};
  if (ok) {
    ok = ziran_elf_write(&model, &bytes, &size, error, sizeof error) &&
         fwrite(bytes, 1, size, stdout) == size;
    if (!ok) {
      fprintf(stderr, "%s\n", error);
    }
  }
  free(bytes);
  for (unsigned i = 0; i < a.count; ++i) {
    free((void *)a.sections[i].name);
    free((void *)a.sections[i].data);
  }
  for (size_t i = 0; i < a.nsym; ++i) {
    free((void *)a.symbols[i].name);
  }
  free(a.symbols);
  free(a.relocs);
  free(lines);
  return !ok;
}
