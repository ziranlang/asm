#include <assert.h>
#include "../coff.inc"

static void emit(const char *path, const ziran_elf_object *o) {
  unsigned char *bytes;
  size_t size;
  char error[100];
  if (!as_coff_write(o, &bytes, &size, error, sizeof error)) {
    fprintf(stderr, "%s\n", error);
    exit(1);
  }
  FILE *f = fopen(path, "wb");
  assert(f && fwrite(bytes, 1, size, f) == size && !fclose(f));
  free(bytes);
}

static void reject(const ziran_elf_object *o, const char *reason) {
  unsigned char sentinel, *bytes = &sentinel;
  size_t size = 1;
  char error[100];
  assert(!as_coff_write(o, &bytes, &size, error, sizeof error));
  assert(!bytes && !size && strstr(error, reason));
}

int main(int argc, char **argv) {
  assert(argc == 3);
  static const unsigned char text[] = {0xe8, 1, 2, 3, 4, 0xc3, 0, 0, 0, 0};
  static const unsigned char zeros[12] = {0}, unwind[] = {1, 0, 0, 0};
  ziran_elf_section sections[] = {{".text", text, sizeof text, 6, 16, 0, 1, 0},
                                  {".data", zeros, 12, 3, 8, 0, 1, 0},
                                  {".pdata", zeros, 12, 2, 4, 0, 1, 0},
                                  {".xdata", unwind, 4, 2, 4, 0, 1, 0},
                                  {".bss", NULL, 32, 3, 32, 0, 8, 0},
                                  {".rdata$long_section", zeros, 4, 2, 4, 0, 1, 0}};
  ziran_elf_symbol symbols[] = {{"entry_point_long", 0, 6, 1, 1, 2, 0},
                                {"external_function", 0, 0, 0, 1, 2, 0},
                                {"unwind01", 0, 4, 4, 0, 1, 0}};
  ziran_elf_reloc relocs[] = {
      {1, 2, 4, 1, -4},      {2, 1, 1, 0, -1}, {3, 1, 0x10003, 0, 0}, {1, 1, 2, 6, -6},
      {3, 1, 0x10003, 4, 6}, {2, 1, 10, 8, 3}, {3, 3, 0x10003, 8, 0}};
  ziran_elf_object o = {sections, 6, symbols, 3, relocs, 7, 0};
  emit(argv[1], &o);
  assert(text[1] == 1 && zeros[0] == 0);
  ziran_elf_section code = {".text", text + 5, 1, 6, 16, 0, 1, 0};
  ziran_elf_symbol fn = symbols[1];
  fn.section = 1;
  ziran_elf_object other = {&code, 1, &fn, 1, NULL, 0, 0};
  emit(argv[2], &other);

  relocs[2].symbol = 2;
  reject(&o, "ADDR32NB");
  relocs[2].symbol = 1;
  relocs[0].type = 11;
  reject(&o, "unsupported");
  relocs[0].type = 2;
  relocs[0].addend = INT64_MAX;
  reject(&o, "addend");
  relocs[0].type = 10;
  reject(&o, "addend");
  relocs[0].offset = 7;
  reject(&o, "outside");
  relocs[0].offset = UINT64_MAX;
  reject(&o, "outside");
  relocs[0].offset = 0;
  relocs[0].section = 5;
  reject(&o, "outside");
  relocs[0].section = 0;
  reject(&o, "reference");
  relocs[0].section = 1;
  relocs[0].symbol = 4;
  reject(&o, "reference");
  symbols[0].section = 7;
  reject(&o, "symbol");
  sections[0].align = 3;
  reject(&o, "section");
  reject(NULL, "object");
  return 0;
}
