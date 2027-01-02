/* GAS expansion after CPP. Constants are local to one translation unit. */
#include <ctype.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *gas_space(const char *p) {
  while (isspace((unsigned char)*p)) {
    ++p;
  }
  return p;
}

static int gas_ident(char c) {
  return isalnum((unsigned char)c) || c == '_' || c == '.';
}

/* Advance past one byte of an assembly string or character literal. */
static int gas_byte(const char **text) {
  const char *p = *text;
  if (!*p) {
    return -1;
  }
  int c = (unsigned char)*p++;
  if (c == '\\') {
    c = (unsigned char)*p++;
    switch (c) {
    case 0:
      return -1;
    case 'n':
      c = '\n';
      break;
    case 't':
      c = '\t';
      break;
    case 'r':
      c = '\r';
      break;
    case 'b':
      c = '\b';
      break;
    case 'f':
      c = '\f';
      break;
    case 'x':
      if (!isxdigit((unsigned char)*p)) {
        return -1;
      }
      c = 0;
      while (isxdigit((unsigned char)*p)) {
        int digit = tolower((unsigned char)*p++);
        c = (c * 16 + (digit <= '9' ? digit - '0' : digit - 'a' + 10)) & 255;
      }
      break;
    default:
      if (c >= '0' && c <= '7') {
        c -= '0';
        for (int i = 0; i < 2 && *p >= '0' && *p <= '7'; ++i) {
          c = c * 8 + *p++ - '0';
        }
      }
    }
  }
  *text = p;
  return c & 255;
}

/* GAS groups shifts with products, and bitwise operators above addition.
 * Compute wrapping arithmetic in unsigned bits, but compare and divide signed. */
static int gas_expr(const char **text, unsigned minimum, unsigned depth,
                    uint64_t *out) {
  if (depth > 64) {
    return 0;
  }
  const char *p = gas_space(*text);
  uint64_t a;
  if (*p == '(') {
    ++p;
    if (!gas_expr(&p, 1, depth + 1, &a) || *p++ != ')') {
      return 0;
    }
  } else if (*p && strchr("+-!~", *p)) {
    char op = *p++;
    if (!gas_expr(&p, 6, depth + 1, &a)) {
      return 0;
    }
    if (op == '-') {
      a = 0 - a;
    }
    if (op == '!') {
      a = !a;
    }
    if (op == '~') {
      a = ~a;
    }
  } else if (*p == '\'') {
    ++p;
    if (!*p) {
      return 0;
    }
    int c = gas_byte(&p);
    if (c < 0 || *p++ != '\'') {
      return 0;
    }
    a = (unsigned)c;
  } else if (isdigit((unsigned char)*p)) {
    /* At most 19 decimal digits always fit a word. Keep base prefixes,
     * leading zeros and the overflow boundary on the checked conversion. */
    const char *start = p;
    a = 0;
    if (*p != '0') {
      do {
        a = a * 10 + (*p++ - '0');
      } while (*p >= '0' && *p <= '9' && p - start < 20);
    } else if (!p[1]) {
      ++p;
    }
    if (p == start || p - start == 20) {
      char *end;
      errno = 0;
      a = strtoull(start, &end, 0);
      if (errno == ERANGE || end == start) {
        return 0;
      }
      p = end;
    }
  } else {
    return 0;
  }
  for (;;) {
    static const struct {
      const char *op;
      unsigned priority;
    } ops[] = {{"||", 1}, {"&&", 2}, {"<<", 5}, {">>", 5}, {"==", 3},
               {"!=", 3}, {"<=", 3}, {">=", 3}, {"<>", 3}, {"<", 3},
               {">", 3},  {"+", 3},  {"-", 3},  {"&", 4},  {"|", 4},
               {"^", 4},  {"!", 4},  {"*", 5},  {"/", 5},  {"%", 5}};

    p = gas_space(p);
    /* Most operands end after one number. Match two-byte operators before
     * their single-byte prefixes, without scanning unrelated strings. */
    if (!*p || *p == ')') {
      break;
    }
    size_t i = 0;
    while (i < sizeof ops / sizeof *ops &&
           (*p != ops[i].op[0] || (ops[i].op[1] && p[1] != ops[i].op[1]))) {
      ++i;
    }
    if (i == sizeof ops / sizeof *ops || ops[i].priority < minimum) {
      break;
    }
    const char *op = ops[i].op;
    p += op[1] ? 2 : 1;
    uint64_t b;
    if (!gas_expr(&p, ops[i].priority + 1, depth + 1, &b)) {
      return 0;
    }
    int64_t x = (int64_t)a, y = (int64_t)b;
    switch (*op) {
    case '+':
      a += b;
      break;
    case '-':
      a -= b;
      break;
    case '*':
      a *= b;
      break;
    case '/':
    case '%':
      if (!b) {
        return 0;
      }
      if (x == INT64_MIN && y == -1) {
        a = *op == '/' ? a : 0;
      } else {
        a = (uint64_t)(*op == '/' ? x / y : x % y);
      }
      break;
    case '&':
      a = op[1] ? (a && b) : (a & b);
      break;
    case '|':
      a = op[1] ? (a || b) : (a | b);
      break;
    case '^':
      a ^= b;
      break;
    case '!':
      a = op[1] ? -(uint64_t)(a != b) : a | ~b;
      break;
    case '=':
      a = -(uint64_t)(a == b);
      break;
    case '<':
      if (op[1] == '<') {
        a = b < 64 ? a << b : 0;
      } else if (op[1] == '>') {
        a = -(uint64_t)(x != y);
      } else {
        a = -(uint64_t)(op[1] ? x <= y : x < y);
      }
      break;
    case '>':
      if (op[1] == '>') {
        a = b < 64 ? a >> b : 0;
      } else {
        a = -(uint64_t)(op[1] ? x >= y : x > y);
      }
      break;
    }
  }
  *out = a;
  *text = p;
  return 1;
}

static int asm_eval(const char *expression, int64_t *value) {
  uint64_t v;
  if (!expression || !value || !gas_expr(&expression, 1, 0, &v) || *expression) {
    return 0;
  }
  *value = (int64_t)v;
  return 1;
}

enum { GAS_DEPTH = 64, GAS_STEPS = 1000000, GAS_BYTES = 64 * 1024 * 1024 };

typedef struct {
  char *data;
  size_t len, cap;
} GasBuffer;

typedef struct {
  const char *name, *value;
} GasBinding;

typedef struct GasScope {
  const struct GasScope *outer;
  GasBinding entries[16];
  unsigned count, serial;
} GasScope;

typedef struct {
  const char *head, *body, *end;
} GasMacro;

typedef struct {
  char name[128], value[32];
} GasConstant;

typedef struct {
  GasBuffer output;
  GasMacro macros[128];
  GasConstant constants[256];
  unsigned nmacro, nconstant, serial, steps;
  char label[128];
  size_t bytes;
  char *error;
  size_t capacity;
} GasState;

static int gas_fail(GasState *s, const char *message, const char *line) {
  if (s->error && s->capacity) {
    snprintf(s->error, s->capacity, "%s: %.120s", message, line);
  }
  return 0;
}

static int gas_append(GasBuffer *b, const char *text, size_t n) {
  if (n >= GAS_BYTES - b->len) {
    return 0;
  }
  if (b->len + n >= b->cap) {
    size_t cap = b->cap ? b->cap : 128;
    while (cap <= b->len + n) {
      cap *= 2;
    }
    char *data = realloc(b->data, cap);
    if (!data) {
      return 0;
    }
    b->data = data;
    b->cap = cap;
  }
  memcpy(b->data + b->len, text, n);
  b->len += n;
  b->data[b->len] = 0;
  return 1;
}

/* Write NUL-terminated statements. Labels become statements too. */
static char *gas_split(GasState *s, const char *input, size_t length, char *dst, int nasm) {
  char *begin = dst;
  int block = 0, quote = 0, first = 1;
  const char *end = input + length;
  for (const char *p = input;; ++p) {
    char c = p == end ? 0 : *p;
    char next = end - p > 1 ? p[1] : 0;
    if (!c || c == '\n') {
      if (quote || (!c && block)) {
        *dst = 0;
        gas_fail(s, "unterminated quote or comment", begin);
        return NULL;
      }
    } else if (block) {
      if (c == '*' && next == '/') {
        block = 0;
        ++p;
      }
      continue;
    } else if (quote) {
      *dst++ = c;
      if (c == quote) {
        quote = 0;
      } else if (c == '\\' && next) {
        *dst++ = *++p;
      }
      continue;
    } else if (c == '\'' || c == '"') {
      quote = c;
    } else if ((nasm && c == ';') || c == '#' || (c == '/' && next == '/')) {
      while (end - p > 1 && p[1] != '\n') {
        ++p;
      }
      continue;
    } else if (c == '/' && next == '*') {
      block = 1;
      ++p;
      c = ' ';
    }
    if (isspace((unsigned char)c) && c != '\n') {
      if (dst == begin || dst[-1] == ' ') {
        continue;
      }
      c = ' ';
      first = 0;
    }
    if (c && c != '\n' && c != ';') {
      *dst++ = c;
      if (c != ':' || !first) {
        continue;
      }
    }
    if (dst != begin && dst[-1] == ' ') {
      --dst;
    }
    if (dst != begin) {
      *dst++ = 0;
    }
    begin = dst;
    first = 1;
    if (!c) {
      return dst;
    }
  }
}

static int gas_word(const char *line, const char *word) {
  size_t n = strlen(word);
  return !strncmp(line, word, n) && (!line[n] || line[n] == ' ');
}

static const char *gas_next(const char *line) {
  return line + strlen(line) + 1;
}

static int gas_block(const char *line) {
  if (gas_word(line, ".macro")) {
    return 1;
  }
  if (gas_word(line, ".rept") || gas_word(line, ".irp")) {
    return 2;
  }
  return 0;
}

static const char *gas_close(const char *p, const char *end, int kind) {
  int stack[GAS_DEPTH] = {kind};
  unsigned n = 1;
  for (; p < end; p = gas_next(p)) {
    int k = gas_block(p);
    if (k) {
      if (n == GAS_DEPTH) {
        return NULL;
      }
      stack[n++] = k;
    } else if (!strcmp(p, ".endm") || !strcmp(p, ".endr")) {
      if (stack[--n] != (p[4] == 'm' ? 1 : 2)) {
        return NULL;
      }
      if (!n) {
        return p;
      }
    }
  }
  return NULL;
}

static int gas_equal(const char *p, size_t n, const char *name) {
  return strlen(name) == n && !memcmp(p, name, n);
}

/* Substitute parameters first, so .Lbyte_\event can name a .set symbol. */
static int gas_params(GasBuffer *line, const char *p, const GasScope *scope) {
  line->len = 0;
  while (*p) {
    const char *start = p;
    while (*p && *p != '\\') {
      ++p;
    }
    if (!gas_append(line, start, p - start)) {
      return 0;
    }
    if (!*p) {
      break;
    }
    ++p;
    if (*p == '@' && scope) {
      char serial[32];
      snprintf(serial, sizeof serial, "%u", scope->serial);
      if (!gas_append(line, serial, strlen(serial))) {
        return 0;
      }
      ++p;
    } else if (p[0] == '(' && p[1] == ')') {
      p += 2;
    } else {
      start = p;
      while (gas_ident(*p)) {
        ++p;
      }
      const char *value = NULL;
      for (const GasScope *f = scope; f && !value; f = f->outer) {
        for (unsigned i = 0; i < f->count; ++i) {
          if (gas_equal(start, p - start, f->entries[i].name)) {
            value = f->entries[i].value;
          }
        }
      }
      if (value) {
        if (!gas_append(line, value, strlen(value))) {
          return 0;
        }
      } else {
        if (start == p && *p) {
          ++p;
        }
        if (!gas_append(line, start - 1, p - start + 1)) {
          return 0;
        }
      }
    }
  }
  return 1;
}

static GasConstant *gas_find(GasState *s, const char *p, size_t n) {
  for (unsigned i = 0; i < s->nconstant; ++i) {
    if (gas_equal(p, n, s->constants[i].name)) {
      return &s->constants[i];
    }
  }
  return NULL;
}

/* Only resolve a location difference within the same string data run. Other
 * expressions involving labels (.size, .org, relocations) belong to layout. */
static int gas_constants(GasState *s, GasBuffer *b, const char *p) {
  b->len = 0;
  while (*p) {
    const char *start = p;
    char number[32];
    const char *replacement = NULL;
    if (*p == '"') {
      ++p;
      while (*p && *p != '"') {
        if (gas_byte(&p) < 0) {
          return 0;
        }
      }
      if (!*p) {
        return 0;
      }
      ++p;
    } else if (*p == '\'') {
      ++p;
      if (!*p) {
        return 0;
      }
      int c = gas_byte(&p);
      if (c < 0 || *p++ != '\'') {
        return 0;
      }
      snprintf(number, sizeof number, "%d", c);
      replacement = number;
    } else if (gas_ident(*p)) {
      while (gas_ident(*p)) {
        ++p;
      }
      GasConstant *c = gas_find(s, start, p - start);
      if (c) {
        replacement = c->value;
      } else if (p - start == 1 && *start == '.' && *s->label && *gas_space(p) == '-') {
        const char *label = gas_space(gas_space(p) + 1);
        size_t n = strlen(s->label);
        if (!strncmp(label, s->label, n) && !gas_ident(label[n])) {
          snprintf(number, sizeof number, "%zu", s->bytes);
          replacement = number;
          p = label + n;
        }
      }
    } else {
      ++p;
    }
    if (replacement) {
      if (!gas_append(b, replacement, strlen(replacement))) {
        return 0;
      }
    } else if (!gas_append(b, start, p - start)) {
      return 0;
    }
  }
  return gas_append(b, "", 0);
}

static int gas_set(GasState *s, const char *p, GasBuffer *scratch) {
  const char *name = p;
  while (gas_ident(*p)) {
    ++p;
  }
  size_t n = p - name;
  const char *comma = gas_space(p);
  int64_t value;
  if (!n || n >= sizeof s->constants[0].name || *comma != ',' ||
      !gas_constants(s, scratch, comma + 1) || !asm_eval(scratch->data, &value)) {
    return 0;
  }
  GasConstant *c = gas_find(s, name, n);
  if (!c) {
    if (s->nconstant == sizeof s->constants / sizeof *s->constants) {
      return 0;
    }
    c = &s->constants[s->nconstant++];
    memcpy(c->name, name, n);
    c->name[n] = 0;
  }
  snprintf(c->value, sizeof c->value, "%lld", (long long)value);
  return 1;
}

static int gas_emit(GasState *s, const char *line) {
  size_t n = strlen(line);
  if (n && line[n - 1] == ':') {
    s->bytes = 0;
    s->label[0] = 0;
    if (n <= sizeof s->label) {
      memcpy(s->label, line, n - 1);
      s->label[n - 1] = 0;
    }
  } else if (*s->label && (gas_word(line, ".ascii") || gas_word(line, ".asciz"))) {
    const char *p = gas_space(line + 6);
    while (*p) {
      if (*p++ != '"') {
        return 0;
      }
      while (*p && *p != '"') {
        if (gas_byte(&p) < 0) {
          return 0;
        }
        ++s->bytes;
      }
      if (!*p) {
        return 0;
      }
      if (line[5] == 'z') {
        ++s->bytes;
      }
      p = gas_space(p + 1);
      if (*p == ',') {
        p = gas_space(p + 1);
      }
    }
  } else {
    s->label[0] = 0;
  }
  return gas_append(&s->output, line, n) && gas_append(&s->output, "\n", 1);
}

/* Split arguments in the caller's scratch line. Keep commas and whitespace in
 * register tuples, memory operands and quoted values. */
static char *gas_arg(char **args) {
  char *start = *args, *p = start;
  int nesting = 0, quote = 0;
  for (; *p; ++p) {
    if (quote) {
      if (*p == '\\' && p[1]) {
        ++p;
      } else if (*p == quote) {
        quote = 0;
      }
    } else if (*p == '"' || *p == '\'') {
      quote = *p;
    } else if (*p == '(' || *p == '[') {
      ++nesting;
    } else if (*p == ')' || *p == ']') {
      --nesting;
    } else if (!nesting && (*p == ',' || *p == ' ')) {
      break;
    }
  }
  char *next = p;
  while (*next == ' ') {
    ++next;
  }
  if (*next == ',') {
    ++next;
  }
  while (*next == ' ') {
    ++next;
  }
  *args = next;
  *p = 0;
  if (*start == '"' && p - start >= 2 && p[-1] == '"') {
    p[-1] = 0;
    ++start;
  }
  return start;
}

static unsigned gas_macro(GasState *s, const char *name) {
  size_t n = strcspn(name, " ,");
  for (unsigned i = 0; i < s->nmacro; ++i) {
    const char *head = s->macros[i].head;
    if (strcspn(head, " ,") == n && !memcmp(head, name, n)) {
      return i;
    }
  }
  return s->nmacro;
}

static int gas_run(GasState *s, const char *p, const char *end, const GasScope *scope,
                   unsigned depth);

static int gas_call(GasState *s, GasMacro macro, char *line, unsigned depth) {
  GasScope frame = {0};
  frame.serial = s->serial++;
  char *args = line;
  gas_arg(&args);
  char *decl = malloc(strlen(macro.head) + 1);
  if (!decl) {
    return gas_fail(s, "out of memory", macro.head);
  }
  char *params = strcpy(decl, macro.head);
  gas_arg(&params);
  while (*params) {
    if (frame.count == sizeof frame.entries / sizeof *frame.entries) {
      goto invalid;
    }
    char *name = gas_arg(&params);
    char *def = strchr(name, '=');
    if (def) {
      *def++ = 0;
    }
    char *qual = strchr(name, ':');
    if (qual) {
      *qual++ = 0;
    }
    char *value;
    if (qual && !strcmp(qual, "vararg")) {
      if (*params) {
        goto invalid;
      }
      value = args;
      args += strlen(args);
    } else {
      value = gas_arg(&args);
      if (qual && (strcmp(qual, "req") || !*value)) {
        goto invalid;
      }
    }
    if (!*name) {
      goto invalid;
    }
    frame.entries[frame.count++] = (GasBinding){name, !*value && def ? def : value};
  }
  if (*args) {
    goto invalid;
  }
  int ok = gas_run(s, macro.body, macro.end, &frame, depth + 1);
  free(decl);
  return ok;
invalid:
  free(decl);
  return gas_fail(s, "invalid macro arguments", macro.head);
}

typedef struct {
  int parent, taken, otherwise;
} GasBranch;

static int gas_run(GasState *s, const char *p, const char *end, const GasScope *scope,
                   unsigned depth) {
  if (depth > GAS_DEPTH) {
    return gas_fail(s, "macro nesting limit", p < end ? p : "");
  }
  GasBuffer line = {0}, scratch = {0};
  GasBranch branches[GAS_DEPTH];
  unsigned level = 0;
  int active = 1, ok = 0;
  while (p < end) {
    const char *raw = p;
    p = gas_next(raw);
    if (++s->steps > GAS_STEPS) {
      goto limit;
    }
    int kind = gas_block(raw);
    const char *body = p, *close = NULL;
    if (kind) {
      close = gas_close(p, end, kind);
      if (!close) {
        gas_fail(s, "unmatched expansion block", raw);
        goto done;
      }
      p = gas_next(close);
    }
    if (gas_word(raw, ".if") || gas_word(raw, ".ifnb") || gas_word(raw, ".elseif") ||
        gas_word(raw, ".else")) {
      int initial = raw[1] == 'i';
      if (initial) {
        if (level == GAS_DEPTH) {
          goto limit;
        }
        branches[level++] = (GasBranch){active, 0, 0};
      } else if (!level || branches[level - 1].otherwise) {
        goto conditional;
      }
      GasBranch *b = &branches[level - 1];
      b->otherwise = gas_word(raw, ".else");
      active = b->parent && !b->taken;
      if (active && !b->otherwise) {
        const char *arg = gas_space(raw + strcspn(raw, " "));
        if (!gas_params(&line, arg, scope)) {
          goto limit;
        }
        if (gas_word(raw, ".ifnb")) {
          active = line.len && *gas_space(line.data);
        } else {
          int64_t value;
          if (!line.len || !gas_constants(s, &scratch, line.data) ||
              !asm_eval(scratch.data, &value)) {
            goto conditional;
          }
          active = value != 0;
        }
      }
      b->taken |= active;
      continue;
    }
    if (gas_word(raw, ".endif")) {
      if (!level) {
        goto conditional;
      }
      active = branches[--level].parent;
      continue;
    }
    if (!active) {
      continue;
    }
    if (kind == 1) {
      const char *head = gas_space(raw + 6);
      if (!*head || gas_macro(s, head) != s->nmacro ||
          s->nmacro == sizeof s->macros / sizeof *s->macros) {
        gas_fail(s, "invalid or duplicate macro", raw);
        goto done;
      }
      s->macros[s->nmacro++] = (GasMacro){head, body, close};
      continue;
    }
    if (!gas_params(&line, raw, scope)) {
      goto limit;
    }
    if (!line.len) {
      continue;
    }
    char *text = line.data;
    if (kind != gas_block(text)) {
      gas_fail(s, "invalid generated block directive", text);
      goto done;
    }
    if (gas_word(text, ".irp")) {
      char *args = text;
      gas_arg(&args);
      char *name = gas_arg(&args);
      if (!*name) {
        gas_fail(s, "missing .irp parameter", raw);
        goto done;
      }
      GasScope loop = {0};
      loop.outer = scope;
      loop.serial = scope ? scope->serial : 0;
      loop.count = 1;
      do {
        loop.entries[0] = (GasBinding){name, gas_arg(&args)};
        if (++s->steps > GAS_STEPS) {
          goto limit;
        }
        if (!gas_run(s, body, close, &loop, depth + 1)) {
          goto done;
        }
      } while (*args);
    } else if (gas_word(text, ".rept")) {
      int64_t count;
      if (!gas_constants(s, &scratch, text + 5) || !asm_eval(scratch.data, &count) ||
          count < 0 || count > GAS_STEPS - s->steps) {
        gas_fail(s, "invalid .rept count", text);
        goto done;
      }
      s->steps += (unsigned)count;
      for (int64_t i = 0; i < count; ++i) {
        if (!gas_run(s, body, close, scope, depth + 1)) {
          goto done;
        }
      }
    } else if (gas_word(text, ".set")) {
      if (!gas_set(s, gas_space(text + 4), &scratch)) {
        gas_fail(s, "invalid .set expression", text);
        goto done;
      }
    } else if (gas_word(text, ".purgem")) {
      unsigned i = gas_macro(s, gas_space(text + 7));
      if (i == s->nmacro) {
        gas_fail(s, "unknown macro", text);
        goto done;
      }
      s->macros[i] = s->macros[--s->nmacro];
    } else if (gas_word(text, ".endm") || gas_word(text, ".endr")) {
      gas_fail(s, "unexpected block terminator", text);
      goto done;
    } else {
      unsigned i = gas_macro(s, text);
      if (i < s->nmacro) {
        if (!gas_call(s, s->macros[i], text, depth)) {
          goto done;
        }
      } else if (!gas_constants(s, &scratch, text) || !gas_emit(s, scratch.data)) {
        gas_fail(s, "invalid or oversized statement", text);
        goto done;
      }
    }
  }
  if (level) {
    goto conditional;
  }
  ok = 1;
  goto done;
conditional:
  gas_fail(s, "invalid or unmatched conditional", line.len ? line.data : "");
  goto done;
limit:
  gas_fail(s, "assembly expansion limit", "");
done:
  free(line.data);
  free(scratch.data);
  return ok;
}

static char *asm_expand(const char *source, size_t length, int nasm, char *error,
                        size_t capacity) {
  if (error && capacity) {
    error[0] = 0;
  }
  if (!source || length >= GAS_BYTES || memchr(source, 0, length)) {
    if (error && capacity) {
      snprintf(error, capacity, "invalid or oversized assembly source");
    }
    return NULL;
  }
  GasState *s = calloc(1, sizeof *s);
  char *lines = malloc(2 * length + 1);
  if (!s || !lines || !gas_append(&s->output, "", 0)) {
    if (error && capacity) {
      snprintf(error, capacity, "out of memory expanding assembly");
    }
    free(s);
    free(lines);
    return NULL;
  }
  s->error = error;
  s->capacity = capacity;
  const char *end = gas_split(s, source, length, lines, nasm);
  char *result;
  if (!end || !gas_run(s, lines, end, NULL, 0)) {
    free(s->output.data);
    result = NULL;
  } else {
    result = s->output.data;
  }
  free(lines);
  free(s);
  return result;
}
