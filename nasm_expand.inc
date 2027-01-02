/* Include after expand.inc. Share the assembler's bounded buffers, expression
 * evaluator and expansion limits. NASM strings, arguments and substitution
 * order differ from GAS and CPP. No filesystem or process dependencies. */
#include "ziran_asm.h"
#include "nasm_numbers.inc"

typedef struct NasmInput {
  struct NasmInput *next;
  char text[];
} NasmInput;

/* A link owns up to four small normalized headers. Macro bodies borrow
 * immutable lines until their unit finishes, so entries are never evicted.
 * Always read the include and compare all bytes before reusing its lines. */
typedef struct {
  size_t length;
  char *lines, *end;
} NasmHeader;

typedef struct {
  NasmHeader entries[4];
  size_t count;
} NasmHeaders;

typedef struct NasmDef {
  struct NasmDef *next;
  const char *body, *end;
  unsigned arity;
  char *value;
  char name[];
} NasmDef;

enum { NASM_DEFINE = 1, NASM_MACRO = 2, NASM_BOUNDARY = 4, NASM_STRING = 8, NASM_END = 16 };

/* The ordered linker consumes counted, NUL-separated statements and
 * collects declarations before any symbol resolution. Standalone expansion
 * continues to return newline-separated text. */
typedef struct {
  size_t length;
  void *context;
  const char *(*declare)(void *, char *);
  const char *error;
} NasmStatements;

typedef struct {
  NasmStatements *statements;
  NasmDef *table[1024];
  unsigned char initial[256];
  GasBuffer output;
  const ZiranAsmIncludes *includes;
  const char *path;
  NasmInput *inputs;
  NasmHeaders *headers;
  unsigned serial, steps;
  size_t allocated;
  char *error;
  size_t capacity;
} NasmState;

typedef struct {
  unsigned serial, count;
  char *args[32];
} NasmCall;

static int nasm_fail(NasmState *s, const char *why, const char *line) {
  if (s->error && s->capacity && !*s->error) {
    snprintf(s->error, s->capacity, "%s: %.120s", why, line);
  }
  return 0;
}

/* Class 1 is valid in an assembler symbol. The preprocessor also accepts
 * # and ? inside tokens, which must not become symbol characters. */
static const unsigned char nasm_token_class[256] = {
  ['0'] = 1, ['1'] = 1, ['2'] = 1, ['3'] = 1, ['4'] = 1, ['5'] = 1,
  ['6'] = 1, ['7'] = 1, ['8'] = 1, ['9'] = 1,
  ['A'] = 1, ['B'] = 1, ['C'] = 1, ['D'] = 1, ['E'] = 1, ['F'] = 1,
  ['G'] = 1, ['H'] = 1, ['I'] = 1, ['J'] = 1, ['K'] = 1, ['L'] = 1,
  ['M'] = 1, ['N'] = 1, ['O'] = 1, ['P'] = 1, ['Q'] = 1, ['R'] = 1,
  ['S'] = 1, ['T'] = 1, ['U'] = 1, ['V'] = 1, ['W'] = 1, ['X'] = 1,
  ['Y'] = 1, ['Z'] = 1,
  ['a'] = 1, ['b'] = 1, ['c'] = 1, ['d'] = 1, ['e'] = 1, ['f'] = 1,
  ['g'] = 1, ['h'] = 1, ['i'] = 1, ['j'] = 1, ['k'] = 1, ['l'] = 1,
  ['m'] = 1, ['n'] = 1, ['o'] = 1, ['p'] = 1, ['q'] = 1, ['r'] = 1,
  ['s'] = 1, ['t'] = 1, ['u'] = 1, ['v'] = 1, ['w'] = 1, ['x'] = 1,
  ['y'] = 1, ['z'] = 1,
  ['_'] = 1, ['.'] = 1, ['$'] = 1, ['#'] = 2, ['@'] = 1, ['?'] = 2,
};

static const char *nasm_token(const char *p) {
  const unsigned char *q = (const unsigned char *)p;
  while (nasm_token_class[*q] || (*q >= 128 && isalnum(*q))) {
    ++q;
  }
  return (const char *)q;
}

static int nasm_is_quote(char c) {
  return c == '\'' || c == '"' || c == '`';
}

static const char *nasm_quote(const char *p) {
  char quote = *p++;
  while (*p && *p != quote && *p != '\n') {
    if (quote == '`' && *p == '\\' && p[1] && p[1] != '\n') {
      ++p;
    }
    ++p;
  }
  return *p == quote ? p + 1 : NULL;
}

/* The caller has located the closing delimiter with nasm_quote. Only
 * backticks interpret escapes. Keep embedded NULs in the counted buffer. */
static int nasm_decode_string(GasBuffer *out, const char *start, const char *end) {
  const char *p = start + 1;
  --end;
  if (*start != '`') {
    return gas_append(out, p, end - p);
  }
  while (p < end) {
    if (*p == '\\' && (p[1] == 'u' || p[1] == 'U' || p[1] == 'x')) {
      char kind = p[1];
      p += 2;
      unsigned limit = kind == 'x' ? 2 : kind == 'u' ? 4 : 8;
      uint32_t value = 0;
      unsigned digits = 0;
      while (digits < limit && p < end && isxdigit((unsigned char)*p)) {
        int c = tolower((unsigned char)*p++);
        value = value * 16 + (unsigned)(c <= '9' ? c - '0' : c - 'a' + 10);
        ++digits;
      }
      if (!digits) {
        value = (unsigned char)kind;
      }
      /* NASM emits hex escapes as bytes. For Unicode escapes it uses the
       * original variable-length UTF-8 encoding even beyond U+10FFFF. */
      unsigned char bytes[6];
      unsigned n = 1;
      if (kind != 'x' && value >= 128) {
        static const uint32_t limits[] = {0x800, 0x10000, 0x200000, 0x4000000};
        n = 2;
        while (n < sizeof bytes && value >= limits[n - 2]) {
          ++n;
        }
        for (unsigned j = n - 1; j; --j) {
          bytes[j] = (unsigned char)(0x80 | (value & 63));
          value >>= 6;
        }
        value |= 0xffu << (8 - n);
      }
      bytes[0] = (unsigned char)value;
      if (!gas_append(out, (const char *)bytes, n)) {
        return 0;
      }
      continue;
    }
    int c;
    if (*p == '\\' && (p[1] == 'a' || p[1] == 'v' || p[1] == 'e')) {
      c = p[1] == 'a' ? 7 : p[1] == 'v' ? 11 : 27;
      p += 2;
    } else {
      c = gas_byte(&p);
    }
    unsigned char byte = (unsigned char)c;
    if (c < 0 || !gas_append(out, (const char *)&byte, 1)) {
      return 0;
    }
  }
  return 1;
}

/* NASM scalar constants use the first eight decoded bytes, low byte first. */
static int nasm_append_character(GasBuffer *out, const char *p, const char *end) {
  GasBuffer bytes = {0};
  int ok = nasm_decode_string(&bytes, p, end);
  uint64_t value = 0;
  for (size_t i = 0; i < bytes.len && i < 8; ++i) {
    value |= (uint64_t)(unsigned char)bytes.data[i] << (8 * i);
  }
  free(bytes.data);
  char digits[32];
  int n = snprintf(digits, sizeof digits, "0x%llx", (unsigned long long)value);
  return ok && gas_append(out, digits, (size_t)n);
}

static int nasm_numeric_token(const char *p) {
  return isdigit((unsigned char)*p) || (*p == '$' && isdigit((unsigned char)p[1]));
}

/* Feed unambiguous decimal literals to the shared expression and operand
 * parsers. Overflow retains the low 64 bits, as in NASM's emitted bytes. */
static int nasm_append_number(GasBuffer *out, const char *p, const char *end) {
  uint64_t value;
  if (nasm_number(p, (size_t)(end - p), &value) == NASM_NUMBER_INVALID) {
    return 0;
  }
  char digits[32];
  int n = snprintf(digits, sizeof digits, "%llu", (unsigned long long)value);
  return gas_append(out, digits, (size_t)n);
}

/* Normalize only expressions being evaluated. %ifidn and expanded source
 * retain the original spelling, including digits inside strings and names. */
static int nasm_eval(const char *p, int64_t *value) {
  GasBuffer expression = {0};
  int ok = 1;
  const char *start = p;
  while (*p && ok) {
    if (nasm_is_quote(*p)) {
      const char *end = nasm_quote(p);
      if (!end) {
        free(expression.data);
        return 0;
      }
      ok = gas_append(&expression, start, p - start) &&
           nasm_append_character(&expression, p, end);
      start = p = end;
      continue;
    }
    const char *end = nasm_token(p);
    if (nasm_numeric_token(p)) {
      ok = gas_append(&expression, start, p - start) &&
           nasm_append_number(&expression, p, end);
      start = end;
    }
    p = end == p ? p + 1 : end;
  }
  ok = ok && gas_append(&expression, start, p - start) &&
       asm_eval(expression.data, value);
  free(expression.data);
  return ok;
}

/* Keep body ranges in the input for the lifetime of this translation unit. */
static char *nasm_lines(char *src) {
  /* Classify whitespace once per input. High bytes follow the active locale. */
  enum { SPACE = 1, END, COMMENT, QUOTE };
  unsigned char special[256] = {
      [0] = END,      [' '] = SPACE, ['\t'] = SPACE, ['\r'] = SPACE,
      ['\n'] = END,   ['\f'] = SPACE, ['\v'] = SPACE, [';'] = COMMENT,
      ['\''] = QUOTE, ['"'] = QUOTE, ['`'] = QUOTE};
  for (unsigned i = 128; i < 256; ++i) {
    special[i] = isspace(i) ? SPACE : 0;
  }
  char *dst = src;
  while (*src) {
    char *line = dst;
    while (special[(unsigned char)*src] == SPACE) {
      ++src;
    }
    for (;;) {
      unsigned char kind;
      while (!(kind = special[(unsigned char)*src])) {
        *dst++ = *src++;
      }
      if (kind == SPACE) {
        do {
          ++src;
        } while (special[(unsigned char)*src] == SPACE);
        *dst++ = ' ';
      } else if (kind == END) {
        break;
      } else if (kind == COMMENT) {
        src += strcspn(src, "\n");
        break;
      } else {
        const char *end = nasm_quote(src);
        if (!end) {
          return NULL;
        }
        while (src < end) {
          *dst++ = *src++;
        }
      }
    }
    if (*src) {
      ++src;
    }
    if (dst > line && dst[-1] == ' ') {
      --dst;
    }
    if (dst > line) {
      *dst++ = 0;
    }
  }
  return dst;
}

static NasmDef **nasm_lookup(NasmState *s, const char *name, size_t n, int macro) {
  unsigned hash = 0;
  for (size_t i = 0; i < n; i++) {
    hash = hash * 33 + (unsigned char)name[i];
  }
  NasmDef **link = &s->table[hash % 1024];
  while (*link && (!!(*link)->body != macro || !gas_equal(name, n, (*link)->name))) {
    link = &(*link)->next;
  }
  return link;
}

static void nasm_remove(NasmDef **link) {
  NasmDef *d = *link;
  if (d) {
    *link = d->next;
    free(d->value);
    free(d);
  }
}

static NasmDef *nasm_define(NasmState *s, const char *name, size_t n,
                            const char *value) {
  NasmDef **link = nasm_lookup(s, name, n, !value);
  nasm_remove(link);
  size_t bytes = sizeof(NasmDef) + n + 1 + (value ? strlen(value) + 1 : 0);
  if (bytes > GAS_BYTES - s->allocated) {
    return NULL;
  }
  s->allocated += bytes;
  NasmDef *d = calloc(1, sizeof *d + n + 1);
  if (!d) {
    return NULL;
  }
  memcpy(d->name, name, n);
  if (value) {
    d->value = malloc(strlen(value) + 1);
    if (!d->value) {
      free(d);
      return NULL;
    }
    strcpy(d->value, value);
  }
  *link = d;
  /* Undefinition may leave a false positive. The exact lookup still decides. */
  s->initial[(unsigned char)*name] |= value ? NASM_DEFINE : NASM_MACRO;
  return d;
}

/* Positional parameters are pasted first (e.g. .op_i32_%1), then rescan
 * complete tokens for lazy object-like definitions. Never rescan strings. */
static int nasm_subst(NasmState *s, GasBuffer *b, const char *p, const NasmCall *call,
                      unsigned depth) {
  if (depth > GAS_DEPTH) {
    return nasm_fail(s, "recursive NASM definition", p);
  }
  /* Copy the unchanged spans between substitutions once, including spaces,
   * punctuation and quoted text. Do not split a token at a macro initial. */
  const char *start = p;
  while (*p) {
    if (!call) {
      /* Skip operands and punctuation until a possible definition or a
       * string. A matching initial inside a token cannot start a name. */
      while (!(s->initial[(unsigned char)*p] & (NASM_DEFINE | NASM_STRING | NASM_END))) {
        ++p;
      }
      if (!*p) {
        break;
      }
    }
    const char *q = p + 1, *value = NULL;
    char number[40];
    size_t n = 0;
    if (nasm_is_quote(*p)) {
      q = nasm_quote(p);
      if (!q) {
        return 0;
      }
    } else if (call && *p == '%' && *q == '%') {
      ++q;
      snprintf(number, sizeof number, "..@%u.", call->serial);
      value = number;
      n = strlen(value);
    } else if (call && *p == '%' && (isdigit((unsigned char)*q) || *q == '{')) {
      int brace = *q == '{';
      q += brace;
      if (!isdigit((unsigned char)*q)) {
        return 0;
      }
      unsigned index = 0;
      while (isdigit((unsigned char)*q)) {
        index = index * 10 + (*q++ - '0');
        if (index > call->count) {
          return nasm_fail(s, "invalid macro argument", p);
        }
      }
      if (brace && *q++ != '}') {
        return 0;
      }
      snprintf(number, sizeof number, "%u", call->count);
      value = index ? call->args[index - 1] : number;
      n = strlen(value);
    } else if (!call) {
      if (p != start) {
        const char *stop = nasm_token(p - 1);
        if (stop > p) {
          p = stop;
          continue;
        }
      }
      q = nasm_token(p);
      NasmDef *d = *nasm_lookup(s, p, (size_t)(q - p), 0);
      if (d) {
        if (++s->steps > GAS_STEPS || !gas_append(b, start, p - start) ||
            !nasm_subst(s, b, d->value, NULL, depth + 1)) {
          return 0;
        }
        start = q;
      }
    }
    if (value) {
      if (!gas_append(b, start, p - start) || !gas_append(b, value, n)) {
        return 0;
      }
      start = q;
    }
    p = q;
  }
  return gas_append(b, start, p - start);
}

static char *nasm_argument(char **rest) {
  char *start = *rest, *p = start;
  int level = 0;
  while (*p && (level || *p != ',')) {
    if (nasm_is_quote(*p)) {
      p = (char *)nasm_quote(p);
      if (!p) {
        return NULL;
      }
      continue;
    }
    if (strchr("([{", *p)) {
      ++level;
    }
    if (strchr(")]}", *p)) {
      --level;
    }
    ++p;
  }
  if (level) {
    return NULL;
  }
  *rest = *p ? (char *)gas_space(p + 1) : p;
  while (p > start && p[-1] == ' ') {
    --p;
  }
  *p = 0;
  if (*start == '{' && p[-1] == '}') {
    ++start;
    p[-1] = 0;
  }
  return start;
}

static int nasm_condition(NasmState *s, const char *kind, const char *args,
                          int *result) {
  int negate = *kind == 'n';
  kind += negate;
  int truth = 0;
  if (gas_word(kind, "def")) {
    if (!*args || *nasm_token(args)) {
      return 0;
    }
    truth = !!*nasm_lookup(s, args, strlen(args), 0);
  } else {
    GasBuffer b = {0};
    int ok = nasm_subst(s, &b, args, NULL, 0);
    if (ok && gas_word(kind, "idn")) {
      char *rest = b.data, *first = nasm_argument(&rest);
      ok = first && *rest;
      if (ok) {
        truth = !strcmp(first, rest);
      }
    } else if (ok && (!*kind || *kind == ' ')) {
      int64_t v;
      ok = nasm_eval(b.data, &v);
      if (ok) {
        truth = v != 0;
      }
    } else {
      ok = 0;
    }
    free(b.data);
    if (!ok) {
      return 0;
    }
  }
  *result = truth != negate;
  return 1;
}

static int nasm_definition(NasmState *s, const char *line, const char *name) {
  const char *end = nasm_token(name), *value = gas_space(end);
  size_t n = (size_t)(end - name);
  if (!n || (*end && *end != ' ')) {
    return 0;
  }
  if (gas_word(line, "%undef")) {
    if (*value) {
      return 0;
    }
    nasm_remove(nasm_lookup(s, name, n, 0));
    return 1;
  }
  if (gas_word(line, "%define")) {
    return !!nasm_define(s, name, n, value);
  }
  GasBuffer b = {0};
  int ok = nasm_subst(s, &b, value, NULL, 0);
  long long number = 0;
  if (ok && gas_word(line, "%strlen")) {
    ok = b.len >= 2 && strchr("'\"`", *b.data) && nasm_quote(b.data) == b.data + b.len;
    if (ok) {
      GasBuffer bytes = {0};
      ok = nasm_decode_string(&bytes, b.data, b.data + b.len);
      number = (long long)bytes.len;
      free(bytes.data);
    }
  } else if (ok) {
    int64_t v;
    ok = nasm_eval(b.data, &v);
    if (ok) {
      number = (long long)v;
    }
  }
  free(b.data);
  char digits[32];
  snprintf(digits, sizeof digits, "%lld", number);
  return ok && nasm_define(s, name, n, digits);
}

static int nasm_run(NasmState *s, const char *p, const char *end, const NasmCall *call,
                    unsigned depth);

/* Macro definitions retain slices into included files until expansion ends. */
static int nasm_include(NasmState *s, char *arg, unsigned depth) {
  const char *end = *arg && strchr("'\"`", *arg) ? nasm_quote(arg) : NULL;
  if (!end || *end || end == arg + 2) {
    return nasm_fail(s, "invalid NASM include", arg);
  }
  arg[end - arg - 1] = 0;
  const char *path = NULL;
  size_t length = 0;
  const ZiranAsmIncludes *io = s->includes;
  const char *data =
      io && io->read ? io->read(io->context, s->path, arg + 1, &path, &length) : NULL;
  if (!data || !path) {
    return nasm_fail(s, "cannot load NASM include", arg + 1);
  }
  if (length >= GAS_BYTES - s->allocated || memchr(data, 0, length)) {
    return nasm_fail(s, "invalid or oversized NASM include", path);
  }
  s->allocated += length + 1;
  NasmHeaders *headers = length <= 65536 ? s->headers : NULL;
  char *lines = NULL, *stop = NULL;
  if (headers) {
    for (size_t i = 0; i < headers->count; i++) {
      const NasmHeader *h = headers->entries + i;
      if (h->length == length && !memcmp(h->lines + length + 1, data, length)) {
        lines = h->lines;
        stop = h->end;
        break;
      }
    }
  }
  if (!lines) {
    int share =
        headers && headers->count < sizeof headers->entries / sizeof *headers->entries;
    if (share) {
      lines = malloc(2 * length + 1);
      if (lines) {
        memcpy(lines + length + 1, data, length);
      }
    } else {
      NasmInput *input = malloc(sizeof *input + length + 1);
      if (input) {
        input->next = s->inputs;
        s->inputs = input;
        lines = input->text;
      }
    }
    if (!lines) {
      return nasm_fail(s, "out of memory", path);
    }
    memcpy(lines, data, length);
    lines[length] = 0;
    stop = nasm_lines(lines);
    if (share) {
      headers->entries[headers->count++] = (NasmHeader){length, lines, stop};
    }
  }
  const char *parent = s->path;
  s->path = path;
  int ok = stop && nasm_run(s, lines, stop, NULL, depth + 1);
  s->path = parent;
  return ok || nasm_fail(s, "invalid NASM include", path);
}

/* Directive names are nonempty lowercase ASCII letters. Reject unrelated
 * mnemonics before walking the rest of a candidate keyword. */
static inline int nasm_keyword(const char *p, const char *word) {
  if (((unsigned char)*p | 32) != *word) {
    return 0;
  }
  ++p;
  ++word;
  while (*word && ((unsigned char)*p | 32) == *word) {
    ++p;
    ++word;
  }
  return !*word && (!*p || *p == ' ');
}

static inline void nasm_finish_line(NasmState *s, size_t start) {
  NasmStatements *list = s->statements;
  if (!list) {
    s->output.data[s->output.len - 1] = '\n';
    return;
  }
  char *line = s->output.data + start;
  if (!list->error && (nasm_keyword(line, "global") || nasm_keyword(line, "extern"))) {
    /* Finish expansion even after a declaration error so later macro errors
     * retain precedence, as when declarations were collected separately. */
    list->error = list->declare(list->context, line);
  }
}

static int nasm_statement(NasmState *s, char *line, unsigned depth) {
  size_t start = s->output.len;
  char *name = (char *)gas_space(line);
  const char *q = nasm_token(name);
  if (*q == ':' && nasm_keyword(gas_space(q + 1), "equ")) {
    /* An EQU binds a constant, not a label at the current address. */
    if (!gas_append(&s->output, name, (size_t)(q - name)) ||
        !gas_append(&s->output, " ", 1) ||
        !gas_append(&s->output, q + 1, strlen(q + 1) + 1)) {
      return 0;
    }
    nasm_finish_line(s, start);
    return 1;
  }
  if (*q == ':') {
    if (!gas_append(&s->output, name, (size_t)(q - name) + 1) ||
        !gas_append(&s->output, s->statements ? "" : "\n", 1)) {
      return 0;
    }
    start = s->output.len;
    name = (char *)gas_space(q + 1);
    q = nasm_token(name);
  }
  if (!*name) {
    return 1;
  }
  NasmDef *d = (s->initial[(unsigned char)*name] & NASM_MACRO)
                   ? *nasm_lookup(s, name, (size_t)(q - name), 1)
                   : NULL;
  if (!d || (*q && *q != ' ')) {
    if (!gas_append(&s->output, name, strlen(name) + 1)) {
      return 0;
    }
    nasm_finish_line(s, start);
    return 1;
  }
  NasmCall call = {0};
  call.serial = ++s->serial;
  char *rest = (char *)gas_space(q);
  while (*rest) {
    if (call.count == sizeof call.args / sizeof *call.args) {
      return 0;
    }
    char *arg = nasm_argument(&rest);
    if (!arg) {
      return 0;
    }
    call.args[call.count++] = arg;
  }
  if (call.count != d->arity) {
    return nasm_fail(s, "wrong NASM macro argument count", name);
  }
  return nasm_run(s, d->body, d->end, &call, depth + 1);
}

static int nasm_run(NasmState *s, const char *p, const char *end, const NasmCall *call,
                    unsigned depth) {
  if (depth > GAS_DEPTH) {
    return nasm_fail(s, "NASM macro or include nesting limit", "");
  }
  GasBranch stack[GAS_DEPTH];
  unsigned level = 0;
  int active = 1;
  GasBuffer params = {0}, expanded = {0};
  const char *line = "", *plain = NULL;
  while (p < end) {
    line = p;
    if (++s->steps > GAS_STEPS) {
      goto fail;
    }
    /* Normalized input already has balanced strings and no outer padding.
     * A macro can only start the line or follow a label. Scan to the first
     * possible substitution, label, directive or terminator. False positives
     * (including inside strings) go through the full parser from line. */
    if (active && !call &&
        !(s->initial[(unsigned char)*line] & (NASM_MACRO | NASM_BOUNDARY))) {
      for (;;) {
        while (!(s->initial[(unsigned char)*p] & (NASM_DEFINE | NASM_BOUNDARY | NASM_END))) {
          ++p;
        }
        /* A definition such as __OUTPUT_FORMAT__ cannot expand inside
         * another identifier. Skip the rest of that token in one pass. */
        if (!*p || p == line) {
          break;
        }
        const char *stop = nasm_token(p - 1);
        if (stop <= p) {
          break;
        }
        p = stop;
      }
      if (*p == ':' && !p[1]) {
        ++p;
      }
      if (!*p) {
        ++p;
        /* The linker uses the same NUL separators as normalized input.
         * Copy a run in one append, stopping at declarations because the
         * declaration collector edits its own copy of the statement. */
        if (!plain) {
          plain = line;
        }
        unsigned first = (unsigned char)*line | 32u;
        if (s->statements && p < end && first != 'g' && first != 'e' &&
            (size_t)(p - plain) < GAS_BYTES - s->output.len) {
          continue;
        }
        if (!gas_append(&s->output, plain, p - plain)) {
          goto fail;
        }
        plain = NULL;
        nasm_finish_line(s, s->output.len - (p - line));
        continue;
      }
    }
    if (plain) {
      if (!gas_append(&s->output, plain, line - plain)) {
        goto fail;
      }
      plain = NULL;
    }
    p = gas_next(p);
    params.len = expanded.len = 0;
    if (call) {
      if (!nasm_subst(s, &params, line, call, 0)) {
        goto fail;
      }
      line = params.data;
    }
    if (*line != '%') {
      if (active && (!nasm_subst(s, &expanded, line, NULL, 0) ||
                     !nasm_statement(s, expanded.data, depth))) {
        goto fail;
      }
      continue;
    }
    const char *args = strchr(line, ' ');
    args = args ? gas_space(args) : line + strlen(line);
    if (gas_word(line, "%endif")) {
      if (!level || *args) {
        goto fail;
      }
      active = stack[--level].parent;
    } else if (gas_word(line, "%else") || !strncmp(line, "%elif", 5)) {
      if (!level || stack[level - 1].otherwise) {
        goto fail;
      }
      GasBranch *branch = &stack[level - 1];
      active = branch->parent && !branch->taken;
      if (gas_word(line, "%else")) {
        if (*args) {
          goto fail;
        }
        branch->otherwise = 1;
      } else if (active && !nasm_condition(s, line + 5, args, &active)) {
        goto fail;
      }
      branch->taken |= active;
    } else if (!strncmp(line, "%if", 3)) {
      if (level == GAS_DEPTH) {
        goto fail;
      }
      int parent = active;
      if (active && !nasm_condition(s, line + 3, args, &active)) {
        goto fail;
      }
      stack[level++] = (GasBranch){parent, active, 0};
    } else if (gas_word(line, "%macro")) {
      const char *body = p;
      while (p < end && !gas_word(p, "%endmacro")) {
        p = gas_next(p);
      }
      if (p == end) {
        goto fail;
      }
      if (active) {
        const char *q = nasm_token(args), *count = gas_space(q);
        uint64_t arity;
        if (q == args || *q != ' ' ||
            nasm_number(count, strlen(count), &arity) != NASM_NUMBER_OK || arity > 32) {
          goto fail;
        }
        NasmDef *d = nasm_define(s, args, (size_t)(q - args), NULL);
        if (!d) {
          goto fail;
        }
        d->body = body;
        d->end = p;
        d->arity = (unsigned)arity;
      }
      p = gas_next(p);
    } else if (active) {
      if (gas_word(line, "%define") || gas_word(line, "%undef") ||
          gas_word(line, "%strlen") || gas_word(line, "%assign")) {
        if (!nasm_definition(s, line, args)) {
          goto fail;
        }
      } else if (gas_word(line, "%include")) {
        if (!nasm_subst(s, &expanded, args, NULL, 0) ||
            !nasm_include(s, expanded.data, depth)) {
          goto fail;
        }
      } else {
        nasm_fail(s, "unsupported NASM directive", line);
        goto fail;
      }
    }
  }
  free(params.data);
  free(expanded.data);
  return !level || nasm_fail(s, "missing %endif", "");
fail:
  nasm_fail(s, "invalid NASM expansion or limit exceeded", line);
  free(params.data);
  free(expanded.data);
  return 0;
}

/* Returns 1 with owned NUL-terminated source,
 * 0 with a cleared output. The caller can redefine __OUTPUT_FORMAT__. */
static int nasm_expand_headers(NasmHeaders *headers, const char *text, size_t len,
                               const ZiranAsmIncludes *includes, ZiranNasmRead read,
                               NasmStatements *statements, char **out, char *error,
                               size_t capacity) {
  NasmState s = {0};
  s.statements = statements;
  s.initial[0] = NASM_END;
  s.initial[':'] = s.initial['%'] = NASM_BOUNDARY;
  s.initial['\''] = s.initial['"'] = s.initial['`'] = NASM_STRING;
  s.headers = headers;
  s.includes = includes;
  s.path = includes ? includes->path : NULL;
  s.error = error;
  s.capacity = capacity;
  if (error && capacity) {
    *error = 0;
  }
  if (out) {
    *out = NULL;
  }
  if (!out || len >= GAS_BYTES || (!text && (!read || !includes || !includes->path))) {
    return nasm_fail(&s, "invalid NASM source", "");
  }
  char *input = malloc(len + 1);
  if (!input) {
    return nasm_fail(&s, "out of memory", "");
  }
  if (text) {
    memcpy(input, text, len);
  } else if (!read(includes, input, len)) {
    free(input);
    return nasm_fail(&s, "cannot read NASM source", "");
  }
  if (memchr(input, 0, len)) {
    free(input);
    return nasm_fail(&s, "invalid NASM source", "");
  }
  input[len] = 0;
  char *end = nasm_lines(input);
  int ok = end && gas_append(&s.output, "", 0) &&
           nasm_define(&s, "__OUTPUT_FORMAT__", strlen("__OUTPUT_FORMAT__"), "elf64") &&
           nasm_run(&s, input, end, NULL, 0);
  for (size_t i = 0; i < sizeof s.table / sizeof *s.table; i++) {
    while (s.table[i]) {
      nasm_remove(&s.table[i]);
    }
  }
  while (s.inputs) {
    NasmInput *next = s.inputs->next;
    free(s.inputs);
    s.inputs = next;
  }
  free(input);
  if (ok) {
    *out = s.output.data;
    if (statements) {
      statements->length = s.output.len;
    }
  } else {
    free(s.output.data);
    nasm_fail(&s, end ? "NASM expansion failed" : "unterminated NASM string", "");
  }
  return ok;
}

static int nasm_expand_input(const char *text, size_t len,
                             const ZiranAsmIncludes *includes, char **out, char *error,
                             size_t capacity) {
  return nasm_expand_headers(NULL, text, len, includes, NULL, NULL, out, error, capacity);
}

ZIRAN_ASM_API int ziran_nasm_expand(const char *text, size_t len, char **out,
                                    char *error, size_t capacity) {
  return nasm_expand_input(text, len, NULL, out, error, capacity);
}
