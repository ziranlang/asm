/* Clang accepts both LD3R.4S {V0-V2} and LD3R {V0.4S-V2.4S}.
 * Decode the common arrangement once without folding case-sensitive symbols
 * in a lane selector or post-index expression. */
typedef struct {
  char name[5];
  char arrangement[5];
} a64_structure;

static int a64_structure_parse(const char *op, a64_structure *result) {
  size_t length = strcspn(op, ".");
  const char *suffix = op + length;
  if (length >= sizeof result->name || strlen(suffix) >= sizeof result->arrangement) {
    return 0;
  }
  for (size_t i = 0; i < length; i++) {
    result->name[i] = (char)tolower((unsigned char)op[i]);
  }
  result->name[length] = 0;
  if (!a64_is(result->name, "ld1 st1 ld2 st2 ld3 st3 ld4 st4 ld1r ld2r ld3r ld4r")) {
    return 0;
  }
  size_t size = strlen(suffix);
  for (size_t i = 0; i <= size; i++) {
    result->arrangement[i] = (char)tolower((unsigned char)suffix[i]);
  }
  return !*suffix ||
         a64_is(result->arrangement, ".b .h .s .d .8b .16b .4h .8h .2s .4s .1d .2d");
}

static a64_vec a64_list_register(const char *reg, const char *arrangement,
                                 const char *lane) {
  char shape[32];
  if ((*reg != 'v' && *reg != 'V') || (*arrangement && strchr(reg, '.')) ||
      snprintf(shape, sizeof shape, "%s%s%s", reg, arrangement, lane) >=
          (int)sizeof shape) {
    return (a64_vec){-1, 0, 0, -1};
  }
  for (char *p = shape; *p; p++) {
    *p = (char)tolower((unsigned char)*p);
  }
  return a64_parse_shape(shape, 1);
}
