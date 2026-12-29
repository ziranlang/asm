/* System instructions use the shared address, ModR/M and relocation encoders.
 * The caller validates register IDs and emits address overrides for memory. */
#ifndef ZIRAN_ASM_SYSTEM_INC
#define ZIRAN_ASM_SYSTEM_INC

static int system_sized(const char *op, const char *name, int bits) {
  size_t n = strlen(name);
  char suffix = bits == 16 ? 'w' : bits == 32 ? 'l' : 'q';
  return !strncmp(op, name, n) && (!op[n] || (op[n] == suffix && !op[n + 1]));
}

/* An explicit operand-size selector distinguishes encodings whose memory
 * operand has the same width and spelling in every form. */
static int system_operand_size(const char *op, const char *name) {
  size_t n = strlen(name);
  if (strncmp(op, name, n)) return 0;
  const char *suffix = op + n;
  if (!strcmp(suffix, ".o16")) return 16;
  if (!strcmp(suffix, ".o32")) return 32;
  if (!strcmp(suffix, ".o64")) return 64;
  return 0;
}

static int system_address(X86Output *o, Operand a) {
  if (a.kind != REG || (a.width != 32 && a.width != (o->mode == 64 ? 64 : 16))) {
    return 0;
  }
  if (a.width != o->address) {
    o->bytes[o->n++] = 0x67;
  }
  return 1;
}

static int x86_system(X86Output *o, const char *op, Operand d, Operand s) {
  int wide = o->mode == 64, native = wide ? 64 : 32;
  int w = d.width;
  Operand none = {0};
  if (s.kind == NONE && d.kind == NONE) {
    /* Mode refers to the code segment, not CPU feature availability. */
    enum { ANY, LEGACY, LONG };

    static const struct {
      const char *name;
      unsigned code;
      int mode;
    } fixed[] = {{"hlt", 0xf4, ANY},
                 {"cli", 0xfa, ANY},
                 {"sti", 0xfb, ANY},
                 {"into", 0xce, LEGACY},
                 {"enclv", 0x0f01c0, ANY},
                 {"vmcall", 0x0f01c1, ANY},
                 {"vmlaunch", 0x0f01c2, ANY},
                 {"vmresume", 0x0f01c3, ANY},
                 {"vmxoff", 0x0f01c4, ANY},
                 {"pconfig", 0x0f01c5, ANY},
                 {"mwait", 0x0f01c9, ANY},
                 {"clac", 0x0f01ca, ANY},
                 {"stac", 0x0f01cb, ANY},
                 {"encls", 0x0f01cf, ANY},
                 {"xsetbv", 0x0f01d1, ANY},
                 {"vmfunc", 0x0f01d4, ANY},
                 {"xend", 0x0f01d5, ANY},
                 {"xtest", 0x0f01d6, ANY},
                 {"enclu", 0x0f01d7, ANY},
                 {"vmmcall", 0x0f01d9, ANY},
                 {"stgi", 0x0f01dc, ANY},
                 {"clgi", 0x0f01dd, ANY},
                 {"setssbsy", 0xf30f01e8, ANY},
                 {"saveprevssp", 0xf30f01ea, ANY},
                 {"rdpkru", 0x0f01ee, ANY},
                 {"wrpkru", 0x0f01ef, ANY},
                 {"swapgs", 0x0f01f8, LONG},
                 {"mwaitx", 0x0f01fb, ANY},
                 {"mcommit", 0xf30f01fa, ANY},
                 {"rdpru", 0x0f01fd, ANY},
                 {"clts", 0x0f06, ANY},
                 {"sysret", 0x0f07, ANY},
                 {"sysretq", 0x480f07, LONG},
                 {"invd", 0x0f08, ANY},
                 {"wbinvd", 0x0f09, ANY},
                 {"wbnoinvd", 0xf30f09, ANY},
                 {"wrmsr", 0x0f30, ANY},
                 {"rdmsr", 0x0f32, ANY},
                 {"sysenter", 0x0f34, ANY},
                 {"sysexit", 0x0f35, ANY},
                 {"sysexitq", 0x480f35, LONG},
                 {"getsec", 0x0f37, ANY},
                 {"getsecq", 0x480f37, LONG},
                 {"rsm", 0x0faa, ANY},
                 {"pcommit", 0x660faef8, ANY},
                 {"rmpadjust", 0xf30f01fe, LONG},
                 {"rmpupdate", 0xf20f01fe, LONG},
                 {"psmash", 0xf30f01ff, LONG},
                 {"serialize", 0x0f01e8, ANY},
                 {"xsusldtrk", 0xf20f01e8, ANY},
                 {"xresldtrk", 0xf20f01e9, ANY},
                 {"tlbsync", 0x0f01ff, ANY},
                 {"vmgexit", 0xf30f01d9, ANY},
                 {"vmgexit.f2", 0xf20f01d9, ANY},
                 {"tdcall", 0x660f01cc, ANY},
                 {"seamret", 0x660f01cd, LONG},
                 {"seamops", 0x660f01ce, LONG},
                 {"seamcall", 0x660f01cf, LONG},
                 {"uiret", 0xf30f01ec, LONG},
                 {"testui", 0xf30f01ed, LONG},
                 {"clui", 0xf30f01ee, LONG},
                 {"stui", 0xf30f01ef, LONG},
                 {"eretu", 0xf30f01ca, LONG},
                 {"erets", 0xf20f01ca, LONG},
                 {"rdudbg", 0x0f0e, ANY},
                 {"wrudbg", 0x0f0f, ANY},
                 {"wrmsrns", 0x0f01c6, ANY},
                 {"wrmsrlist", 0xf30f01c6, LONG},
                 {"rdmsrlist", 0xf20f01c6, LONG},
                 {"rmpquery", 0xf30f01fd, LONG},
                 {"pbndkb", 0x0f01c7, LONG},
                 {"storeall", 0x0f04, LEGACY},
                 {"loadall286", 0x0f05, LEGACY},
                 {"loadall386", 0x0f07, LEGACY},
                 {"cl1invmb", 0x0f0a, LEGACY},
                 {"smint", 0x0f38, LEGACY},
                 {"smint.0f7e", 0x0f7e, LEGACY},
                 {"dmint", 0x0f39, LEGACY},
                 {"rdm", 0x0f3a, LEGACY},
                 {"bb0_reset", 0x0f3a, LEGACY},
                 {"bb1_reset", 0x0f3b, LEGACY},
                 {"cpu_write", 0x0f3c, LEGACY},
                 {"cpu_read", 0x0f3d, LEGACY},
                 {"altinst", 0x0f3f, LEGACY},
                 {"sysretl", 0x0f07, ANY},
                 {"sysexitl", 0x0f35, ANY}};

    for (size_t i = 0; i < sizeof fixed / sizeof *fixed; i++) {
      if (strcmp(op, fixed[i].name)) {
        continue;
      }
      if (fixed[i].mode == (wide ? LEGACY : LONG)) {
        return 0;
      }
      unsigned code = fixed[i].code;
      return x86_opcode(o, code >> 24, 0, code & 0xffffff, none, none);
    }
  }

  /* Implicit accumulators use address size, including in 16-bit code. */
  static const struct {
    const char *name;
    int prefix, byte;
  } implicit[] = {
      {"vmrun", 0, 0xd8},        {"vmload", 0, 0xda},  {"vmsave", 0, 0xdb},
      {"invlpga", 0, 0xdf},      {"clzero", 0, 0xfc},  {"invlpgb", 0, 0xfe},
      {"pvalidate", 0xf2, 0xff}, {"monitor", 0, 0xc8}, {"monitorx", 0, 0xfa}};

  for (size_t i = 0; i < sizeof implicit / sizeof *implicit; i++) {
    if (strcmp(op, implicit[i].name)) {
      continue;
    }
    if (d.kind == NONE) {
      if (s.kind != NONE) {
        return 0;
      }
    } else {
      if (!strcmp(op, "invlpga")) {
        if (s.kind != REG || s.reg != 1 || s.width != 32) {
          return 0;
        }
      } else if (s.kind != NONE || !strncmp(op, "monitor", 7)) {
        return 0;
      }
      if (d.reg || !system_address(o, d)) {
        return 0;
      }
    }
    return x86_opcode(o, implicit[i].prefix, 0, 0x0f0100 | implicit[i].byte, none,
                      none);
  }
  if (s.kind == NONE) {
    if (!strcmp(op, "skinit")) {
      return (d.kind == NONE || (d.kind == REG && !d.reg && w == 32)) &&
             x86_opcode(o, 0, 0, 0x0f01de, none, none);
    }
    if (!strcmp(op, "xabort") || !strcmp(op, "hreset")) {
      if (d.kind != IMM || d.symbol || d.value < -128 || d.value > 255) {
        return 0;
      }
      if (*op == 'x') {
        x86_opcode(o, 0, 0, 0xc6f8, none, none);
      } else {
        x86_modrm(o, 0xf3, 0, 0x0f3af0, none, (Operand){.kind = REG, .width = 32});
      }
      return x86_immediate(o, d, 1, 8);
    }

    /* Only selector stores to registers have a variable result size. */
    static const struct {
      const char *name;
      int code, digit, store, prefix;
    } sel[] = {{"sldt", 0x0f00, 0, 1, 0},   {"str", 0x0f00, 1, 1, 0},
               {"lldt", 0x0f00, 2, 0, 0},   {"ltr", 0x0f00, 3, 0, 0},
               {"verr", 0x0f00, 4, 0, 0},   {"verw", 0x0f00, 5, 0, 0},
               {"smsw", 0x0f01, 4, 1, 0},   {"lmsw", 0x0f01, 6, 0, 0},
               {"lkgs", 0x0f00, 6, 0, 0xf2}};

    for (size_t i = 0; i < sizeof sel / sizeof *sel; i++) {
      int size = system_operand_size(op, sel[i].name);
      int result = sel[i].store && d.kind == REG ? w : 0;
      int bits = result ? result : 16;
      if (!size && !system_sized(op, sel[i].name, bits)) {
        continue;
      }
      if ((sel[i].prefix && !wide) || (size == 64 && !wide) ||
          !x86_rm(d, d.kind == REG && size ? size : bits) || bits == 8) {
        return 0;
      }
      /* iced places the size override before LKGS's mandatory F2. */
      if (sel[i].prefix && size == 16) {
        o->bytes[o->n++] = 0x66;
        size = 0;
      }
      return x86_modrm(o, sel[i].prefix, size ? size : result, sel[i].code,
                       (Operand){.reg = sel[i].digit}, d);
    }
    if (d.kind == MEM) {
      static const char *const tables[] = {"sgdt", "sidt", "lgdt", "lidt"};
      for (int i = 0; i < 4; i++) {
        int size = system_operand_size(op, tables[i]);
        if (size) {
          return !wide && size != 64 && x86_mem(d, 48) &&
                 x86_group(o, size, 0x0f01, i, d);
        }
        int bits = wide                              ? 64
                   : strlen(op) == 5 && op[4] == 'w' ? 16
                   : strlen(op) == 5 && op[4] == 'l' ? 32
                                                     : o->mode;
        if (system_sized(op, tables[i], bits)) {
          return x86_mem(d, wide ? 80 : 48) &&
                 x86_group(o, wide ? 0 : bits, 0x0f01, i, d);
        }
      }

      static const struct {
        const char *name;
        int prefix, code, digit, bits;
      } mem[] = {
          {"invlpg", 0, 0x0f01, 7, 8},       {"rstorssp", 0xf3, 0x0f01, 5, 64},
          {"clrssbsy", 0xf3, 0x0fae, 6, 64}, {"cldemote", 0, 0x0f1c, 0, 8},
          {"prefetch", 0, 0x0f0d, 0, 8},     {"prefetch_exclusive", 0, 0x0f0d, 0, 8},
          {"prefetchit0", 0, 0x0f18, 7, 8},  {"prefetchit1", 0, 0x0f18, 6, 8},
          {"vmptrld", 0, 0x0fc7, 6, 64},     {"vmclear", 0x66, 0x0fc7, 6, 64},
          {"vmxon", 0xf3, 0x0fc7, 6, 64},    {"vmptrst", 0, 0x0fc7, 7, 64},
          {"xsave", 0, 0x0fae, 4, 0},        {"xrstor", 0, 0x0fae, 5, 0},
          {"xsaveopt", 0, 0x0fae, 6, 0},     {"xrstors", 0, 0x0fc7, 3, 0},
          {"xsavec", 0, 0x0fc7, 4, 0},       {"xsaves", 0, 0x0fc7, 5, 0}};

      for (size_t i = 0; i < sizeof mem / sizeof *mem; i++) {
        size_t n = strlen(mem[i].name);
        if (strncmp(op, mem[i].name, n)) {
          continue;
        }
        if (op[n] && (mem[i].bits || !wide || strcmp(op + n, "64"))) {
          continue;
        }
        return x86_mem(d, mem[i].bits) &&
               x86_modrm(o, mem[i].prefix, op[n] ? 64 : 0, mem[i].code,
                         (Operand){.reg = mem[i].digit}, d);
      }
    }
    if (!wide) {
      static const char *const saved[] = {"svldt", "rsldt", "svts", "rsts"};
      for (int i = 0; i < 4; i++) {
        if (!strcmp(op, saved[i])) {
          return x86_mem(d, 80) && x86_group(o, 0, 0x0f7a + i, 0, d);
        }
      }
      if (system_sized(op, "rdshr", 32) || system_sized(op, "wrshr", 32)) {
        return x86_rm(d, 32) && x86_group(o, 0, *op == 'r' ? 0x0f36 : 0x0f37, 0, d);
      }
    }
    if (system_sized(op, "ptwrite", 32) || !strcmp(op, "ptwriteq")) {
      if (w <= 0) {
        w = !strcmp(op, "ptwriteq") ? 64 : !strcmp(op, "ptwritel") ? 32 : 0;
      }
      return (w == 32 || (wide && w == 64)) && system_sized(op, "ptwrite", w) &&
             x86_rm(d, w) &&
             x86_modrm(o, 0xf3, w == 64 ? 64 : 0, 0x0fae, (Operand){.reg = 4}, d);
    }
    if (d.kind != REG) {
      return 0;
    }
    if (!strcmp(op, "umonitor")) {
      return system_address(o, d) &&
             x86_modrm(o, 0xf3, 0, 0x0fae, (Operand){.reg = 6}, d);
    }
    if (w != 32 && !(wide && w == 64)) {
      return 0;
    }
    if (!strcmp(op, "rdpid") || !strcmp(op, "senduipi")) {
      return w == native && (*op == 'r' || wide) &&
             x86_modrm(o, 0xf3, 0, 0x0fc7, (Operand){.reg = *op == 'r' ? 7 : 6}, d);
    }
    int w1 = !strcmp(op, "tpause.w1") || !strcmp(op, "umwait.w1");
    if (w1 || !strcmp(op, "tpause") || !strcmp(op, "umwait")) {
      /* The decoder prints r32 even for the REX.W form. */
      return (w1 ? wide : w == 32) &&
             x86_modrm(o, *op == 't' ? 0x66 : 0xf2, w1 ? 64 : 0, 0x0fae,
                       (Operand){.reg = 6}, d);
    }
    if (!strcmp(op, w == 64 ? "rdsspq" : "rdsspd")) {
      return x86_modrm(o, 0xf3, w == 64 ? 64 : 0, 0x0f1e, (Operand){.reg = 1}, d);
    }
    if (!strcmp(op, w == 64 ? "incsspq" : "incsspd")) {
      return x86_modrm(o, 0xf3, w == 64 ? 64 : 0, 0x0fae, (Operand){.reg = 5}, d);
    }
    static const char *const base[] = {"rdfsbase", "rdgsbase", "wrfsbase", "wrgsbase"};
    for (int i = 0; i < 4; i++) {
      if (wide && !strcmp(op, base[i])) {
        return x86_modrm(o, 0xf3, w, 0x0fae, (Operand){.reg = i}, d);
      }
    }
    return 0;
  }
  /* VMREAD and VMWRITE reverse the ModR/M roles. Operand size follows
   * execution mode, with neither 66 nor REX.W needed. */
  if (system_sized(op, "vmread", native) || system_sized(op, "vmwrite", native)) {
    int read = op[2] == 'r';
    Operand reg = read ? s : d, rm = read ? d : s;
    return reg.kind == REG && reg.width == native && x86_rm(rm, native) &&
           x86_modrm(o, 0, 0, read ? 0x0f78 : 0x0f79, reg, rm);
  }
  if (s.kind == REG) {
    int size = system_operand_size(op, "arpl");
    if (!wide && size && size != 64) {
      /* Both register names may be printed as word registers by iced. */
      return (s.width == 16 || s.width == size) &&
             (x86_mem(d, 16) || (d.kind == REG && d.width == s.width)) &&
             x86_modrm(o, 0, size, 0x63, s, d);
    }
    if (!wide && system_sized(op, "arpl", 16)) {
      return s.width == 16 && x86_rm(d, 16) && x86_modrm(o, 0, 0, 0x63, s, d);
    }
    if (s.width == 32 || (wide && s.width == 64)) {
      int q = s.width == 64;
      if (!strcmp(op, q ? "wrussq" : "wrussd") || !strcmp(op, q ? "wrssq" : "wrssd")) {
        return x86_mem(d, s.width) &&
               x86_modrm(o, op[2] == 'u' ? 0x66 : 0, q ? 64 : 0,
                         op[2] == 'u' ? 0x0f38f5 : 0x0f38f6, s, d);
      }
      if (system_sized(op, "movdiri", s.width)) {
        return x86_mem(d, s.width) && x86_modrm(o, 0, q ? 64 : 0, 0x0f38f9, s, d);
      }
    }
  }
  if (d.kind != REG || w == 8) {
    return 0;
  }
  static const char *const invalidate[] = {"invept", "invvpid", "invpcid"};
  for (int i = 0; i < 3; i++) {
    if (!strcmp(op, invalidate[i])) {
      return w == native && x86_mem(s, 128) &&
             x86_modrm(o, 0x66, 0, 0x0f3880 + i, d, s);
    }
  }
  if (!strcmp(op, "movdir64b") || !strcmp(op, "enqcmd") || !strcmp(op, "enqcmds")) {
    return w == o->address && x86_mem(s, 512) &&
           x86_modrm(o,
                     *op == 'm' ? 0x66
                     : op[6]    ? 0xf3
                                : 0xf2,
                     0, 0x0f38f8, d, s);
  }
  if (system_sized(op, "lar", w) || system_sized(op, "lsl", w)) {
    return (x86_rm(s, 16) || (s.kind == REG && s.width == w)) &&
           x86_modrm(o, 0, w, op[1] == 'a' ? 0x0f02 : 0x0f03, d, s);
  }
  if (!wide && system_sized(op, "bound", w)) {
    return x86_mem(s, 2 * w) && x86_modrm(o, 0, w, 0x62, d, s);
  }

  static const struct {
    const char *name;
    int code;
  } far_load[] = {
      {"les", 0xc4}, {"lds", 0xc5}, {"lss", 0x0fb2}, {"lfs", 0x0fb4}, {"lgs", 0x0fb5}};

  for (int i = wide ? 2 : 0; i < 5; i++) {
    if (system_sized(op, far_load[i].name, w)) {
      return x86_mem(s, w + 16) && x86_modrm(o, 0, w, far_load[i].code, d, s);
    }
  }
  if (system_sized(op, "ud0", w) || system_sized(op, "ud1", w)) {
    return x86_rm(s, w) && x86_modrm(o, 0, w, op[2] == '0' ? 0x0fff : 0x0fb9, d, s);
  }
  return 0;
}
#endif
