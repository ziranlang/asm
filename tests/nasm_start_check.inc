/* Appended to the emitted C99. Independently walk every guest byte and
 * compare it to the actual process vectors. Never print inherited entries. */
static unsigned checked(unsigned long long addr, char *s, int output) {
  unsigned c;
  do {
    if (!addr || addr >= 32768) abort();
    c = (unsigned)((stack[addr >> 3] >> ((addr & 7) * 8)) & 255);
    if (c != (unsigned char)*s++) abort();
    if (output) putchar(c);
    ++addr;
  } while (c);
  return (unsigned)addr;
}

static void inspect(unsigned long long sp, int argc, char **argv) {
  unsigned i, k, p, n = 0, seen = 0;
  char **env = environ;
  char *marker = "NASM_START_MARKER=";
  if (!sp || sp >= 32768 || (sp & 15)) abort();
  k = (unsigned)sp >> 3;
  if (stack[k++] != (unsigned)argc || argc < 1 || !*argv[0]) abort();
  while (env && env[n]) ++n;
  p = (unsigned)sp + 8 * (3 + (unsigned)argc + n);
  for (i = 0; i < (unsigned)argc; ++i) {
    if (k >= 4096 || stack[k] != p) abort();
    p = checked(stack[k++], argv[i], i != 0);
  }
  if (k >= 4096 || stack[k++]) abort();
  for (i = 0; i < n; ++i) {
    unsigned j = 0;
    if (k >= 4096 || stack[k] != p) abort();
    while (marker[j] && marker[j] == env[i][j]) ++j;
    if (!marker[j]) ++seen;
    p = checked(stack[k++], env[i], !marker[j]);
  }
  if (k >= 4096 || stack[k] || seen != 1 || 32768 - p >= 16) abort();
}
