/* Standalone adapter test. No native object bytes are loaded or executed.
 * An optional symbol file supplies the layout preceding a real Voyager pool.
 * With no file the assembler computes the entire fixture layout itself. */
#include "../ziran_asm.c"
#include "../nasm_literal_tables.inc"

static int prefix_layout(Assembler *a, FILE *file) {
  unsigned offset;
  char name[256];
  if (fscanf(file, "%u %255s", &offset, name) != 2 || !offset || offset > ASM_LIMIT ||
      !as_label(a, name, 1) || !as_emit(a, NULL, offset, 0)) {
    return 0;
  }
  a->portable->text_end = offset;
  a->portable->terminal = 1;
  unsigned value;
  char kind;
  while (fscanf(file, " %c %u %255s", &kind, &value, name) == 3) {
    unsigned id = as_symbol(a, name);
    if (!id || value >= offset) {
      return 0;
    }
    if (kind == 'T') {
      a->symbols[id - 1].section = 1;
      a->symbols[id - 1].value = value;
    } else if (kind != 'R' || !as_fix(a, id, 0, value, 0)) {
      return 0;
    }
  }
  return feof(file);
}

static int check(Assembler *a, char *lines) {
  NasmLiteralCursor cursor = {0};
  uint64_t base[ASM_SECTIONS + 1] = {0};
  for (char *p = lines; *p;) {
    char *next = strchr(p, '\n');
    if (next) {
      *next++ = 0;
    }
    if (!nasm_literal_statement(a, &cursor, base, p, next)) {
      return 0;
    }
    if (!next) {
      break;
    }
    p = next;
  }
  if (!nasm_literal_finish(a, base)) {
    return 0;
  }
  for (size_t i = 0; i < a->nsym; ++i) {
    ziran_elf_symbol s = a->symbols[i];
    if (!s.section || s.section > a->count) {
      return as_fail(a, "unresolved test symbol");
    }
    if (s.section == 1 || base[s.section]) {
      uint64_t addr;
      if (!lower_symbol_address(a, base, s, &addr)) {
        return 0;
      }
      printf("%s %llu ", s.name, (unsigned long long)(addr - lower_text_address(0)));
      if (base[s.section]) {
        ziran_elf_section sec = a->sections[s.section - 1];
        if (s.type != 1 || sec.flags != 2 || !sec.data) {
          return 0;
        }
        for (size_t j = 0; j < sec.size; ++j) {
          printf("%02x", ((const unsigned char *)sec.data)[j]);
        }
      }
      putchar('\n');
    }
  }
  return 1;
}

int main(int argc, char **argv) {
  Assembler a = {0};
  Portable portable = {0};
  a.portable = &portable;
  a.mode = 64;
  a.intel = a.nasm = 1;
  a.section = as_section(&a, ".text", 6, 16);
  int ok = a.section != 0;
  if (argc == 2) {
    FILE *file = fopen(argv[1], "r");
    if (!file || !prefix_layout(&a, file)) {
      return 2;
    }
    fclose(file);
  }
  GasBuffer input = {0};
  char chunk[4096], *lines = NULL, error[256] = {0};
  size_t n;
  while ((n = fread(chunk, 1, sizeof chunk, stdin))) {
    if (!gas_append(&input, chunk, n)) {
      return 2;
    }
  }
  ok = ok && !ferror(stdin) &&
       ziran_nasm_expand(input.data, input.len, &lines, error, sizeof error) &&
       check(&a, lines);
  if (!ok) {
    fprintf(stderr, "%s\n", a.reason ? a.reason : *error ? error : "invalid fixture");
  }
  for (unsigned i = 0; i < a.count; ++i) {
    free((void *)a.sections[i].name);
    free((void *)a.sections[i].data);
  }
  for (size_t i = 0; i < a.nsym; ++i) {
    free((void *)a.symbols[i].name);
  }
  free(a.symbols);
  free(a.relocs);
  free(portable.code.data);
  free(input.data);
  free(lines);
  return !ok;
}
