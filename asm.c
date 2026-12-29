#define ZIRAN_ASM_API static
#define ZIRAN_ELF_API static
#include "../elf/ziran_elf.c"
#include "ziran_asm.c"
#include <zx.h>

static Value assemble_format(Value args, int coff) {
  Value source = zx_get(args, 0);
  if (!zxv_is_string(source)) {
    zxv_throw(zxv_type_error(zx("expected assembly source")));
  }
  for (int i = 0; i < zx_length(source); ++i) {
    if (!zx_char_code(source, i)) {
      zxv_throw(zxv_type_error(zx("NUL in assembly source")));
    }
  }
  char *text = zxv_utf8(source);
  if (!text) {
    zxv_throw(zxv_error(zx("cannot read assembly source")));
  }
  char error[256];
  unsigned char *bytes;
  size_t length;
  int ok = (coff ? ziran_asm_coff_x86_64 : ziran_asm_x86_64)(
      text, strlen(text), &bytes, &length, error, sizeof error);
  free(text);
  if (!ok) {
    zxv_throw(zxv_error(zxv_string(error)));
  }
  Value result = zxv_array();
  for (size_t i = 0; i < length; ++i) {
    zxv_set(result, zxv_number(i), zxv_number(bytes[i]));
  }
  free(bytes);
  return result;
}

static Value assemble(Value context, Value args) {
  (void)context;
  return assemble_format(args, 0);
}

static Value assemble_coff(Value context, Value args) {
  (void)context;
  return assemble_format(args, 1);
}

static void zx_module_init(void) {
  zxv_type_source("export declare const assemble: (source: string) => number[];\n"
                  "export declare const assembleCoff: (source: string) => number[];\n");
  zxv_export("assembleCoff", zxv_bind(assemble_coff, zx_null()));
  zxv_export("assemble", zxv_bind(assemble, zx_null()));
}
