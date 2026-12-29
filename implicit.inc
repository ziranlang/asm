/* The caller emits any address override. VIA uses the effective address
 * size for its implicit pointers, independently of the operand size. */
#ifndef ZIRAN_ASM_IMPLICIT_INC
#define ZIRAN_ASM_IMPLICIT_INC

static int x86_implicit(X86Output *o, const char *op) {
  static const struct {
    const char *name;
    unsigned code;
  } cyrix[] =
      {
          {"cyrix_d9d7", 0xd9d7}, {"cyrix_d9e2", 0xd9e2}, {"cyrix_d9e7", 0xd9e7},
          {"cyrix_ded8", 0xded8}, {"cyrix_deda", 0xdeda}, {"cyrix_dedc", 0xdedc},
          {"cyrix_dedd", 0xdedd}, {"cyrix_dede", 0xdede},
      },
    via[] = {
        {"montmul", 0x0fa6c0},      {"xsha1", 0x0fa6c8},
        {"xsha256", 0x0fa6d0},      {"xsha512_alt", 0x0fa6d8},
        {"xsha512", 0x0fa6e0},      {"ccs_hash", 0x0fa6e8},
        {"via_f30fa6f0", 0x0fa6f0}, {"via_f30fa6f8", 0x0fa6f8},
        {"xcryptecb", 0x0fa7c8},    {"xcryptcbc", 0x0fa7d0},
        {"xcryptctr", 0x0fa7d8},    {"xcryptcfb", 0x0fa7e0},
        {"xcryptofb", 0x0fa7e8},    {"ccs_encrypt", 0x0fa7f0},
        {"xstore_alt", 0x0fa7f8},
    };

  Operand none = {0};
  if (!strncmp(op, "cyrix_", 6)) {
    if (o->mode == 64 || o->address != o->mode) {
      return 0;
    }
    for (size_t i = 0; i < sizeof cyrix / sizeof *cyrix; ++i) {
      if (!strcmp(op, cyrix[i].name)) {
        return x86_opcode(o, 0, 0, cyrix[i].code, none, none);
      }
    }
    return 0;
  }
  if (o->address != 32 && o->address != (o->mode == 64 ? 64 : 16)) {
    return 0;
  }
  if (!strcmp(op, "xstore")) {
    return x86_opcode(o, 0, 0, 0x0fa7c0, none, none);
  }
  /* All remaining VIA forms require F3 even when REP is omitted. */
  if (!strncmp(op, "rep ", 4)) {
    op += 4;
  }
  for (size_t i = 0; i < sizeof via / sizeof *via; ++i) {
    if (!strcmp(op, via[i].name)) {
      return x86_opcode(o, 0xf3, 0, via[i].code, none, none);
    }
  }
  return 0;
}
#endif
